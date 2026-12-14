#include "event_loop.hpp"

#include "terminal.hpp"

#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <format>
#include <initializer_list>
#include <system_error>
#include <utility>

namespace ben::shell
{

namespace
{

// The most of bash's output kept while Chat or the model dialog is shown. Beyond it, they
// close and the output is displayed: they do not pause reading from bash.
constexpr std::size_t kMaxOutputWhileChat = 1024 * 1024;

// Rings the terminal's bell, when held input is discarded.
constexpr std::string_view kBell = "\x07";

// The size Chat is drawn at when the terminal's cannot be read.
constexpr WindowSize kFallbackSize{.rows = 24, .columns = 80};

// How often the terminal's size is checked while the model dialog is shown, to centre it
// again after a resize, or while a toast is shown, to remove it. Only the signal watcher's
// thread learns of a resize, and it does not write to the screen, so the core checks.
constexpr std::chrono::milliseconds kResizeCheck{100};

// How long bash has to acknowledge a placement. Past it, the placement is not confirmed, line
// requests are suspended, and bash refuses the request if it comes to it later.
constexpr std::chrono::milliseconds kPlacementTimeout{2000};

// How long a status below the prompt is shown: longer than a toast, as it may hold a reason.
constexpr std::chrono::milliseconds kStatusLifetime{5000};

// Up and Down, as a normal or an application-cursor terminal sends them.
bool is_up_or_down(std::string_view bytes)
{
    return bytes == "\x1b[A" || bytes == "\x1bOA" || bytes == "\x1b[B" || bytes == "\x1bOB";
}

// Why bash refused a placement, for the status below the prompt.
std::string_view refusal_text(readline::PlacementResult result)
{
    switch (result)
    {
        case readline::PlacementResult::Changed:
            return "The line changed, so the suggestion was not placed.";
        case readline::PlacementResult::Typing:
            return "Keys were typed, so the suggestion was not placed.";
        default:
            return "The suggestion was not placed.";
    }
}

// The provider's name, as the model dialog shows it.
std::string provider_name(ChatProvider provider)
{
    return provider == ChatProvider::Anthropic ? "Anthropic" : "Local stand-in (testing)";
}

// The earliest of the deadlines that are set, if any.
std::optional<readline::Clock::time_point> earliest(
    std::initializer_list<std::optional<readline::Clock::time_point>> deadlines)
{
    std::optional<readline::Clock::time_point> first;
    for (const std::optional<readline::Clock::time_point>& deadline : deadlines)
    {
        if (deadline && (!first || *deadline < *first))
        {
            first = deadline;
        }
    }
    return first;
}

// How a wait for input ended.
enum class Readiness
{
    Readable,
    Stopped,
};

// Waits until `descriptor` can be read, or `stop` is raised.
Readiness wait_readable(int descriptor, int stop)
{
    std::array<pollfd, 2> entries{
        pollfd{.fd = descriptor, .events = POLLIN, .revents = 0},
        pollfd{.fd = stop, .events = POLLIN, .revents = 0},
    };
    while (::poll(entries.data(), entries.size(), -1) < 0)
    {
        if (errno != EINTR)
        {
            return Readiness::Stopped;
        }
    }
    return (entries[1].revents & POLLIN) != 0 ? Readiness::Stopped : Readiness::Readable;
}

// How a read ended.
enum class ReadResult
{
    Data,
    // Nothing yet: wait and read again.
    Again,
    // End of input, or an error such as EIO, which a PTY reports once bash's side is closed.
    Ended,
};

ReadResult read_some(int descriptor, std::string& bytes, std::size_t limit)
{
    bytes.resize(limit);
    const ssize_t count = ::read(descriptor, bytes.data(), limit);
    if (count > 0)
    {
        bytes.resize(static_cast<std::size_t>(count));
        return ReadResult::Data;
    }
    bytes.clear();
    if (count < 0 && (errno == EINTR || errno == EAGAIN))
    {
        return ReadResult::Again;
    }
    return ReadResult::Ended;
}

void read_keyboard(int keyboard, EventQueue& events, int stop)
{
    std::string bytes;
    while (wait_readable(keyboard, stop) == Readiness::Readable)
    {
        const ReadResult result = read_some(keyboard, bytes, 1024);
        if (result == ReadResult::Ended)
        {
            return;
        }
        if (result == ReadResult::Data && !events.push(event::Input{.bytes = std::move(bytes)}))
        {
            return;
        }
    }
}

void read_output(int output, EventQueue& events, int stop)
{
    readline::MessageFilter filter;
    std::string bytes;
    while (true)
    {
        if (wait_readable(output, stop) == Readiness::Stopped)
        {
            return;
        }
        const ReadResult result = read_some(output, bytes, 4096);
        if (result == ReadResult::Ended)
        {
            break;
        }
        if (result == ReadResult::Data && !events.push(event::Output{.output = filter.push(bytes)}))
        {
            return;
        }
    }
    std::string rest = filter.finish();
    if (!rest.empty())
    {
        events.push(event::Output{.output = readline::FilterOutput{.display = std::move(rest), .payloads = {}}});
    }
    events.push(event::OutputClosed{});
}

} // namespace

std::jthread start_keyboard_reader(int keyboard, EventQueue& events, int stop)
{
    return std::jthread(read_keyboard, keyboard, std::ref(events), stop);
}

std::jthread start_output_reader(int output, EventQueue& events, int stop)
{
    return std::jthread(read_output, output, std::ref(events), stop);
}

Core::Core(PtyWriter pty, int screen, SessionToken token, readline::LineAccess line_access)
    : pty_(std::move(pty)), screen_(screen), token_(std::move(token)), line_access_(std::move(line_access))
{
}

Core::~Core()
{
    // The screen first, so the shell is back in view while the worker finishes. A failure
    // cannot be reported from here, and changes nothing about what follows.
    if (chat_open_ || model_dialog_)
    {
        static_cast<void>(write_screen(kLeaveScreen));
    }
    static_cast<void>(write_screen(toast_.dismiss()));
    static_cast<void>(write_screen(thinking_.hide()));
    // `lister_` and `worker_`, declared last, are joined now, before the other members are
    // destroyed.
}

void Core::set_assistant(Assistant assistant)
{
    chat_ = ChatPreview(assistant.provider->source());
    assistant_.emplace(assistant);
}

void Core::set_ai_shortcut(AiShortcut shortcut)
{
    handoff_.set_ai_shortcut(shortcut);
}

void Core::set_screen_size(std::function<WindowSize()> screen_size)
{
    screen_size_ = std::move(screen_size);
}

WindowSize Core::screen_size() const
{
    if (screen_size_)
    {
        return screen_size_();
    }
    return terminal_size().value_or(kFallbackSize);
}

void Core::set_model_session(ModelSession session)
{
    model_session_.emplace(std::move(session));
}

void Core::set_machine_fingerprint(ai::MachineFingerprint fingerprint)
{
    fingerprint_ = std::move(fingerprint);
}

std::expected<void, readline::LineError> Core::start_read(readline::Clock::duration timeout)
{
    return line_access_.start_read(
        token_,
        [this](std::string_view keys)
        {
            return pty_.send(keys);
        },
        readline::Clock::now(), timeout);
}

std::expected<void, IoError> Core::run(EventQueue& events)
{
    while (true)
    {
        // While a request, a hold or an Escape is pending, wait no longer than its deadline.
        const std::optional<readline::Clock::time_point> escape = chat_open_ ? chat_.escape_deadline() : std::nullopt;
        const std::optional<readline::Clock::time_point> model_escape =
            model_dialog_ ? model_dialog_->escape_deadline() : std::nullopt;
        const std::optional<readline::Clock::time_point> resize_check =
            model_dialog_ || toast_.visible() || thinking() ? std::optional(readline::Clock::now() + kResizeCheck)
                                                            : std::nullopt;
        Event event;
        const PopStatus status = events.pop(
            event,
            earliest(
                {line_access_.deadline(), handoff_.deadline(), escape, model_escape, resize_check, toast_.deadline()}));
        if (status == PopStatus::Closed)
        {
            break;
        }
        if (status == PopStatus::Value)
        {
            std::expected<void, IoError> handled;
            if (const auto* input = std::get_if<event::Input>(&event))
            {
                handled = handle_input(input->bytes);
            }
            else if (auto* output = std::get_if<event::Output>(&event))
            {
                if (chat_open_ || model_dialog_)
                {
                    output_while_chat_ += output->output.display;
                    if (output_while_chat_.size() > kMaxOutputWhileChat)
                    {
                        handled = chat_open_ ? close_chat() : close_model_dialog();
                    }
                }
                else
                {
                    handled = display(output->output.display);
                }
                for (const std::string& payload : output->output.payloads)
                {
                    if (!handled)
                    {
                        break;
                    }
                    handled = handle_payload(payload);
                }
            }
            else if (auto* reply = std::get_if<event::Reply>(&event))
            {
                handled = handle_reply(std::move(*reply));
            }
            else if (auto* command_reply = std::get_if<event::CommandReply>(&event))
            {
                handled = handle_command_reply(std::move(*command_reply));
            }
            else if (auto* listed = std::get_if<event::ModelsListed>(&event))
            {
                handled = handle_models(std::move(*listed));
            }
            else
            {
                if (line_access_.deadline())
                {
                    outcome_ = line_outcome::ShellExited{};
                }
                break;
            }
            if (!handled)
            {
                return handled;
            }
        }
        // After every event, not only when the wait times out: continuous output must not
        // postpone a timeout.
        const readline::Clock::time_point now = readline::Clock::now();
        const bool timed_out = line_access_.check_timeout(now);
        if (placing_ && !line_access_.deadline())
        {
            // Not acknowledged: timed out here, or while a payload was being checked.
            if (std::expected<void, IoError> ended = placement_timed_out(); !ended)
            {
                return ended;
            }
        }
        else if (timed_out)
        {
            outcome_ = line_outcome::TimedOut{};
        }
        if (std::optional<readline::Resolution> resolution = handoff_.check_timeout(now))
        {
            if (std::expected<void, IoError> resolved = resolve(std::move(*resolution)); !resolved)
            {
                return resolved;
            }
        }
        if (chat_open_ && chat_.check_escape_timeout(readline::Clock::now()))
        {
            if (std::expected<void, IoError> closed = close_chat(); !closed)
            {
                return closed;
            }
        }
        if (model_dialog_ && model_dialog_->check_escape_timeout(readline::Clock::now()))
        {
            if (std::expected<void, IoError> closed = close_model_dialog(); !closed)
            {
                return closed;
            }
        }
        if (model_dialog_ && screen_size() != model_dialog_size_)
        {
            if (std::expected<void, IoError> drawn = draw_model_dialog(); !drawn)
            {
                return drawn;
            }
        }
        if (toast_.visible())
        {
            const std::string faded = toast_.update(readline::Clock::now(), screen_size());
            if (std::expected<void, IoError> written = write_screen(faded); !written)
            {
                return written;
            }
        }
        if (thinking())
        {
            // After a resize, at the new width. Readline redraws the line too, as output, which
            // `display` follows with the thinking line again.
            if (const WindowSize size = screen_size(); thinking_.size() != size)
            {
                if (std::expected<void, IoError> drawn = write_screen(thinking_.show(size)); !drawn)
                {
                    return drawn;
                }
            }
        }
    }
    return {};
}

std::expected<void, IoError> Core::handle_input(std::string_view bytes)
{
    if (model_dialog_)
    {
        paste_.observe(bytes);
        return model_input(bytes);
    }
    if (!chat_open_)
    {
        return shell_input(bytes);
    }
    const ChatAction action = chat_.input(bytes, readline::Clock::now());
    send_question();
    if (const auto* close = std::get_if<chat_action::Close>(&action))
    {
        paste_.observe(bytes.substr(0, close->consumed));
        if (std::expected<void, IoError> closed = close_chat(); !closed)
        {
            return closed;
        }
        // Typed after `Ctrl+]`, so meant for the shell.
        return shell_input(bytes.substr(close->consumed));
    }
    paste_.observe(bytes);
    return draw_chat();
}

std::expected<void, IoError> Core::shell_input(std::string_view bytes)
{
    // A key ends the status: its echo, or whatever it does, is not followed by it again.
    status_follows_output_ = false;
    if (thinking())
    {
        // Discarded, Enter and Escape included: never forwarded, and never replayed (ASK-6).
        // The paste state still follows the input, so a paste that ends meanwhile is not
        // taken as one still going on.
        paste_.observe(bytes);
        // Escape cancels, in every editing mode: a read that ends with it, outside a paste
        // once the read is taken into account. Ending the read, it starts no key sequence,
        // such as an arrow's. Once the placement has been sent, it cannot be taken back, and
        // Escape is discarded like any key until bash replies.
        if (pending_ask_ && !paste_.in_paste() && bytes.ends_with('\x1b'))
        {
            return cancel_ask();
        }
        return {};
    }
    const bool at_prompt = prompt_state_ == readline::PromptState::AtPrompt;
    readline::InputDecision decision = handoff_.input(bytes, paste_, at_prompt, readline::Clock::now());
    if (!decision.forward.empty())
    {
        // Fails only once bash's input is closed, when its output is about to end too.
        if (restore_window_ && at_prompt && !paste_.in_paste() && decision.forward == bytes && is_up_or_down(bytes))
        {
            // The first Up or Down after a placement: bash puts the question back over the
            // unedited suggestion first, in the same write, so nothing comes between (SUG-10).
            restore_window_ = false;
            pty_.send(std::string(readline::kRestoreSequence) + decision.forward);
        }
        else
        {
            if (bytes.find_first_of("\r\n") != std::string_view::npos)
            {
                // Enter: the line is about to run or change. Closing the window on a line
                // feed in a paste too only gives up a restore, which is always safe.
                restore_window_ = false;
            }
            pty_.send(decision.forward);
        }
    }
    if (decision.resolution)
    {
        return resolve(std::move(*decision.resolution));
    }
    return {};
}

std::expected<void, IoError> Core::resolve(readline::Resolution resolution)
{
    auto* chat = std::get_if<readline::resolution::Granted>(&resolution);
    if (!chat)
    {
        return write_screen(kBell);
    }
    // The alternate screen keeps the shell's screen as it is, toast included, until it is
    // left, when the toast would be out of date.
    if (std::expected<void, IoError> removed = write_screen(toast_.dismiss()); !removed)
    {
        return removed;
    }
    if (chat->target == readline::Target::Ask)
    {
        // Bash's ask handler has forgotten the question and the suggestion already.
        restore_window_ = false;
        // The bytes held after the shortcut are dropped (ASK-6). An Escape that ends them was
        // pressed while bash confirmed: the request is cancelled before anything is sent.
        if (chat->held.ends_with('\x1b'))
        {
            ask_outcome_ = ask_outcome::Cancelled{};
            return {};
        }
        return start_ask(*chat->line);
    }
    if (chat->target == readline::Target::ModelDialog)
    {
        model_dialog_at_line_end_ = chat->at_line_end;
        return open_model_dialog(chat->held);
    }
    chat_open_ = true;
    if (std::expected<void, IoError> entered = write_screen(kEnterScreen); !entered)
    {
        return entered;
    }
    const ChatAction action = chat_.input(chat->held, readline::Clock::now());
    send_question();
    if (std::holds_alternative<chat_action::Close>(action))
    {
        // A second `Ctrl+]` among the held bytes. The bytes after it are dropped: held bytes
        // never reach bash.
        return close_chat();
    }
    return draw_chat();
}

std::expected<void, IoError> Core::start_ask(const std::string& line)
{
    if (const std::expected<void, RequestLineError> checked = check_request_line(line); !checked)
    {
        ask_outcome_ = ask_outcome::Refused{.error = checked.error()};
        return show_status(std::format("{}.", to_string(checked.error())));
    }
    if (!assistant_)
    {
        ask_outcome_ = ask_outcome::Failed{.message = "no provider is configured"};
        return show_status("The request failed: no provider is configured.");
    }
    const std::uint64_t id = ++last_ask_;
    // As for a question: the provider object, which outlives the session, and a new worker
    // only once the previous reply has arrived, so assigning it joins a finished thread.
    const ai::Provider& provider = *assistant_->provider;
    EventQueue& replies = assistant_->replies;
    try
    {
        ask_worker_ = std::jthread(
            [&provider, &replies, id, request = ai::CommandRequest(line, fingerprint_)](std::stop_token stop) mutable
            {
                ai::CommandReplyResult result =
                    std::unexpected(ai::ProviderError{.message = "the request ended unexpectedly"});
                try
                {
                    // Only the line, unchanged, and the fingerprint (ASK-3). `stop` is the
                    // worker's own, requested when the request is cancelled.
                    result = provider.generate_commands(std::move(request), std::move(stop));
                }
                catch (...)
                {
                    // An exception must not leave the thread, which would end the program.
                    // A reply is still sent, or keys would be discarded for good.
                }
                // Fails if the queue was closed: the core has ended meanwhile.
                replies.push(event::CommandReply{.id = id, .result = std::move(result)});
            });
    }
    catch (const std::system_error& error)
    {
        ask_outcome_ = ask_outcome::Failed{.message = error.what()};
        return show_status("The request failed: it could not be started.");
    }
    pending_ask_ = id;
    ask_line_ = line;
    ask_shell_messages_ = shell_messages_;
    // Bash's handler has moved the cursor to the end of the line, and readline's redraw of
    // the line, if not yet displayed, is followed by the thinking line again (`display`).
    return write_screen(thinking_.show(screen_size()));
}

std::expected<void, IoError> Core::cancel_ask()
{
    // The worker cannot be joined now: its provider may take a while to return. It is asked
    // to stop and set aside, and its reply will not match a pending request.
    stopping_asks_.push_back(StoppingAsk{.id = *pending_ask_, .worker = std::move(ask_worker_)});
    stopping_asks_.back().worker.request_stop();
    pending_ask_.reset();
    ask_outcome_ = ask_outcome::Cancelled{};
    return write_screen(thinking_.hide());
}

std::expected<void, IoError> Core::handle_command_reply(event::CommandReply reply)
{
    if (pending_ask_ != reply.id)
    {
        // A cancelled request's reply, ignored. Its worker sent it last, so joining it here
        // waits only for it to return.
        std::erase_if(
            stopping_asks_,
            [&reply](const StoppingAsk& stopping)
            {
                return stopping.id == reply.id;
            });
        return {};
    }
    pending_ask_.reset();
    if (reply.result)
    {
        if (auto* success = std::get_if<ai::command_reply::Success>(&reply.result->outcome))
        {
            std::vector<Suggestion> suggestions = placeable_suggestions(*success);
            if (!suggestions.empty())
            {
                // The thinking line stays until bash acknowledges the placement.
                const Suggestion first = suggestions.front();
                ask_outcome_ = ask_outcome::Suggested{.suggestions = std::move(suggestions)};
                return place(first);
            }
            ask_outcome_ = ask_outcome::Suggested{.suggestions = {}};
        }
    }
    if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
    {
        return hidden;
    }
    // The line stays as the user typed it (SUG-7). The provider's text is untrusted: the
    // status drops what could move the cursor, and cuts it to the width.
    if (!reply.result)
    {
        std::string message = std::move(reply.result.error().message);
        std::string status = "The request failed: " + message;
        ask_outcome_ = ask_outcome::Failed{.message = std::move(message)};
        return show_status(status);
    }
    if (auto* unable = std::get_if<ai::command_reply::Unable>(&reply.result->outcome))
    {
        std::string status =
            unable->reason.empty() ? "No command suggested." : "No command suggested: " + unable->reason;
        ask_outcome_ = ask_outcome::Unable{.reason = std::move(unable->reason)};
        return show_status(status);
    }
    return show_status("No suggested command could be placed.");
}

std::expected<void, IoError> Core::place(const Suggestion& suggestion)
{
    std::optional<std::string> not_sent;
    if (prompt_state_ != readline::PromptState::AtPrompt || shell_messages_ != ask_shell_messages_)
    {
        // The line asked about may be gone: never replace an unrelated line (SH-8).
        not_sent = "bash is no longer at the prompt it was asked from";
    }
    else if (std::expected<void, readline::LineError> started = line_access_.start_place(
                 token_, ask_line_, suggestion.command,
                 [this](std::string_view keys)
                 {
                     return pty_.send(keys);
                 },
                 readline::Clock::now(), kPlacementTimeout);
             !started)
    {
        not_sent = readline::to_string(started.error());
    }
    if (not_sent)
    {
        std::string status = "The suggestion was not placed: " + *not_sent + ".";
        placement_outcome_ = placement_outcome::NotSent{.reason = std::move(*not_sent)};
        if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
        {
            return hidden;
        }
        return show_status(status);
    }
    placing_ = true;
    return {};
}

std::expected<void, IoError> Core::handle_placement(const readline::PlacementMessage& reply)
{
    placing_ = false;
    if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
    {
        return hidden;
    }
    if (reply.result == readline::PlacementResult::Placed)
    {
        // Placed, not executed. Readline redraws the line after bash's handler.
        placement_outcome_ = placement_outcome::Placed{.command = reply.line};
        restore_window_ = true;
        return {};
    }
    placement_outcome_ = placement_outcome::Refused{.result = reply.result};
    return show_status(refusal_text(reply.result));
}

std::expected<void, IoError> Core::placement_timed_out()
{
    placing_ = false;
    placement_outcome_ = placement_outcome::NotConfirmed{};
    if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
    {
        return hidden;
    }
    return show_status("Placement not confirmed.");
}

std::expected<void, IoError> Core::show_status(std::string_view message)
{
    if (std::expected<void, IoError> rung = write_screen(kBell); !rung)
    {
        return rung;
    }
    // Below the line, where the cursor is: bash's ask handler moved it to the end. Not once
    // a command has started, when the row below is the command's.
    if (prompt_state_ != readline::PromptState::AtPrompt)
    {
        return {};
    }
    status_ = message;
    status_follows_output_ = true;
    return write_screen(toast_.show(status_, screen_size(), readline::Clock::now(), kStatusLifetime));
}

void Core::send_question()
{
    std::optional<std::string> message = chat_.take_submitted();
    if (!message)
    {
        return;
    }
    if (!assistant_)
    {
        chat_.show_reply(std::unexpected(ai::ProviderError{.message = "no provider is configured"}));
        return;
    }
    const std::uint64_t id = ++last_question_;
    // Chat sends a question only once the previous reply has been shown, and the worker that
    // sent it has nothing left to do then: assigning the new worker joins it at once.
    // The object, not the pointer: a model chosen meanwhile changes `assistant_`, while this
    // question stays with its own provider, which outlives the session.
    const ai::Provider& provider = *assistant_->provider;
    EventQueue& replies = assistant_->replies;
    try
    {
        worker_ = std::jthread(
            [&provider, &replies, id, request = ai::ChatRequest(std::move(*message), chat_.history())]() mutable
            {
                try
                {
                    // The request holds only the submitted text and the earlier turns, which
                    // hold only questions and replies (CHAT-2, CHAT-3, CONV-6).
                    ai::ReplyResult result = provider.reply(std::move(request));
                    // Fails if the queue was closed: the core has ended meanwhile.
                    replies.push(event::Reply{.id = id, .result = std::move(result)});
                }
                catch (...)
                {
                    // As when a provider fails without answering: no reply comes. An exception
                    // must not leave the thread, which would end the program.
                }
            });
    }
    catch (const std::system_error& error)
    {
        chat_.show_reply(std::unexpected(ai::ProviderError{.message = error.what()}));
        return;
    }
    pending_question_ = id;
}

std::expected<void, IoError> Core::handle_reply(event::Reply reply)
{
    if (pending_question_ != reply.id)
    {
        return {};
    }
    pending_question_.reset();
    chat_.show_reply(reply.result);
    if (chat_open_)
    {
        return draw_chat();
    }
    return {};
}

std::expected<void, IoError> Core::draw_chat()
{
    const WindowSize size = screen_size();
    return write_screen(chat_.render(size.columns, size.rows));
}

std::expected<void, IoError> Core::close_chat()
{
    chat_open_ = false;
    return leave_screen();
}

std::expected<void, IoError> Core::leave_screen()
{
    if (std::expected<void, IoError> left = write_screen(kLeaveScreen); !left)
    {
        return left;
    }
    const std::string output = std::exchange(output_while_chat_, std::string{});
    return display(output);
}

std::expected<void, IoError> Core::open_model_dialog(std::string_view held)
{
    if (!model_session_)
    {
        return write_screen(kBell);
    }
    model_dialog_.emplace(
        provider_name(model_session_->settings.provider), model_session_->settings.model, model_session_->charset);
    if (std::expected<void, IoError> entered = write_screen(kEnterScreen); !entered)
    {
        return entered;
    }
    return model_input(held);
}

std::expected<void, IoError> Core::model_input(std::string_view bytes)
{
    const ModelAction action = model_dialog_->input(bytes, readline::Clock::now());
    if (std::holds_alternative<model_action::List>(action))
    {
        list_models();
    }
    else if (const auto* choose = std::get_if<model_action::Choose>(&action))
    {
        return choose_model(choose->model);
    }
    return draw_model_dialog();
}

void Core::list_models()
{
    const ChatSettings& settings = model_session_->settings;
    if (settings.provider != ChatProvider::Anthropic)
    {
        model_dialog_->show_error("The local stand-in has no models to choose from.");
        return;
    }
    if (!model_session_->editing.list || !settings.api_key)
    {
        model_dialog_->show_error("The models cannot be read in this session.");
        return;
    }
    const std::uint64_t id = ++last_listing_;
    const auto& list = model_session_->editing.list;
    EventQueue& events = model_session_->events;
    try
    {
        // Replacing a listing still running asks it to stop, then waits for it.
        lister_ = std::jthread(
            [&list, &events, id, key = *settings.api_key](std::stop_token stop)
            {
                try
                {
                    std::expected<ModelOptions, std::string> result = list(key, stop);
                    // Fails if the queue was closed: the core has ended meanwhile.
                    events.push(event::ModelsListed{.id = id, .result = std::move(result)});
                }
                catch (...)
                {
                    // No list comes; the dialog keeps waiting until it is closed. An
                    // exception must not leave the thread, which would end the program.
                }
            });
    }
    catch (const std::system_error& error)
    {
        model_dialog_->show_error(error.what());
        return;
    }
    pending_listing_ = id;
}

std::expected<void, IoError> Core::choose_model(const std::string& model)
{
    ModelSession& session = *model_session_;
    if (model != session.settings.model)
    {
        if (!session.editing.save)
        {
            model_dialog_->show_error("The model cannot be saved in this session.");
            return draw_model_dialog();
        }
        if (std::expected<void, std::string> saved = session.editing.save(model); !saved)
        {
            model_dialog_->show_error("The model could not be saved: " + saved.error());
            return draw_model_dialog();
        }
        session.settings.model = model;
        if (session.use_model)
        {
            if (const ai::Provider* provider = session.use_model(model); provider != nullptr && assistant_)
            {
                assistant_->provider = provider;
                chat_.set_source(provider->source());
            }
        }
    }
    if (std::expected<void, IoError> closed = close_model_dialog(); !closed)
    {
        return closed;
    }
    const std::string_view separator = session.charset == Charset::Utf8 ? " \u00b7 " : " - ";
    return show_toast(std::format("Now using {}{}{}", provider_name(session.settings.provider), separator, model));
}

std::expected<void, IoError> Core::handle_models(event::ModelsListed listed)
{
    if (!model_dialog_ || pending_listing_ != listed.id)
    {
        return {};
    }
    pending_listing_.reset();
    if (listed.result)
    {
        model_dialog_->show_models(std::move(*listed.result));
    }
    else
    {
        model_dialog_->show_error(listed.result.error());
    }
    return draw_model_dialog();
}

std::expected<void, IoError> Core::draw_model_dialog()
{
    model_dialog_size_ = screen_size();
    return write_screen(model_dialog_->render(model_dialog_size_.columns, model_dialog_size_.rows));
}

std::expected<void, IoError> Core::close_model_dialog()
{
    model_dialog_.reset();
    if (pending_listing_)
    {
        // Not waited for: its result is ignored when it comes.
        lister_.request_stop();
        pending_listing_.reset();
    }
    if (std::expected<void, IoError> shown = write_screen(kShowCursor); !shown)
    {
        return shown;
    }
    return leave_screen();
}

std::expected<void, IoError> Core::show_toast(std::string_view message)
{
    // Readline redraws the prompt and the line after the activation key's handler, while the
    // dialog is open, leaving the cursor where it was in the line; that output is displayed
    // as the dialog closes. Output that ends a line cannot be that redraw: the cursor is no
    // longer on the prompt.
    if (!model_dialog_at_line_end_ || prompt_state_ != readline::PromptState::AtPrompt || at_line_start())
    {
        return {};
    }
    return write_screen(toast_.show(message, screen_size(), readline::Clock::now()));
}

std::expected<void, IoError> Core::display(std::string_view output)
{
    if (output.empty())
    {
        return {};
    }
    // The toast and the thinking line are drawn relative to the cursor, which the output is
    // about to move.
    const bool status_shown = status_follows_output_ && toast_.visible();
    if (std::expected<void, IoError> removed = write_screen(toast_.dismiss() + thinking_.hide()); !removed)
    {
        return removed;
    }
    last_displayed_ = output.back();
    if (std::expected<void, IoError> written = write_screen(output); !written)
    {
        return written;
    }
    if (thinking())
    {
        // Below where the output leaves the cursor: after readline's redraw, below the line.
        return write_screen(thinking_.show(screen_size()));
    }
    if (status_shown && prompt_state_ == readline::PromptState::AtPrompt)
    {
        // Readline's redraw after bash's handler, or other output at the prompt.
        return write_screen(toast_.show(status_, screen_size(), readline::Clock::now(), kStatusLifetime));
    }
    status_follows_output_ = false;
    return {};
}

std::expected<void, IoError> Core::write_screen(std::string_view bytes) const
{
    std::string_view rest = bytes;
    while (!rest.empty())
    {
        const ssize_t count = ::write(screen_, rest.data(), rest.size());
        if (count > 0)
        {
            rest.remove_prefix(static_cast<std::size_t>(count));
            continue;
        }
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0 && errno == EAGAIN)
        {
            pollfd entry{.fd = screen_, .events = POLLOUT, .revents = 0};
            ::poll(&entry, 1, -1);
            continue;
        }
        return std::unexpected(last_os_error());
    }
    return {};
}

