#include "event_loop.hpp"

#include "terminal.hpp"

#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <initializer_list>
#include <system_error>
#include <utility>

namespace ben::shell
{

namespace
{

// The most of bash's output kept while Chat is shown. Beyond it, Chat closes and the output
// is displayed: the preview does not pause reading from bash.
constexpr std::size_t kMaxOutputWhileChat = 1024 * 1024;

// Rings the terminal's bell, when held input is discarded.
constexpr std::string_view kBell = "\x07";

// The size Chat is drawn at when the terminal's cannot be read.
constexpr WindowSize kFallbackSize{.rows = 24, .columns = 80};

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
    if (chat_open_)
    {
        static_cast<void>(write_screen(kLeaveScreen));
    }
    // `worker_`, declared last, is joined now, before the other members are destroyed.
}

void Core::set_assistant(Assistant assistant)
{
    chat_ = ChatPreview(assistant.provider.source());
    assistant_.emplace(assistant);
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
        Event event;
        const PopStatus status = events.pop(event, earliest({line_access_.deadline(), handoff_.deadline(), escape}));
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
                if (chat_open_)
                {
                    output_while_chat_ += output->output.display;
                    if (output_while_chat_.size() > kMaxOutputWhileChat)
                    {
                        handled = close_chat();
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
        if (line_access_.check_timeout(now))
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
    }
    return {};
}

std::expected<void, IoError> Core::handle_input(std::string_view bytes)
{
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
    const bool at_prompt = prompt_state_ == readline::PromptState::AtPrompt;
    readline::InputDecision decision = handoff_.input(bytes, paste_, at_prompt, readline::Clock::now());
    if (!decision.forward.empty())
    {
        // Fails only once bash's input is closed, when its output is about to end too.
        pty_.send(decision.forward);
    }
    if (decision.resolution)
    {
        return resolve(std::move(*decision.resolution));
    }
    return {};
}

std::expected<void, IoError> Core::resolve(readline::Resolution resolution)
{
    auto* chat = std::get_if<readline::resolution::ToChat>(&resolution);
    if (!chat)
    {
        return write_screen(kBell);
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
    const ai::Provider& provider = assistant_->provider;
    EventQueue& replies = assistant_->replies;
    try
    {
        worker_ = std::jthread(
            [&provider, &replies, id, request = ai::ChatRequest(std::move(*message))]() mutable
            {
                try
                {
                    // The request holds only the submitted text (CHAT-2, CHAT-3).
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
    const WindowSize size = terminal_size().value_or(kFallbackSize);
    return write_screen(chat_.render(size.columns, size.rows));
}

std::expected<void, IoError> Core::close_chat()
{
    chat_open_ = false;
    if (std::expected<void, IoError> left = write_screen(kLeaveScreen); !left)
    {
        return left;
    }
    const std::string output = std::exchange(output_while_chat_, std::string{});
    return display(output);
}

std::expected<void, IoError> Core::display(std::string_view output)
{
    if (!output.empty())
    {
        last_displayed_ = output.back();
    }
    return write_screen(output);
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
    else if (
        std::optional<readline::BashLineMessage> reply =
            line_access_.handle_reply(*authenticated, readline::Clock::now()))
    {
        outcome_ = line_outcome::Line{.message = std::move(*reply)};
    }
    return {};
}

} // namespace ben::shell