bool Core::at_line_start() const
{
    return !last_displayed_ || *last_displayed_ == '\n';
}

std::expected<void, IoError> Core::handle_payload(const std::string& payload)
{
    const std::optional<AuthenticatedPayload> authenticated = token_.authenticate(payload);
    if (!authenticated)
    {
        return {};
    }
    if (const std::optional<readline::ShellMessage> message = readline::parse_shell_message(*authenticated))
    {
        prompt_state_ = readline::state_after(*message);
        // A new prompt or a command: the line asked about, or placed, is gone, and bash has
        // forgotten the question.
        ++shell_messages_;
        restore_window_ = false;
        if (*message == readline::ShellMessage::Prompt)
        {
            handoff_.prompt_shown();
        }
        if (*message == readline::ShellMessage::Start)
        {
            if (std::optional<readline::Resolution> resolution = handoff_.command_started())
            {
                return resolve(std::move(*resolution));
            }
        }
    }
    else if (
        const std::optional<readline::ActivationMessage> activation =
            readline::parse_activation_message(*authenticated))
    {
        if (std::holds_alternative<readline::activation_message::AskConflict>(*activation))
        {
            ask_conflict_ = true;
        }
        readline::MessageDecision decision = handoff_.message(*activation, readline::Clock::now());
        std::optional<readline::Resolution> resolution = std::move(decision.resolution);
        if (decision.answer && !line_access_.send_answer(token_, *decision.answer))
        {
            // Asked even when the decision already ended the hold, as the hold must end
            // whenever the answer could not be written.
            std::optional<readline::Resolution> not_sent = handoff_.answer_not_sent();
            if (!resolution)
            {
                resolution = std::move(not_sent);
            }
        }
        if (resolution)
        {
            return resolve(std::move(*resolution));
        }
    }
    else if (const std::optional<std::string> version = readline::parse_bash_version_message(*authenticated))
    {
        // Bash reports its version once, before reading `~/.bashrc`. A second report, from
        // whatever source, is ignored.
        if (!bash_version_reported_)
        {
            bash_version_reported_ = true;
            fingerprint_.set_bash_version(*version);
        }
    }
    else if (
        const std::optional<readline::PlacementMessage> placement =
            line_access_.handle_placement(*authenticated, readline::Clock::now()))
    {
        if (placing_)
        {
            return handle_placement(*placement);
        }
    }
    else if (
        std::optional<readline::BashLineMessage> reply =
            line_access_.handle_reply(*authenticated, readline::Clock::now()))
    {
        outcome_ = line_outcome::Line{.message = std::move(*reply)};
    }
    return {};
}

} // namespace ben::shell
