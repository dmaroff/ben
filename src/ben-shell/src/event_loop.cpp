#include "event_loop.hpp"

#include "signal_watcher.hpp"

#include "terminal.hpp"

#include <poll.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <format>
#include <initializer_list>
#include <system_error>
#include <utility>

namespace ben::shell
{

namespace
{

// The most of bash's output kept while the model dialog is shown. Beyond it, the dialog
// closes and the output is displayed: it does not pause reading from bash.
constexpr std::size_t kMaxOutputWhileDialog = 1024 * 1024;

// Enter and leave the terminal's alternate screen, where the model dialog is drawn, so the
// shell's screen comes back unchanged.
constexpr std::string_view kEnterScreen = "\x1b[?1049h";
constexpr std::string_view kLeaveScreen = "\x1b[?1049l";

// Rings the terminal's bell, when held input is discarded.
constexpr std::string_view kBell = "\x07";

// The size assumed when the terminal's cannot be read.
constexpr WindowSize kFallbackSize{.rows = 24, .columns = 80};

// How often the terminal's size is checked while the model dialog is shown, to centre it
// again after a resize, or while a toast is shown, to remove it. Only the signal watcher's
// thread learns of a resize, and it does not write to the screen, so the core checks.
constexpr std::chrono::milliseconds kResizeCheck{100};
// How long a trailing `exit` line of bash's is held back, in case it is bash's own and the shell ends next. A
// shell prints it and ends at once, unless an exit trap takes long, which only delays the line.
constexpr std::chrono::milliseconds kExitLineHold{200};
constexpr std::string_view kExitLine = "exit\r\n";
// What readline writes when a line is accepted, after its own line ending: the cursor is then at the start
// of an empty line, where the command's first output goes.
constexpr std::string_view kLineAccepted = "\x1b[?2004l\r";
constexpr std::size_t kDisplayedTail = 16;

// Output that may wait for a command being typed before the rest of it is written at once.
constexpr std::size_t kMaxOutputWhileTyping = 4096;

// How long after a placement from the shelf a key that runs the line is discarded.

// How long bash has to acknowledge a placement. Past it, the placement is not confirmed, line
// requests are suspended, and bash refuses the request if it comes to it later.
constexpr std::chrono::milliseconds kPlacementTimeout{2000};

// How long a status below the prompt is shown: longer than a toast, as it may hold a reason.
constexpr std::chrono::milliseconds kStatusLifetime{5000};
// The most rows an `unable` reason takes beneath the prompt (SUG-7).
constexpr std::size_t kUnableLines = 3;

// How long after bash acknowledges a placement its redraw of the line may still come, to be
// typed out (`TypingEffect`). Bash redraws as its handler returns, so normally at once.
constexpr std::chrono::milliseconds kRedrawWait{500};

// Why bash refused a placement, for the status below the prompt: of a suggestion, or of a
// recalled request or the empty line.
std::string_view refusal_text(readline::PlacementResult result, bool recall)
{
    switch (result)
    {
        case readline::PlacementResult::Changed:
            return recall ? "The line changed, so it was not replaced."
                          : "The line changed, so the suggestion was not placed.";
        case readline::PlacementResult::Typing:
            return recall ? "Keys were typed, so the line was not replaced."
                          : "Keys were typed, so the suggestion was not placed.";
        default:
            return recall ? "The line was not replaced." : "The suggestion was not placed.";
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

void read_keyboard(int keyboard, EventQueue& events, int stop, KeyboardGate* gate)
{
    std::string bytes;
    while (wait_readable(keyboard, stop) == Readiness::Readable)
    {
        ReadResult result = ReadResult::Again;
        std::uint64_t epoch = 0;
        if (gate != nullptr)
        {
            // Under the gate, so a pause cannot come between the check and the read, and only when
            // something is there: nothing else reads the keyboard now, so the read does not wait.
            const bool running = gate->read_unpaused(
                stop,
                [&](std::uint64_t current)
                {
                    epoch = current;
                    pollfd entry{.fd = keyboard, .events = POLLIN, .revents = 0};
                    if (::poll(&entry, 1, 0) > 0)
                    {
                        result = read_some(keyboard, bytes, 1024);
                    }
                });
            if (!running)
            {
                return;
            }
        }
        else
        {
            result = read_some(keyboard, bytes, 1024);
        }
        if (result == ReadResult::Ended)
        {
            return;
        }
        if (result == ReadResult::Data && !events.push(event::Input{.bytes = std::move(bytes), .epoch = epoch}))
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

void KeyboardGate::pause()
{
    const std::scoped_lock lock(mutex_);
    paused_ = true;
}

void KeyboardGate::resume()
{
    {
        const std::scoped_lock lock(mutex_);
        paused_ = false;
        ++epoch_;
    }
    resumed_.notify_all();
}

bool KeyboardGate::read_unpaused(int stop, const std::function<void(std::uint64_t epoch)>& read)
{
    std::unique_lock lock(mutex_);
    while (paused_)
    {
        pollfd entry{.fd = stop, .events = POLLIN, .revents = 0};
        if (::poll(&entry, 1, 0) > 0)
        {
            return false;
        }
        resumed_.wait_for(lock, std::chrono::milliseconds(50));
    }
    read(epoch_.load());
    return true;
}

std::jthread start_keyboard_reader(int keyboard, EventQueue& events, int stop, KeyboardGate* gate)
{
    return std::jthread(read_keyboard, keyboard, std::ref(events), stop, gate);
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
    if (model_dialog_)
    {
        static_cast<void>(write_screen(kLeaveScreen));
    }
    static_cast<void>(write_screen(typing_.finish()));
    static_cast<void>(write_screen(toast_.dismiss()));
    static_cast<void>(write_screen(thinking_.hide()));
    static_cast<void>(write_screen(indicator_.hide()));
    if (shelf_)
    {
        // The whole screen goes back to the shell, and the fatal reset has nothing left to do.
        static_cast<void>(write_screen(shelf_->exit_bytes()));
        set_terminal_reset({});
    }
    // `lister_`, declared last, and the ask workers are joined now, before the other members are
    // destroyed.
}

void Core::set_assistant(Assistant assistant)
{
    assistant_.emplace(assistant);
}

void Core::set_ai_shortcut(AiShortcut shortcut)
{
    handoff_.set_ai_shortcut(shortcut);
    if (shelf_keys_)
    {
        make_shelf_keys();
    }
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

void Core::set_charset(Charset charset)
{
    charset_ = charset;
}

void Core::set_session_history(SessionHistory history)
{
    history_.emplace(std::move(history));
    capture_.emplace(std::string(token_.as_hex()));
}

void Core::enable_shelf(ShelfAppearance appearance, ShelfOptions options, Transcript conversation)
{
    shelf_appearance_ = std::move(appearance);
    shelf_appearance_.utf8 = charset_ == Charset::Utf8;
    shelf_appearance_.focus = ShelfFocus::Bash;
    shelf_options_ = options;
    make_shelf_keys();
    transcript_ = std::move(conversation);
    shelf_.emplace(
        screen_size(),
        [this](ShelfLayout layout, std::uint16_t columns)
        {
            ShelfAppearance drawn = shelf_appearance_;
            drawn.keys = shelf_hint();
            drawn.short_first = shelf_hint_short();
            return render_shelf(
                transcript_, transcript_scroll_, drawn, layout.shelf_rows, columns,
                offer_ ? std::string_view(offer_->text) : std::string_view());
        },
        options.rows);
}

void Core::make_shelf_keys()
{
    shelf_keys_.emplace(
        ai_shortcut_key(shelf_options_.focus_shortcut).bytes, shelf_options_.dismiss_key,
        ai_shortcut_key(handoff_.ai_shortcut()).bytes);
}

std::string Core::shelf_hint() const
{
    if (!shelf_notice_.empty())
    {
        return shelf_notice_;
    }
    const bool utf8 = shelf_appearance_.utf8;
    const std::string_view between = utf8 ? " \u00b7 " : " - ";
    const std::string_view focus_key = ai_shortcut_key(shelf_options_.focus_shortcut).name;
    if (shelf_appearance_.focus == ShelfFocus::Bash)
    {
        return std::format(
            "{1} to browse conversation{0}{2} to ask AI", between, focus_key,
            ai_shortcut_key(handoff_.ai_shortcut()).name);
    }
    // The most needed first: a narrow terminal cuts the end. Esc, the focus key and the dismiss key all close the
    // shelf.
    return std::format(
        "Esc/{2}/{3} to close shelf{0}{1}/PgUp/PgDn to scroll", between, utf8 ? "\u2191\u2193" : "Up/Down", focus_key,
        shelf_options_.dismiss_key);
}

std::string Core::shelf_hint_short() const
{
    if (!shelf_notice_.empty())
    {
        return {};
    }
    const std::string_view focus_key = ai_shortcut_key(shelf_options_.focus_shortcut).name;
    if (shelf_appearance_.focus == ShelfFocus::Bash)
    {
        return std::format("{} to browse", focus_key);
    }
    return std::format("Esc/{}/{} to close", focus_key, shelf_options_.dismiss_key);
}

std::optional<Core::ShelfView> Core::shelf_view() const
{
    const std::optional<ShelfLayout> layout = shelf_->layout();
    const WindowSize size = screen_size();
    if (!layout || size.columns == 0)
    {
        return std::nullopt;
    }
    return ShelfView{
        .rows = layout_transcript(
            transcript_, size.columns - 1U, shelf_appearance_.utf8,
            offer_ ? std::string_view(offer_->text) : std::string_view()),
        .height = layout->shelf_rows - kShelfHeaderRows,
    };
}

std::expected<void, IoError> Core::focus_shelf()
{
    // A command still being typed appears at once. The lines below the prompt are where the
    // shelf may be drawn.
    if (std::expected<void, IoError> removed =
            write_screen(typing_.finish() + toast_.dismiss() + thinking_.hide() + indicator_.hide());
        !removed)
    {
        return removed;
    }
    shelf_notice_.clear();
    shelf_keys_->reset();
    // Back before it had left the screen: there is nothing to say any more.
    note_when_closed_.reset();
    ShelfStep step;
    if (!shelf_->wanted())
    {
        step = shelf_->toggle(shelf_context());
        if (step.refused)
        {
            return apply(std::move(step));
        }
    }
    const std::optional<ShelfView> view = shelf_view();
    if (!view)
    {
        // Opened before, and the terminal has become too small since.
        step.refused = ShelfRefusal::TooSmall;
        return apply(std::move(step));
    }
    shelf_appearance_.focus = ShelfFocus::Shelf;
    show_new_reply();
    if (std::expected<void, IoError> applied = apply(std::move(step)); !applied)
    {
        return applied;
    }
    return apply(shelf_->refresh(shelf_context()));
}

std::expected<void, IoError> Core::focus_bash()
{
    shelf_appearance_.focus = ShelfFocus::Bash;
    // A paste still going on is still taken here (`ShelfKeyDecoder::in_paste`).
    if (!shelf_keys_->in_paste())
    {
        shelf_keys_->reset();
    }
    return apply(shelf_->refresh(shelf_context()));
}

std::expected<void, IoError> Core::shelf_key_input(std::string_view bytes)
{
    paste_.observe(bytes);
    const bool focused = shelf_appearance_.focus == ShelfFocus::Shelf;
    const std::vector<ShelfKey> keys = shelf_keys_->decode(bytes, readline::Clock::now());
    if (!focused)
    {
        // The end of a paste that began in the shelf.
        return {};
    }
    for (const ShelfKey key : keys)
    {
        if (std::expected<void, IoError> handled = shelf_key(key); !handled)
        {
            return handled;
        }
        // Whatever follows the key that left the shelf in the same read is discarded.
        if (shelf_appearance_.focus != ShelfFocus::Shelf || !shelf_takes_keys())
        {
            shelf_keys_->reset();
            break;
        }
    }
    return {};
}

std::expected<void, IoError> Core::shelf_key(ShelfKey key)
{
    shelf_notice_.clear();
    if (key == ShelfKey::Ask)
    {
        return ask_from_shelf();
    }
    // Esc, the focus key and the dismiss key close it. The conversation and the scroll position
    // are kept for the next time.
    if (offer_ && (key == ShelfKey::Escape || key == ShelfKey::Dismiss || key == ShelfKey::Focus))
    {
        return close_viewer_of_offer();
    }
    if (key == ShelfKey::Escape || key == ShelfKey::Dismiss || key == ShelfKey::Focus)
    {
        shelf_appearance_.focus = ShelfFocus::Bash;
        shelf_keys_->reset();
        if (troubleshooting_.active())
        {
            note_when_closed_ = std::format(
                "Conversation kept {} {} reopens it", shelf_appearance_.utf8 ? "\u00b7" : "-",
                ai_shortcut_key(shelf_options_.focus_shortcut).name);
        }
        return apply(shelf_->toggle(shelf_context()));
    }
    const std::optional<ShelfView> view = shelf_view();
    if (!view)
    {
        return {};
    }
    const std::size_t page = std::max<std::size_t>(view->height - 1, 1);
    switch (key)
    {
        case ShelfKey::Up:
        case ShelfKey::PageUp:
            transcript_scroll_.up(view->rows, view->height, key == ShelfKey::Up ? 1 : page);
            break;
        case ShelfKey::Down:
        case ShelfKey::PageDown:
            transcript_scroll_.down(view->rows, view->height, key == ShelfKey::Down ? 1 : page);
            break;
        case ShelfKey::Home:
            transcript_scroll_.home(view->rows, view->height);
            break;
        case ShelfKey::End:
            transcript_scroll_.end();
            break;
        case ShelfKey::Ignored:
            // Not silently: typing is Bash's, and the keyboard is the viewer's until it is closed.
            shelf_notice_ = std::format(
                "Typing needs Bash: Esc or {} returns", ai_shortcut_key(shelf_options_.focus_shortcut).name);
            break;
        case ShelfKey::Escape:
        case ShelfKey::Dismiss:
        case ShelfKey::Focus:
        case ShelfKey::Ask:
            break;
    }
    return apply(shelf_->refresh(shelf_context()));
}

std::expected<void, IoError> Core::ask_from_shelf()
{
    // With a request pending the shortcut cancels it, as from bash (ASK-8). Otherwise it goes
    // on only where Ben would take it: forwarded, it would reach readline or a program, and
    // the shelf's keys reach nothing else (SHF-5).
    if (!waiting() && (prompt_state_ != readline::PromptState::AtPrompt || !handoff_.takes_ai_shortcut() ||
                       paste_.in_paste() || shelf_keys_->in_paste()))
    {
        shelf_notice_ = "Not sent: try again from Bash";
        return apply(shelf_->refresh(shelf_context()));
    }
    // The viewer closes first, so the command that follows has every row; the conversation
    // is kept (SHF-5).
    shelf_appearance_.focus = ShelfFocus::Bash;
    shelf_keys_->reset();
    if (std::expected<void, IoError> closed = apply(shelf_->toggle(shelf_context())); !closed)
    {
        return closed;
    }
    // From here it is the shortcut typed in bash, with every check that has. With a request
    // pending it only cancels.
    shortcut_from_shelf_ = !waiting();
    return shell_input(ai_shortcut_key(handoff_.ai_shortcut()).bytes);
}

std::expected<void, IoError> Core::show_note(std::string_view message)
{
    if (prompt_state_ != readline::PromptState::AtPrompt)
    {
        return {};
    }
    if (std::expected<void, IoError> finished = write_screen(typing_.finish() + indicator_.hide()); !finished)
    {
        return finished;
    }
    status_ = message;
    status_follows_output_ = true;
    status_lines_ = 1;
    return write_screen(toast_.show(status_, screen_size(), readline::Clock::now(), kStatusLifetime, status_lines_));
}

std::expected<void, IoError> Core::check_shelf_focus()
{
    if (shelf_appearance_.focus == ShelfFocus::Shelf &&
        (prompt_state_ != readline::PromptState::AtPrompt || !shelf_->showable()))
    {
        return focus_bash();
    }
    return {};
}

ShelfContext Core::shelf_context() const
{
    return ShelfContext{
        .size = screen_size(),
        .at_prompt = prompt_state_ == readline::PromptState::AtPrompt,
        .can_draw = !model_dialog_ && !typing_.active(),
        .now = readline::Clock::now(),
    };
}

std::expected<void, IoError> Core::apply(ShelfStep step)
{
    // Before anything is redrawn: a line below the prompt that is drawn again over a shelf that has just
    // been drawn must clear only its own row, not the rest of the screen, which is the shelf's (S7-4).
    const bool reserved = shelf_->drawn();
    toast_.set_rows_below_reserved(reserved);
    thinking_.set_rows_below_reserved(reserved);
    indicator_.set_rows_below_reserved(reserved);
    if (!step.screen.empty())
    {
        if (std::expected<void, IoError> drawn = write_screen(step.screen); !drawn)
        {
            return drawn;
        }
        // The drawing may have cleared the thinking line, below the prompt.
        if (thinking())
        {
            if (std::expected<void, IoError> shown = write_screen(draw_thinking(screen_size())); !shown)
            {
                return shown;
            }
        }
    }
    set_terminal_reset(shelf_->fatal_reset_bytes());
    if (step.resize && resize_pty_)
    {
        resize_pty_(*step.resize);
    }
    if (std::expected<void, IoError> asked = write_screen(step.query); !asked)
    {
        return asked;
    }
    if (!step.keys.empty())
    {
        if (std::expected<void, IoError> handled = handle_input(step.keys); !handled)
        {
            return handled;
        }
    }
    if (std::expected<void, IoError> shown = display(step.output); !shown)
    {
        return shown;
    }
    if (step.refused)
    {
        return show_toast(
            *step.refused == ShelfRefusal::TooSmall ? "AI shelf unavailable: the terminal is too small."
                                                    : "AI shelf unavailable: the terminal does not report the cursor.");
    }
    return {};
}

std::expected<void, IoError> Core::shelf_input(std::string keys)
{
    if (std::expected<void, IoError> applied = apply(shelf_->input(keys, shelf_context())); !applied)
    {
        return applied;
    }
    // The focus key, alone in its read, at bash's own prompt, with nothing of Ben's in
    // progress. Otherwise it goes on, to bash or the running program, like any key. While the
    // shelf has focus, it is one of the shelf's keys.
    if (shelf_appearance_.focus == ShelfFocus::Bash && keys == ai_shortcut_key(shelf_options_.focus_shortcut).bytes &&
        focus_available_ && prompt_state_ == readline::PromptState::AtPrompt && !handoff_.after_enter() &&
        !handoff_.deadline() && shelf_takes_keys() && !shelf_->probing() && !model_dialog_ && !paste_.in_paste() &&
        !shelf_keys_->in_paste())
    {
        return focus_shelf();
    }
    if (keys.empty())
    {
        return {};
    }
    return handle_input(keys);
}

void Core::capture_output(std::string_view output)
{
    if (capture_ && !output.empty())
    {
        capture_->output(output);
    }
}

void Core::record_execution(const std::optional<FinishedExecution>& execution)
{
    if (history_ && execution)
    {
        history_->execution_finished(*execution);
    }
}

void Core::record_request_end(const RequestEnd& end)
{
    if (history_ && pending_message_)
    {
        history_->request_ended(*pending_message_, end);
    }
    pending_message_.reset();
}

void Core::set_model_session(ModelSession session)
{
    model_session_.emplace(std::move(session));
}

void Core::set_review_editor(ReviewEditorSetup setup)
{
    review_editor_ = std::move(setup);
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
        const std::optional<readline::Clock::time_point> model_escape =
            model_dialog_ ? model_dialog_->escape_deadline() : std::nullopt;
        const std::optional<readline::Clock::time_point> resize_check =
            model_dialog_ || toast_.visible() || thinking() || indicator_.visible()
                ? std::optional(readline::Clock::now() + kResizeCheck)
                : std::nullopt;
        const std::optional<readline::Clock::time_point> shelf_wait =
            shelf_ ? shelf_->deadline(readline::Clock::now()) : std::nullopt;
        const std::optional<readline::Clock::time_point> shelf_escape =
            shelf_keys_ ? shelf_keys_->deadline() : std::nullopt;
        Event event;
        const std::optional<readline::Clock::time_point> redraw_wait =
            awaited_redraw_ ? std::optional(awaited_redraw_->until) : std::nullopt;
        const PopStatus status = events.pop(
            event,
            earliest(
                {line_access_.deadline(), handoff_.deadline(), model_escape, resize_check, toast_.deadline(),
                 typing_.deadline(), redraw_wait, escape_toggle_until_, shelf_wait, shelf_escape, held_exit_until_}));
        if (!held_exit_.empty())
        {
            // Bash's `exit` line is dropped only if the shell ends next; anything else, or the time passing,
            // shows it as it was.
            const bool shell_ended = status == PopStatus::Closed ||
                                     (status == PopStatus::Value && std::holds_alternative<event::OutputClosed>(event));
            if (shell_ended)
            {
                drop_exit_line();
            }
            else if (status == PopStatus::Value || readline::Clock::now() >= *held_exit_until_)
            {
                if (std::expected<void, IoError> released = release_exit_line(); !released)
                {
                    return released;
                }
            }
        }
        if (status == PopStatus::Closed)
        {
            break;
        }
        if (status == PopStatus::Value)
        {
            std::expected<void, IoError> handled;
            if (const auto* input = std::get_if<event::Input>(&event))
            {
                // Read before the editor ran: typed for what was on the screen then, never for what is now.
                const bool stale = review_editor_ && review_editor_->keyboard != nullptr &&
                                   input->epoch != review_editor_->keyboard->epoch();
                if (!stale)
                {
                    handled = shelf_ ? shelf_input(input->bytes) : handle_input(input->bytes);
                }
            }
            else if (std::holds_alternative<event::Resized>(event))
            {
                // With the shelf, `check` below sizes bash's terminal.
                if (!shelf_ && resize_pty_)
                {
                    resize_pty_(screen_size());
                }
            }
            else if (auto* output = std::get_if<event::Output>(&event))
            {
                if (model_dialog_)
                {
                    output_while_dialog_ += output->output.display;
                    if (output_while_dialog_.size() > kMaxOutputWhileDialog)
                    {
                        handled = close_model_dialog();
                    }
                }
                else
                {
                    handled = display(hold_exit_line(output->output.display));
                }
                // The capture sees the output and the messages in the order bash wrote them.
                const std::string_view shown = output->output.display;
                std::size_t from = 0;
                for (std::size_t index = 0; index < output->output.payloads.size(); ++index)
                {
                    if (!handled)
                    {
                        break;
                    }
                    const std::size_t to = index < output->output.payload_offsets.size()
                                               ? std::clamp(output->output.payload_offsets[index], from, shown.size())
                                               : shown.size();
                    capture_output(shown.substr(from, to - from));
                    from = to;
                    handled = handle_payload(output->output.payloads[index]);
                }
                capture_output(shown.substr(from));
            }
            else if (auto* classified = std::get_if<event::Classified>(&event))
            {
                handled = handle_classified(std::move(*classified));
            }
            else if (auto* command_reply = std::get_if<event::CommandReply>(&event))
            {
                handled = handle_command_reply(std::move(*command_reply));
            }
            else if (auto* troubleshot = std::get_if<event::Troubleshot>(&event))
            {
                handled = handle_troubleshooting_reply(std::move(*troubleshot));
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
                if (capture_)
                {
                    record_execution(capture_->end());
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
        if (escape_toggle_until_ && now >= *escape_toggle_until_)
        {
            // Bash never answered: keys reach it again, as after any hold that timed out.
            escape_toggle_until_.reset();
        }
        if (std::optional<readline::Resolution> resolution = handoff_.check_timeout(now))
        {
            if (std::expected<void, IoError> resolved = resolve(std::move(*resolution)); !resolved)
            {
                return resolved;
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
        if (typing_.active())
        {
            // A new size ends the effect, so readline's redraw for it is not held back.
            const std::string due =
                screen_size() == typing_size_ ? typing_.update(readline::Clock::now()) : typing_.finish();
            if (std::expected<void, IoError> typed = write_screen(due); !typed)
            {
                return typed;
            }
        }
        if (awaited_redraw_ && readline::Clock::now() >= awaited_redraw_->until)
        {
            awaited_redraw_.reset();
        }
        if (toast_.visible())
        {
            const std::string faded = toast_.update(readline::Clock::now(), screen_size());
            if (std::expected<void, IoError> written = write_screen(faded); !written)
            {
                return written;
            }
        }
        if (offer_ && (shelf_unavailable() || screen_size().columns < kMinContextChoiceColumns))
        {
            // The context can no longer be drawn to be read, so it is not sent: fail closed. The
            // request is cancelled, and the conversation and the line stay.
            if (std::expected<void, IoError> cancelled = cancel_offer(); !cancelled)
            {
                return cancelled;
            }
            if (std::expected<void, IoError> said =
                    show_status("The terminal became too small to show the session history: nothing was sent.");
                !said)
            {
                return said;
            }
        }
        if (thinking())
        {
            // After a resize, at the new width. Readline redraws the line too, as output, which
            // `display` follows with the thinking line again.
            if (const WindowSize size = screen_size(); thinking_.size() != size)
            {
                if (std::expected<void, IoError> drawn = write_screen(draw_thinking(size)); !drawn)
                {
                    return drawn;
                }
            }
        }
        if (std::expected<void, IoError> updated = update_indicator(); !updated)
        {
            return updated;
        }
        if (shelf_)
        {
            const std::optional<ShelfKey> escape = shelf_keys_->timeout(readline::Clock::now());
            if (escape && shelf_appearance_.focus == ShelfFocus::Shelf && shelf_takes_keys())
            {
                if (std::expected<void, IoError> handled = shelf_key(*escape); !handled)
                {
                    return handled;
                }
            }
            if (std::expected<void, IoError> checked = apply(shelf_->check(shelf_context())); !checked)
            {
                return checked;
            }
            if (std::expected<void, IoError> focused = check_shelf_focus(); !focused)
            {
                return focused;
            }
            // Only now is the row below the prompt bash's again.
            if (note_when_closed_ && !shelf_->drawn())
            {
                if (std::expected<void, IoError> said = show_note(*std::exchange(note_when_closed_, std::nullopt));
                    !said)
                {
                    return said;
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
    if (shelf_takes_keys() && (shelf_appearance_.focus == ShelfFocus::Shelf || shelf_keys_->in_paste()))
    {
        return shelf_key_input(bytes);
    }
    return shell_input(bytes);
}

std::expected<void, IoError> Core::shell_input(std::string_view bytes)
{
    // A key ends the status: its echo, or whatever it does, is not followed by it again.
    status_follows_output_ = false;
    if (waiting())
    {
        // Discarded, Enter and Escape included: never forwarded, and never replayed (ASK-6).
        // The paste state still follows the input, so a paste that ends meanwhile is not
        // taken as one still going on.
        paste_.observe(bytes);
        if (choice_)
        {
            return choice_input(bytes);
        }
        if (offer_)
        {
            return offer_input(bytes);
        }
        // Escape or the AI shortcut cancels, in every editing mode, outside a paste once the
        // read is taken into account (ASK-8): Escape when it ends the read, so it starts no
        // key sequence such as an arrow's, and the shortcut anywhere in it. Once the
        // placement has been sent, it cannot be taken back, and both are discarded like any
        // key until bash replies.
        if (pending_ask_ && !paste_.in_paste() && (bytes.ends_with('\x1b') || has_ai_shortcut(bytes)))
        {
            return cancel_ask();
        }
        // Not silently while a recalled request is being placed (AIH-11).
        if (recalling_)
        {
            return write_screen(kBell);
        }
        return {};
    }
    if (typing_.active())
    {
        // A key ends the typing effect: the rest of the command appears at once, and the
        // key then acts on it as usual. A read with a key that runs the line is discarded, so
        // a command is never run before the user has seen all of it (SUG-12, D-28).
        if (std::expected<void, IoError> finished = write_screen(typing_.finish()); !finished)
        {
            return finished;
        }
        if (has_execution_key(bytes, editing_mode()))
        {
            paste_.observe(bytes);
            return write_screen(kBell);
        }
    }
    const bool at_prompt = prompt_state_ == readline::PromptState::AtPrompt;
    if (recall_ && !bytes.empty())
    {
        RecallState& state = *recall_;
        if (state.active && at_prompt && !paste_.in_paste())
        {
            // Ben's own keys in recall mode, each alone in its read (AIH-6, AIH-10).
            if (const std::optional<CycleDirection> direction = cycle_direction(bytes))
            {
                paste_.observe(bytes);
                return browse_recall(*direction);
            }
            if (state.mode == readline::EditingMode::Emacs && bytes == "\x1b")
            {
                // Back to the line before recall began, which was empty (D-54). Bash places
                // it only over the request shown, unedited.
                paste_.observe(bytes);
                return place_recalled(std::nullopt, state.requests[state.shown].text());
            }
            // A key that runs the line, outside a paste: the whole read is discarded, as D-28
            // discards it, and the line is neither run nor submitted (AIH-10).
            if (without_execution_keys(bytes, paste_, state.mode).size() != bytes.size())
            {
                paste_.observe(bytes);
                if (!state.cursor_at_end)
                {
                    return write_screen(kBell);
                }
                return show_status(std::format("Press {} to ask Ben", ai_shortcut_key(handoff_.ai_shortcut()).name));
            }
        }
        // Only keys that move the cursor keep recall, and Esc in vi modes; anything else ends
        // it and keeps the text (AIH-9).
        state.cursor_at_end = false;
        const bool keeps_mode =
            only_cursor_movement(bytes, state.mode) || (state.mode == readline::EditingMode::Vi && bytes == "\x1b");
        if (!keeps_mode || paste_.in_paste())
        {
            recall_.reset();
        }
    }
    // No keys, as after a toggle with nothing typed behind the shortcut, change nothing.
    if (suggestions_ && !bytes.empty())
    {
        SuggestionState& state = *suggestions_;
        if (state.active && at_prompt && !paste_.in_paste())
        {
            // Ben's own key in suggestion mode, alone in its read (SUG-11).
            if (state.mode == readline::EditingMode::Emacs && bytes == "\x1b")
            {
                // Esc puts the question back: bash's toggle does it, over the unedited
                // command only. Nothing is held, so the ask handler's handshake, if the line
                // has been edited after all, is declined and asks nothing.
                paste_.observe(bytes);
                state.active = false;
                state.cursor_at_end = false;
                awaited_redraw_.reset();
                // Until bash answers this one, keys are discarded: a key that reached bash
                // meanwhile, such as the AI shortcut, would be answered after it, and its answer
                // could be taken for this one's (D-28).
                escape_toggle_until_ = readline::Clock::now() + readline::kActivationTimeout;
                if (std::expected<void, IoError> hidden = write_screen(indicator_.hide()); !hidden)
                {
                    return hidden;
                }
                pty_.send(readline::kAskSequence);
                return {};
            }
        }
        // A forwarded key may move the cursor, and the row below with it: the indicator goes
        // first, while the cursor is still where it was drawn. Enter removes it at once, before
        // bash runs anything (SUG-6). Only keys that move the cursor keep suggestion mode, and
        // Esc in vi modes, which leaves insert mode (SUG-5, SUG-11).
        state.cursor_at_end = false;
        const bool keeps_mode =
            only_cursor_movement(bytes, state.mode) || (state.mode == readline::EditingMode::Vi && bytes == "\x1b");
        if (!keeps_mode || paste_.in_paste())
        {
            state.active = false;
        }
        if (std::expected<void, IoError> hidden = write_screen(indicator_.hide()); !hidden)
        {
            return hidden;
        }
    }
    const readline::PasteTracker paste_before = paste_;
    readline::InputDecision decision = handoff_.input(bytes, paste_, at_prompt, readline::Clock::now());
    if (!decision.forward.empty())
    {
        // Once a key has left the line, matching text never makes it Ben's again (SUG-13).
        if ((owned_ || step_) && leaves_the_line(decision.forward, paste_before))
        {
            owned_.reset();
            step_.reset();
        }
        // What bash prints next is the key's doing, not the placed command's redraw.
        awaited_redraw_.reset();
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
    // Whatever bash says, it answers the shortcut just pressed.
    const bool from_shelf = std::exchange(shortcut_from_shelf_, false);
    if (auto* toggled = std::get_if<readline::resolution::Toggled>(&resolution))
    {
        // Bash swapped the question and the suggestion itself (SUG-10). The keys typed
        // after the shortcut come after the toggle, as if just typed, except Enter over a
        // restored command: it was typed before the command was on the screen, so it is
        // dropped, with the bell, and never runs it (D-28). An Enter typed once the toggle has
        // been handled is the user's, and runs the line.
        paste_ = toggled->paste;
        std::string held = std::move(toggled->held);
        if (toggled->shown == readline::Shown::Command)
        {
            std::string kept = without_execution_keys(held, paste_, editing_mode());
            if (kept.size() != held.size())
            {
                if (std::expected<void, IoError> rung = write_screen(kBell); !rung)
                {
                    return rung;
                }
                held = std::move(kept);
            }
        }
        return shell_input(held);
    }
    auto* granted = std::get_if<readline::resolution::Granted>(&resolution);
    if (!granted)
    {
        return write_screen(kBell);
    }
    // The alternate screen keeps the shell's screen as it is, toast included, until it is
    // left, when the toast would be out of date.
    if (std::expected<void, IoError> removed = write_screen(toast_.dismiss()); !removed)
    {
        return removed;
    }
    if (granted->target == readline::Target::Ask)
    {
        recall_.reset();
        // The bytes held after the shortcut are dropped (ASK-6). An Escape that ends them, or
        // the shortcut again, was pressed while bash confirmed: the request is cancelled
        // before anything is sent.
        if (granted->held.ends_with('\x1b') || has_ai_shortcut(granted->held))
        {
            ask_outcome_ = ask_outcome::Cancelled{};
            return {};
        }
        return start_ask(*granted->line, from_shelf);
    }
    model_dialog_at_line_end_ = granted->at_line_end;
    return open_model_dialog(granted->held);
}

std::expected<void, IoError> Core::start_ask(const std::string& line, bool from_shelf)
{
    // Exactly empty: recall, with nothing sent (ASK-4, AIH-5). Whitespace is refused below.
    if (line.empty())
    {
        return start_recall();
    }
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
    // The provider object, which outlives the session, and a new worker only once the previous
    // one has sent its result, so assigning it joins a finished thread.
    const ai::Provider& provider = *assistant_->provider;
    EventQueue& replies = assistant_->replies;
    const Route route = route_submission(
        {.line = line,
         .from_shelf = from_shelf,
         .conversation_active = troubleshooting_.active(),
         .step = step_ ? std::optional<std::string_view>(*step_) : std::nullopt,
         .command = owned_ ? std::optional<std::string_view>(owned_->command) : std::nullopt});
    // Recorded exactly as submitted, before it is sent (AIH-1, AIH-3).
    pending_message_ = history_ ? history_->request_submitted(line, provider.source()) : std::nullopt;
    refinement_.reset();
    if (const auto* refined = std::get_if<route::Refinement>(&route))
    {
        // Ben's own command with a correction after it: not classified (SUG-14).
        refinement_.emplace(owned_->request, owned_->corrections, owned_->command, refined->correction, fingerprint_);
        asked_ = *owned_;
        asked_->corrections.push_back(refined->correction);
        if (asked_->corrections.size() > ai::kMaxEarlierCorrections)
        {
            asked_->corrections.erase(asked_->corrections.begin());
        }
        if (history_ && pending_message_)
        {
            history_->request_refinement(*pending_message_);
        }
        pending_ask_ = id;
        ask_line_ = line;
        ask_shell_messages_ = shell_messages_;
        if (std::expected<void, IoError> started = start_answer(); !started || !pending_ask_)
        {
            return started;
        }
        return write_screen(thinking_.show(kThinkingText, screen_size()));
    }
    // Another request: what Ben placed before is no longer its own. A step's record stays until
    // something is answered, so that a follow-up that fails can be asked again (TRB-24).
    suggestions_.reset();
    owned_.reset();
    asked_ = OwnedCommand{.request = line};
    if (std::holds_alternative<route::FollowUp>(route))
    {
        asked_.reset();
        if (history_ && pending_message_)
        {
            history_->request_follow_up(*pending_message_);
        }
        pending_ask_ = id;
        ask_line_ = line;
        ask_shell_messages_ = shell_messages_;
        return start_troubleshooting();
    }
    try
    {
        // Classified first, with only the line (CLS-1, CLS-2); the core then decides the next
        // step, so the worker never needs more than it is given.
        ask_worker_ = std::jthread(
            [&provider, &replies, id, line, active = troubleshooting_.active()](std::stop_token stop) mutable
            {
                ai::ClassificationResult result =
                    std::unexpected(ai::ProviderError{.message = "the request ended unexpectedly"});
                try
                {
                    // `stop` is the worker's own, requested when the request is cancelled.
                    result = ai::RequestClassifier(provider).classify(std::move(line), std::move(stop), active);
                }
                catch (...)
                {
                    // An exception must not leave the thread, which would end the program.
                    // A result is still sent, or keys would be discarded for good.
                }
                // Fails if the queue was closed: the core has ended meanwhile.
                replies.push(event::Classified{.id = id, .result = std::move(result)});
            });
    }
    catch (const std::system_error& error)
    {
        ask_outcome_ = ask_outcome::Failed{.message = error.what()};
        record_request_end(
            {.status = RequestEnd::Status::Failed, .error_message = "The request failed: it could not be started."});
        return show_status("The request failed: it could not be started.");
    }
    pending_ask_ = id;
    classifying_ = true;
    ask_line_ = line;
    ask_shell_messages_ = shell_messages_;
    // Bash's handler has moved the cursor to the end of the line, and readline's redraw of
    // the line, if not yet displayed, is followed by the thinking line again (`display`).
    return write_screen(thinking_.show(kThinkingText, screen_size()));
}

std::expected<void, IoError> Core::handle_classified(event::Classified classified)
{
    if (pending_ask_ != classified.id)
    {
        // A cancelled request's classification, ignored. Its worker sent it last, so joining it
        // here waits only for it to return.
        std::erase_if(
            stopping_asks_,
            [&classified](const StoppingAsk& stopping)
            {
                return stopping.id == classified.id;
            });
        return {};
    }
    classifying_ = false;
    if (!classified.result)
    {
        // The line stays as the user typed it, nothing more is sent, and nothing is retried:
        // the AI shortcut asks again (CLS-5). The message is Ben's own, or the provider's error.
        pending_ask_.reset();
        std::string message = std::move(classified.result.error().message);
        std::string status = "The request could not be classified: " + message;
        ask_outcome_ = ask_outcome::Failed{.message = std::move(message)};
        record_request_end({.status = RequestEnd::Status::Failed, .error_message = status});
        if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
        {
            return hidden;
        }
        return show_status(status);
    }
    classification_ = *classified.result;
    if (history_ && pending_message_)
    {
        history_->request_classified(*pending_message_, *classified.result);
    }
    if (*classified.result != ai::RequestKind::CommandAssistance)
    {
        asked_.reset();
        const bool wants_history = *classified.result == ai::RequestKind::SessionTroubleshootingWithHistory;
        // Not every troubleshooting question belongs to the conversation under way: the user
        // says, before anything is sent (TRB-27, D-71). Where the shelf cannot be used the
        // request is refused as before, so there is nothing to choose.
        if (troubleshooting_.active() && !shelf_unavailable())
        {
            choice_ = ConversationChoice{.wants_history = wants_history};
            return write_screen(draw_thinking(screen_size()));
        }
        return wants_history ? offer_context(false) : start_troubleshooting();
    }
    return start_answer();
}

std::expected<void, IoError> Core::start_answer()
{
    const std::uint64_t id = *pending_ask_;
    const ai::Provider& provider = *assistant_->provider;
    EventQueue& replies = assistant_->replies;
    try
    {
        ask_worker_ = std::jthread(
            [&provider, &replies, id, request = ai::CommandRequest(ask_line_, fingerprint_),
             refinement = refinement_](std::stop_token stop) mutable
            {
                ai::CommandReplyResult result =
                    std::unexpected(ai::ProviderError{.message = "the request ended unexpectedly"});
                try
                {
                    // A refinement sends what SUG-14 names; any other request only the line,
                    // unchanged, and the fingerprint (ASK-3). `stop` is the worker's own,
                    // requested when the request is cancelled.
                    result = refinement ? provider.refine_command(std::move(*refinement), std::move(stop))
                                        : provider.generate_commands(std::move(request), std::move(stop));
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
        pending_ask_.reset();
        ask_outcome_ = ask_outcome::Failed{.message = error.what()};
        record_request_end(
            {.status = RequestEnd::Status::Failed, .error_message = "The request failed: it could not be started."});
        if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
        {
            return hidden;
        }
        return show_status("The request failed: it could not be started.");
    }
    return {};
}

std::optional<ShelfRefusal> Core::shelf_unavailable() const
{
    // Without the focus key bound, a step could not be approved nor the conversation ended.
    if (!shelf_ || !focus_available_)
    {
        return ShelfRefusal::NoCursorReport;
    }
    return shelf_->unavailable(screen_size());
}

std::expected<void, IoError> Core::refuse_ask(std::string message)
{
    // The line stays as typed, and nothing more is sent.
    pending_ask_.reset();
    ask_outcome_ = ask_outcome::Failed{.message = message};
    record_request_end({.status = RequestEnd::Status::Failed, .error_message = message});
    if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
    {
        return hidden;
    }
    return show_status(message, kUnableLines);
}

std::expected<void, IoError> Core::start_troubleshooting(
    std::optional<ai::AuthorizedContext> context,
    std::string history_note)
{
    const auto refuse = [this](std::string message)
    {
        return refuse_ask(std::move(message));
    };
    if (const std::optional<ShelfRefusal> refusal = shelf_unavailable())
    {
        if (*refusal == ShelfRefusal::TooSmall)
        {
            return refuse(
                troubleshooting_.active() ? "Make the terminal larger to continue troubleshooting."
                                          : "Troubleshooting needs the AI shelf: make the terminal larger.");
        }
        return refuse(
            !shelf_             ? "Troubleshooting needs the AI shelf, which this terminal cannot show."
            : !focus_available_ ? "Troubleshooting needs the AI shelf, whose focus key is taken."
                                : "Troubleshooting needs the AI shelf: the terminal does not report "
                                  "the cursor.");
    }
    if (troubleshooting_.full(conversation_limit_))
    {
        shelf_notice_ = "Conversation limit reached";
        if (std::expected<void, IoError> refreshed = apply(shelf_->refresh(shelf_context())); !refreshed)
        {
            return refreshed;
        }
        return refuse("The conversation is at its limit: ask again from Bash and choose Start new.");
    }
    const std::uint64_t id = *pending_ask_;
    const ai::Provider& provider = *assistant_->provider;
    EventQueue& replies = assistant_->replies;
    ai::TroubleshootingRequest request(ask_line_, troubleshooting_.turns(), fingerprint_);
    if (context)
    {
        // Only the Send step makes one (TRB-4), and a follow-up never has one (D-59).
        request = std::move(request).with_context(std::move(*context));
    }
    PendingTroubleshooting pending{.used_context = request.context().has_value()};
    if (request.left_out() > 0)
    {
        pending.notes.emplace_back("The oldest messages were not sent, to keep the request small.");
    }
    if (!history_note.empty())
    {
        // Counts only: the transcript never holds the context (D-75).
        pending.notes.push_back(std::move(history_note));
    }
    if (std::expected<void, IoError> hidden = write_screen(typing_.finish() + indicator_.hide()); !hidden)
    {
        return hidden;
    }
    pending.exchange = transcript_.submit(ask_line_);
    transcript_scroll_.end();
    unseen_reply_.reset();
    shelf_notice_.clear();
    troubleshoot_ = std::move(pending);
    // The shelf is not opened: the thinking line is at the prompt, as for any request (SHF-7).
    if (std::expected<void, IoError> shown = apply(shelf_->refresh(shelf_context())); !shown)
    {
        return shown;
    }
    if (std::expected<void, IoError> thought = write_screen(thinking_.show(kThinkingText, screen_size())); !thought)
    {
        return thought;
    }
    try
    {
        ask_worker_ = std::jthread(
            [&provider, &replies, id, request = std::move(request)](std::stop_token stop) mutable
            {
                ai::TroubleshootingReplyResult result =
                    std::unexpected(ai::ProviderError{.message = "the request ended unexpectedly"});
                try
                {
                    result = provider.troubleshoot(std::move(request), std::move(stop));
                }
                catch (...)
                {
                    // As the other workers: a result is still sent.
                }
                replies.push(event::Troubleshot{.id = id, .result = std::move(result)});
            });
    }
    catch (const std::system_error& error)
    {
        transcript_.resolve(troubleshoot_->exchange, Failed{.message = "it could not be started"});
        troubleshoot_.reset();
        if (std::expected<void, IoError> refreshed = apply(shelf_->refresh(shelf_context())); !refreshed)
        {
            return refreshed;
        }
        return refuse("The request failed: it could not be started.");
    }
    return {};
}

void Core::show_new_reply()
{
    // While the Send step shows the context, the view stays where it was put: on the context.
    const std::optional<ShelfView> view = unseen_reply_ && !offer_ ? shelf_view() : std::nullopt;
    if (!view)
    {
        return;
    }
    // The first row of Ben's message: its box's top edge.
    const auto reply = std::ranges::find_if(
        view->rows,
        [this](const TranscriptRow& row)
        {
            return row.exchange == *unseen_reply_ && row.by_ben;
        });
    // A new reply replaces any earlier position, the user's scrolling included.
    if (reply != view->rows.end())
    {
        transcript_scroll_.show_from(view->rows, static_cast<std::size_t>(reply - view->rows.begin()));
    }
    unseen_reply_.reset();
}

std::expected<void, IoError> Core::handle_troubleshooting_reply(event::Troubleshot reply)
{
    if (pending_ask_ != reply.id)
    {
        // Cancelled, or its conversation ended: discarded. It changes neither the shelf, the
        // line nor any conversation started since.
        std::erase_if(
            stopping_asks_,
            [&reply](const StoppingAsk& stopping)
            {
                return stopping.id == reply.id;
            });
        return {};
    }
    pending_ask_.reset();
    PendingTroubleshooting pending = std::exchange(troubleshoot_, std::nullopt).value_or(PendingTroubleshooting{});
    if (!reply.result)
    {
        std::string message = std::move(reply.result.error().message);
        const std::string status = "The request failed: " + message;
        transcript_.resolve(
            pending.exchange,
            Failed{
                .message = message,
                .hint = std::format(
                    "Press {} at the Bash prompt to try again.", ai_shortcut_key(handoff_.ai_shortcut()).name)});
        ask_outcome_ = ask_outcome::Failed{.message = std::move(message)};
        record_request_end({.status = RequestEnd::Status::Failed, .error_message = status});
        if (std::expected<void, IoError> drawn = apply(shelf_->refresh(shelf_context())); !drawn)
        {
            return drawn;
        }
        if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
        {
            return hidden;
        }
        return show_status(status);
    }

    ai::TroubleshootingReply& answer = *reply.result;
    AssistantReply shown{.text = answer.explanation, .notes = std::move(pending.notes)};
    ai::TroubleshootingTurn turn{
        .request = ask_line_, .explanation = std::move(answer.explanation), .used_context = pending.used_context};
    RequestEnd end{.status = RequestEnd::Status::Succeeded, .text = turn.explanation};
    if (answer.step)
    {
        const std::expected<Suggestion, CommandLineError> step =
            placeable_suggestion(ai::command_reply::Success{.suggestion = *answer.step});
        end.suggestions.push_back(
            {.command = answer.step->command, .description = answer.step->description, .placeable = step.has_value()});
        if (step)
        {
            shown.commands.push_back(*step);
            turn.step = std::move(*answer.step);
        }
        else
        {
            // In Ben's own words: the rejected command is not shown (AIR-8).
            shown.notes.push_back(
                std::format("A proposed step could not be offered: it {}.", rejection_reason(step.error())));
        }
    }
    troubleshooting_.answered(std::move(turn));
    transcript_.set_conversation(ConversationState::Active);
    record_request_end(end);
    ask_outcome_ = ask_outcome::Suggested{.suggestions = shown.commands};
    step_.reset();
    std::optional<Suggestion> command;
    if (!shown.commands.empty())
    {
        command = shown.commands.front();
    }
    transcript_.resolve(pending.exchange, std::move(shown));
    unseen_reply_ = pending.exchange;
    if (command)
    {
        // The command goes to the line, and the shelf stays as it is (TRB-21).
        if (std::expected<void, IoError> drawn = apply(shelf_->refresh(shelf_context())); !drawn)
        {
            return drawn;
        }
        show_new_reply();
        suggestions_ = SuggestionState{.suggestion = std::move(*command), .explained = true};
        return place(suggestions_->suggestion, ask_line_, true);
    }
    if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
    {
        return hidden;
    }
    if (shelf_unavailable())
    {
        // Not seen, so the line keeps the request.
        return show_status("Make the terminal larger to see the troubleshooting reply.");
    }
    // Nothing to put on the line: the explanation is shown, and bash keeps the focus (SHF-7).
    ShelfStep step = shelf_->wanted() ? shelf_->refresh(shelf_context()) : shelf_->toggle(shelf_context());
    if (std::expected<void, IoError> opened = apply(std::move(step)); !opened)
    {
        return opened;
    }
    show_new_reply();
    if (std::expected<void, IoError> drawn = apply(shelf_->refresh(shelf_context())); !drawn)
    {
        return drawn;
    }
    return clear_request_line();
}

std::expected<void, IoError> Core::end_conversation()
{
    // The request that follows is a new conversation's first. A reply for an earlier request
    // finds no pending id, and is discarded. AI History and Bash's history are not touched.
    troubleshooting_.end();
    step_.reset();
    suggestions_.reset();
    owned_.reset();
    asked_.reset();
    unseen_reply_.reset();
    transcript_.set_conversation(ConversationState::Ended);
    return apply(shelf_ ? shelf_->refresh(shelf_context()) : ShelfStep{});
}

std::string Core::draw_thinking(WindowSize size)
{
    if (offer_)
    {
        const ChoiceLine line = context_choice_line(
            offer_->choice, offer_->executions, offer_->text.size(), shelf_appearance_.focus == ShelfFocus::Shelf,
            context_detail(
                offer_->notice, offer_->edited, offer_->text.size(), offer_->redactions, offer_->removed_characters));
        return thinking_.show(
            line.text, size,
            line.selected_end > line.selected_begin
                ? std::optional(Highlight{.begin = line.selected_begin, .end = line.selected_end})
                : std::nullopt);
    }
    if (!choice_)
    {
        return thinking_.show(kThinkingText, size);
    }
    const ChoiceLine line = choice_line(*choice_);
    return thinking_.show(line.text, size, Highlight{.begin = line.selected_begin, .end = line.selected_end});
}

std::expected<void, IoError> Core::choice_input(std::string_view bytes)
{
    // Escape or the AI shortcut cancels, as for any pending request (ASK-8); Tab and either arrow
    // switch and Enter confirms, each alone in its read: a read that holds anything more, such as an
    // arrow and Enter together, is discarded, so no run of keys can select and confirm at once.
    // Nothing else is taken, and nothing is forwarded to bash or replayed.
    if (paste_.in_paste())
    {
        return {};
    }
    if (bytes.ends_with('\x1b') || has_ai_shortcut(bytes))
    {
        return cancel_choice();
    }
    // The arrows as a terminal sends them in its normal and in its application cursor mode.
    if (bytes == "\t" || bytes == "\x1b[C" || bytes == "\x1bOC" || bytes == "\x1b[D" || bytes == "\x1bOD")
    {
        choice_->toggle();
        return write_screen(draw_thinking(screen_size()));
    }
    if (bytes == "\r" || bytes == "\n")
    {
        return confirm_choice();
    }
    return {};
}

std::expected<void, IoError> Core::confirm_choice()
{
    const ConversationChoice choice = *std::exchange(choice_, std::nullopt);
    if (choice.wants_history)
    {
        // The conversation is not touched yet: Start new is carried out when the request is sent,
        // so cancelling the context keeps it (D-75).
        return offer_context(choice.start_new);
    }
    // Where the request is to be refused anyway, the conversation is left as it is.
    if (choice.start_new && !shelf_unavailable())
    {
        if (std::expected<void, IoError> ended = end_conversation(); !ended)
        {
            return ended;
        }
    }
    return start_troubleshooting();
}

std::expected<void, IoError> Core::cancel_choice()
{
    // Nothing was sent after the classification, whose worker sent its result last: joining it
    // waits only for it to return. The conversation, the line and everything else stay.
    choice_.reset();
    ask_worker_ = std::jthread{};
    pending_ask_.reset();
    ask_outcome_ = ask_outcome::Cancelled{};
    record_request_end({.status = RequestEnd::Status::Cancelled});
    return write_screen(thinking_.hide());
}

namespace
{

// The user's home directory, which the context shows as `~`. Empty where it is not set.
std::string home_directory()
{
    const char* home = std::getenv("HOME");
    return home != nullptr ? std::string(home) : std::string();
}

} // namespace

std::expected<void, IoError> Core::offer_context(bool start_new)
{
    // Nothing is sent from here until the user confirms Send. A request that goes on without
    // history carries out Start new now, as it is being sent.
    const auto without_history = [this, start_new](std::string note) -> std::expected<void, IoError>
    {
        if (start_new && !shelf_unavailable())
        {
            if (std::expected<void, IoError> ended = end_conversation(); !ended)
            {
                return ended;
            }
        }
        return start_troubleshooting(std::nullopt, std::move(note));
    };
    if (shelf_unavailable())
    {
        // No viewer, so no history is offered: the request is refused as any troubleshooting one is.
        return start_troubleshooting();
    }
    if (screen_size().columns < kMinContextChoiceColumns)
    {
        return refuse_ask("Make the terminal wider to review the session history: nothing was sent.");
    }
    if (!history_)
    {
        return without_history("Session history is unavailable: answered without it.");
    }
    std::optional<PreparedContext> prepared = history_->prepare_context(ask_line_, home_directory());
    if (!prepared)
    {
        return without_history("Session history is unavailable: answered without it.");
    }
    if (prepared->text.empty())
    {
        return without_history("There is no session history to send: answered without it.");
    }
    offer_ = ContextOffer{
        .start_new = start_new,
        .opened_shelf = !shelf_->wanted(),
        .executions = prepared->executions,
        .text = std::move(prepared->text)};
    // The viewer opens with Bash keeping the keyboard, showing the context from its first row.
    ShelfStep step = shelf_->wanted() ? shelf_->refresh(shelf_context()) : shelf_->toggle(shelf_context());
    if (step.refused)
    {
        offer_.reset();
        return refuse_ask("The session history could not be shown, so it was not sent.");
    }
    if (std::expected<void, IoError> opened = apply(std::move(step)); !opened)
    {
        return opened;
    }
    scroll_to_context_start();
    if (std::expected<void, IoError> drawn = apply(shelf_->refresh(shelf_context())); !drawn)
    {
        return drawn;
    }
    return write_screen(draw_thinking(screen_size()));
}

void Core::scroll_to_context_start()
{
    if (const std::optional<ShelfView> view = shelf_view())
    {
        const auto preview = std::ranges::find_if(
            view->rows,
            [](const TranscriptRow& row)
            {
                return row.exchange == kContextPreviewExchange;
            });
        if (preview != view->rows.end())
        {
            transcript_scroll_.show_from(view->rows, static_cast<std::size_t>(preview - view->rows.begin()));
        }
    }
}

std::expected<void, IoError> Core::offer_input(std::string_view bytes)
{
    // Escape or the AI shortcut cancels, as for any pending request (ASK-8). Tab and the right
    // arrow move the selection forward, the left arrow back, round the three options in both
    // directions, and Enter confirms it, each alone in its read: a read that holds anything more,
    // such as Tab and Enter together, is discarded, so no run of keys can select and confirm
    // Send at once. Nothing is forwarded to bash or replayed.
    if (paste_.in_paste())
    {
        return {};
    }
    if (bytes.ends_with('\x1b') || has_ai_shortcut(bytes))
    {
        return cancel_offer();
    }
    // A key says what Review's notice said was read: it goes, and the line is drawn without it.
    const bool had_notice = !std::exchange(offer_->notice, {}).empty();
    // The arrows as a terminal sends them in its normal and in its application cursor mode.
    if (bytes == "\t" || bytes == "\x1b[C" || bytes == "\x1bOC")
    {
        offer_->choice.next();
        return write_screen(draw_thinking(screen_size()));
    }
    if (bytes == "\x1b[D" || bytes == "\x1bOD")
    {
        offer_->choice.previous();
        return write_screen(draw_thinking(screen_size()));
    }
    if (bytes == "\r" || bytes == "\n")
    {
        return confirm_offer();
    }
    return had_notice ? write_screen(draw_thinking(screen_size())) : std::expected<void, IoError>{};
}

std::expected<void, IoError> Core::confirm_offer()
{
    switch (offer_->choice.selected)
    {
        case ContextChoice::Option::Send:
            return send_offer();
        case ContextChoice::Option::Review:
            return review_in_editor();
        case ContextChoice::Option::Cancel:
            break;
    }
    return cancel_offer();
}

std::expected<void, IoError> Core::review_in_editor()
{
    // Everything here changes the offer only through `show_edited_context`: a failure leaves the text
    // as it was, with the reason in the line, and Cancel selected. Nothing is sent.
    const auto unchanged = [this](std::string notice) -> std::expected<void, IoError>
    {
        offer_->notice = std::move(notice);
        offer_->choice = ContextChoice{};
        if (std::expected<void, IoError> drawn = apply(shelf_->refresh(shelf_context())); !drawn)
        {
            return drawn;
        }
        return write_screen(draw_thinking(screen_size()));
    };
    if (!review_editor_)
    {
        return unchanged("Review needs an editor: none is set up");
    }
    // The terminal is the editor's: the line below the prompt is removed, the screen is its own, and
    // the shelf's scrolling region is released, as for the model dialog. Ben reads no key meanwhile.
    if (std::expected<void, IoError> entered = write_screen(thinking_.hide() + std::string(kEnterScreen)); !entered)
    {
        return entered;
    }
    if (shelf_)
    {
        if (std::expected<void, IoError> released = write_screen(shelf_->own_screen_entered()); !released)
        {
            return released;
        }
    }
    if (review_editor_->keyboard != nullptr)
    {
        review_editor_->keyboard->pause();
    }
    const EditorRun run{
        .command = review_editor_->command,
        .configured = review_editor_->configured,
        .directory = review_editor_->directory,
        .terminal = review_editor_->terminal,
        .should_stop = review_editor_->shell_gone};
    std::expected<std::string, std::string> saved = edit_text(run, offer_->text);
    // Keys the editor did not read are not Ben's: they were typed for it, and a held key must not go on to
    // choose anything here.
    ::tcflush(review_editor_->terminal.input, TCIFLUSH);
    if (review_editor_->keyboard != nullptr)
    {
        review_editor_->keyboard->resume();
    }
    if (std::expected<void, IoError> shown = write_screen(kShowCursor); !shown)
    {
        return shown;
    }
    if (std::expected<void, IoError> left = leave_screen(); !left)
    {
        return left;
    }
    if (!saved)
    {
        return unchanged(saved.error());
    }
    if (*saved == offer_->text)
    {
        return unchanged("No changes saved: text is as it was");
    }
    std::expected<EditedText, std::string> edited = prepare_edited_text(*saved);
    if (!edited)
    {
        return unchanged(edited.error());
    }
    return show_edited_context(std::move(*edited));
}

std::expected<void, IoError> Core::show_edited_context(EditedText edited)
{
    // From here the text is the one the user sees, and the only one Send can approve. Nothing restores
    // what was left out or hidden before.
    offer_->text = std::move(edited.text);
    offer_->edited = true;
    offer_->redactions = edited.redactions;
    offer_->removed_characters = edited.removed_characters;
    offer_->notice.clear();
    offer_->choice = ContextChoice{};
    if (std::expected<void, IoError> refreshed = apply(shelf_->refresh(shelf_context())); !refreshed)
    {
        return refreshed;
    }
    scroll_to_context_start();
    if (std::expected<void, IoError> drawn = apply(shelf_->refresh(shelf_context())); !drawn)
    {
        return drawn;
    }
    return write_screen(draw_thinking(screen_size()));
}

std::expected<void, IoError> Core::send_offer()
{
    ContextOffer offer = std::move(*offer_);
    offer_.reset();
    // Counts only: the text itself is never kept in the transcript.
    const std::string note = offer.edited
                                 ? std::format("Session history sent (edited): {}.", context_size(offer.text.size()))
                                 : std::format(
                                       "Session history sent: {} {}, {}.", offer.executions,
                                       offer.executions == 1 ? "command" : "commands", context_size(offer.text.size()));
    // The text the user saw becomes the context, whole and unchanged. It is refused, not altered, if
    // it cannot be sent as it is. This is the one place in Ben that approves a context.
    std::expected<ai::AuthorizedContext, std::string> context =
        ai::AuthorizedContext::from_approved_text(std::move(offer.text));
    if (!context)
    {
        // Nothing was sent, and the conversation is as it was.
        if (std::expected<void, IoError> closed = close_viewer_after_offer(offer.opened_shelf); !closed)
        {
            return closed;
        }
        return refuse_ask("The session history could not be sent: " + context.error());
    }
    if (std::expected<void, IoError> closed = close_viewer_after_offer(offer.opened_shelf); !closed)
    {
        return closed;
    }
    // The conversation ends only now that the request goes (TRB-18, D-71, D-75).
    if (offer.start_new && !shelf_unavailable())
    {
        if (std::expected<void, IoError> ended = end_conversation(); !ended)
        {
            return ended;
        }
    }
    return start_troubleshooting(std::move(*context), note);
}

std::expected<void, IoError> Core::cancel_offer()
{
    const ContextOffer offer = *std::exchange(offer_, std::nullopt);
    // Nothing was sent after the classification, whose worker sent its result last: joining it
    // waits only for it to return. The conversation, the line and everything else stay.
    ask_worker_ = std::jthread{};
    pending_ask_.reset();
    ask_outcome_ = ask_outcome::Cancelled{};
    record_request_end({.status = RequestEnd::Status::Cancelled});
    if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
    {
        return hidden;
    }
    return close_viewer_after_offer(offer.opened_shelf);
}

std::expected<void, IoError> Core::close_viewer_after_offer(bool opened_shelf)
{
    // Bash has the keyboard again, and the shelf is as it was before the step: closed if it was
    // opened for it. The conversation in it is kept.
    shelf_appearance_.focus = ShelfFocus::Bash;
    if (!shelf_keys_->in_paste())
    {
        shelf_keys_->reset();
    }
    return apply(opened_shelf && shelf_->wanted() ? shelf_->toggle(shelf_context()) : shelf_->refresh(shelf_context()));
}

std::expected<void, IoError> Core::close_viewer_of_offer()
{
    // The viewer is left, and the choice is as it was first shown: nothing was chosen by reading.
    shelf_appearance_.focus = ShelfFocus::Bash;
    shelf_keys_->reset();
    offer_->choice = ContextChoice{};
    if (std::expected<void, IoError> refreshed = apply(shelf_->refresh(shelf_context())); !refreshed)
    {
        return refreshed;
    }
    return write_screen(draw_thinking(screen_size()));
}

std::expected<void, IoError> Core::clear_request_line()
{
    if (prompt_state_ != readline::PromptState::AtPrompt || shell_messages_ != ask_shell_messages_)
    {
        return {};
    }
    // Recall's replacement, with nothing to put there: only over the line as submitted, never
    // run. A line that cannot be asked for is simply left.
    if (line_access_.start_recall(
            token_, ask_line_, std::nullopt,
            [this](std::string_view keys)
            {
                return pty_.send(keys);
            },
            readline::Clock::now(), kPlacementTimeout))
    {
        placing_ = true;
        clearing_ = true;
        awaited_redraw_.reset();
    }
    return {};
}

std::expected<void, IoError> Core::cancel_ask()
{
    // The worker cannot be joined now: its provider may take a while to return. It is asked
    // to stop and set aside, and its reply will not match a pending request.
    stopping_asks_.push_back(StoppingAsk{.id = *pending_ask_, .worker = std::move(ask_worker_)});
    stopping_asks_.back().worker.request_stop();
    pending_ask_.reset();
    classifying_ = false;
    ask_outcome_ = ask_outcome::Cancelled{};
    record_request_end({.status = RequestEnd::Status::Cancelled});
    if (const std::optional<PendingTroubleshooting> cancelled = std::exchange(troubleshoot_, std::nullopt))
    {
        transcript_.resolve(cancelled->exchange, Cancelled{});
        if (std::expected<void, IoError> refreshed = apply(shelf_->refresh(shelf_context())); !refreshed)
        {
            return refreshed;
        }
    }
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
    std::string rejected = "No suggested command could be placed.";
    if (reply.result)
    {
        if (auto* success = std::get_if<ai::command_reply::Success>(&reply.result->outcome))
        {
            std::expected<Suggestion, CommandLineError> suggestion = placeable_suggestion(*success);
            RequestEnd end{.status = RequestEnd::Status::Succeeded};
            end.suggestions.push_back(
                {.command = success->suggestion.command,
                 .description = success->suggestion.description,
                 .placeable = suggestion.has_value()});
            if (suggestion)
            {
                record_request_end(end);
                ask_outcome_ = ask_outcome::Suggested{.suggestions = {*suggestion}};
                // The thinking line stays until bash acknowledges the placement.
                if (asked_)
                {
                    asked_->command = suggestion->command.text();
                }
                suggestions_ = SuggestionState{.suggestion = std::move(*suggestion)};
                return place(suggestions_->suggestion, ask_line_, true);
            }
            ask_outcome_ = ask_outcome::Suggested{.suggestions = {}};
            // Why, in Ben's own words only: neither the rejected command nor its description is
            // shown (CMD-6). The line keeps the question; nothing is placed or run.
            rejected =
                std::format("No suggested command could be placed: it {}.", rejection_reason(suggestion.error()));
            end.status = RequestEnd::Status::Failed;
            end.error_message = rejected;
            record_request_end(end);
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
        record_request_end({.status = RequestEnd::Status::Failed, .error_message = status});
        return show_status(status);
    }
    if (auto* unable = std::get_if<ai::command_reply::Unable>(&reply.result->outcome))
    {
        std::string status =
            unable->reason.empty() ? "No command suggested." : "No command suggested: " + unable->reason;
        record_request_end({.status = RequestEnd::Status::Unable, .text = unable->reason});
        ask_outcome_ = ask_outcome::Unable{.reason = std::move(unable->reason)};
        // The reason may be a sentence or two: up to three rows (SUG-7).
        return show_status(status, kUnableLines);
    }
    return show_status(rejected);
}

std::expected<void, IoError> Core::place(const Suggestion& suggestion, const std::string& expected, bool type_out)
{
    std::optional<std::string> not_sent;
    if (prompt_state_ != readline::PromptState::AtPrompt || shell_messages_ != ask_shell_messages_)
    {
        // The line asked about may be gone: never replace an unrelated line (SH-8).
        not_sent = "bash is no longer at the prompt it was asked from";
    }
    else if (std::expected<void, readline::LineError> started = line_access_.start_place(
                 token_, expected, suggestion.command,
                 [this](std::string_view keys)
                 {
                     return pty_.send(keys);
                 },
                 readline::Clock::now(), kPlacementTimeout, refinement_.has_value());
             !started)
    {
        not_sent = readline::to_string(started.error());
    }
    if (not_sent)
    {
        std::string status = "The suggestion was not placed: " + *not_sent + ".";
        placement_outcome_ = placement_outcome::NotSent{.reason = std::move(*not_sent)};
        // A command never placed is nothing bash holds.
        suggestions_.reset();
        if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
        {
            return hidden;
        }
        return show_status(status);
    }
    placing_ = true;
    if (type_out)
    {
        // Bash's redraw of the line with the command, once placed, is typed out (SUG-12).
        awaited_redraw_ = AwaitedRedraw{
            .command = suggestion.command.text(),
            .until = readline::Clock::now() + kPlacementTimeout + kRedrawWait,
        };
    }
    else
    {
        // Shown at once: no earlier command's redraw is awaited any more either.
        awaited_redraw_.reset();
    }
    return {};
}

std::expected<void, IoError> Core::start_recall()
{
    suggestions_.reset();
    owned_.reset();
    step_.reset();
    std::vector<std::string> recalled;
    if (history_)
    {
        recalled = history_->recall();
    }
    // A history that could not open, or that a failure stopped, holds only part of the
    // session, so recall offers none of it (HIST-21).
    if (!history_ || history_->stopped())
    {
        return show_status("Session history is unavailable.");
    }
    std::vector<CommandLine> requests;
    for (const std::string& text : recalled)
    {
        // Placed only as a `CommandLine`: one that is not is skipped (AIH-12).
        if (std::expected<CommandLine, CommandLineError> request = CommandLine::create(text))
        {
            requests.push_back(std::move(*request));
        }
    }
    if (requests.empty())
    {
        return show_status("No requests to recall yet.");
    }
    recall_ = RecallState{.requests = std::move(requests)};
    return place_recalled(0, "");
}

std::expected<void, IoError> Core::browse_recall(CycleDirection direction)
{
    RecallState& state = *recall_;
    std::optional<std::size_t> target;
    if (direction == CycleDirection::Previous)
    {
        // Ctrl+Up: older. At the oldest there is nothing further, as with Bash's own Up.
        if (state.shown + 1 >= state.requests.size())
        {
            return write_screen(kBell);
        }
        target = state.shown + 1;
    }
    else if (state.shown > 0)
    {
        target = state.shown - 1;
    }
    // Ctrl+Down on the newest leaves `target` empty: the empty line, and recall ends.
    state.cursor_at_end = false;
    return place_recalled(target, state.requests[state.shown].text());
}

std::expected<void, IoError> Core::place_recalled(std::optional<std::size_t> target, std::string_view expected)
{
    std::optional<std::string> not_sent;
    std::optional<CommandLine> request;
    if (target)
    {
        request = recall_->requests[*target];
    }
    if (prompt_state_ != readline::PromptState::AtPrompt)
    {
        not_sent = "bash is not at its prompt";
    }
    else if (std::expected<void, readline::LineError> started = line_access_.start_recall(
                 token_, expected, request,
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
        std::string status = "The line was not replaced: " + *not_sent + ".";
        placement_outcome_ = placement_outcome::NotSent{.reason = std::move(*not_sent)};
        recall_.reset();
        return show_status(status);
    }
    placing_ = true;
    recalling_ = RecallPlacement{.target = target};
    // Shown at once, never typed out.
    awaited_redraw_.reset();
    return {};
}

std::expected<void, IoError> Core::handle_recall_placement(
    const readline::PlacementMessage& reply,
    std::optional<std::size_t> target)
{
    if (reply.result == readline::PlacementResult::Placed)
    {
        placement_outcome_ = placement_outcome::Placed{.command = reply.line};
        if (recall_ && target)
        {
            recall_->shown = *target;
            recall_->active = true;
            recall_->cursor_at_end = true;
            recall_->mode = reply.mode;
        }
        else
        {
            // The empty line is back: recall has ended.
            recall_.reset();
        }
        return {};
    }
    placement_outcome_ = placement_outcome::Refused{.result = reply.result};
    // The line is the user's: bash replaced nothing.
    recall_.reset();
    return show_status(refusal_text(reply.result, true));
}

std::expected<void, IoError> Core::handle_placement(const readline::PlacementMessage& reply)
{
    placing_ = false;
    if (std::exchange(clearing_, false))
    {
        // Refused: the line was changed, and is the user's.
        if (reply.result == readline::PlacementResult::Placed)
        {
            placement_outcome_ = placement_outcome::Placed{.command = reply.line};
        }
        else
        {
            placement_outcome_ = placement_outcome::Refused{.result = reply.result};
        }
        return {};
    }
    if (const std::optional<RecallPlacement> recalled = std::exchange(recalling_, std::nullopt))
    {
        return handle_recall_placement(reply, recalled->target);
    }
    if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
    {
        return hidden;
    }
    if (reply.result == readline::PlacementResult::Placed)
    {
        // Placed, not executed, with the cursor at the end. Readline redraws the line after
        // bash's handler, unless the redraw has come already and is being typed.
        placement_outcome_ = placement_outcome::Placed{.command = reply.line};
        // Bash placed it: the command is Ben's own from here.
        owned_ = std::exchange(asked_, std::nullopt);
        step_.reset();
        if (suggestions_ && suggestions_->explained)
        {
            step_ = suggestions_->suggestion.command.text();
        }
        if (awaited_redraw_)
        {
            awaited_redraw_->until = readline::Clock::now() + kRedrawWait;
        }
        if (suggestions_)
        {
            suggestions_->active = true;
            suggestions_->cursor_at_end = true;
            suggestions_->mode = reply.mode;
        }
        return {};
    }
    awaited_redraw_.reset();
    placement_outcome_ = placement_outcome::Refused{.result = reply.result};
    // Refused: the line is the user's, and nothing was placed. A refinement's earlier record
    // stays, as bash's does.
    suggestions_.reset();
    return show_status(refusal_text(reply.result, false));
}

std::expected<void, IoError> Core::placement_timed_out()
{
    placing_ = false;
    awaited_redraw_.reset();
    placement_outcome_ = placement_outcome::NotConfirmed{};
    // Bash may have placed it or not: nothing it holds is known any more.
    suggestions_.reset();
    owned_.reset();
    step_.reset();
    clearing_ = false;
    recall_.reset();
    recalling_.reset();
    if (std::expected<void, IoError> hidden = write_screen(thinking_.hide()); !hidden)
    {
        return hidden;
    }
    return show_status("Placement not confirmed.");
}

std::expected<void, IoError> Core::show_status(std::string_view message, std::size_t max_lines)
{
    // Drawn relative to the cursor, which must be where readline left it, on the indicator's
    // row.
    if (std::expected<void, IoError> finished = write_screen(typing_.finish() + indicator_.hide()); !finished)
    {
        return finished;
    }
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
    status_lines_ = max_lines;
    return write_screen(toast_.show(status_, screen_size(), readline::Clock::now(), kStatusLifetime, status_lines_));
}

std::expected<void, IoError> Core::leave_screen()
{
    if (std::expected<void, IoError> left = write_screen(kLeaveScreen); !left)
    {
        return left;
    }
    if (shelf_)
    {
        if (std::expected<void, IoError> restored = write_screen(shelf_->own_screen_left()); !restored)
        {
            return restored;
        }
    }
    const std::string output = std::exchange(output_while_dialog_, std::string{});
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
    if (shelf_)
    {
        if (std::expected<void, IoError> released = write_screen(shelf_->own_screen_entered()); !released)
        {
            return released;
        }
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
            }
        }
    }
    if (std::expected<void, IoError> closed = close_model_dialog(); !closed)
    {
        return closed;
    }
    // Only a dialog opened with the cursor at the end of the line leaves a redraw that the toast can follow.
    if (!model_dialog_at_line_end_)
    {
        return {};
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
    // Shown only at bash's prompt. Readline redraws the prompt and the line after the activation key's handler, while
    // a dialog is open, leaving the cursor where it was in the line; that output is displayed as the dialog closes.
    // Output that ends a line cannot be that redraw: the cursor is no longer on the prompt.
    if (prompt_state_ != readline::PromptState::AtPrompt || at_line_start())
    {
        return {};
    }
    if (std::expected<void, IoError> finished = write_screen(typing_.finish() + indicator_.hide()); !finished)
    {
        return finished;
    }
    return write_screen(toast_.show(message, screen_size(), readline::Clock::now()));
}

std::string_view Core::hold_exit_line(std::string_view output)
{
    if (!output.ends_with(kExitLine) || !held_exit_.empty() || typing_.active())
    {
        return output;
    }
    const std::string_view before = output.substr(0, output.size() - kExitLine.size());
    // Only a line of its own: after a line ending, or where readline just accepted a line. Anything else, such as
    // the echo of typed text after the prompt, is not bash's line.
    std::string context = displayed_tail_;
    context.append(before.substr(before.size() > kDisplayedTail ? before.size() - kDisplayedTail : 0));
    if (!context.empty() && !context.ends_with('\n') && !context.ends_with(kLineAccepted))
    {
        return output;
    }
    held_exit_ = kExitLine;
    held_exit_until_ = readline::Clock::now() + kExitLineHold;
    return before;
}

std::expected<void, IoError> Core::release_exit_line()
{
    const std::string line = std::exchange(held_exit_, {});
    held_exit_until_.reset();
    return display(line);
}

void Core::drop_exit_line()
{
    held_exit_.clear();
    held_exit_until_.reset();
    // The cursor is where the line would have started, at the start of an empty line, though the last byte shown
    // may be a carriage return.
    if (!last_displayed_ || *last_displayed_ == '\r')
    {
        last_displayed_ = '\n';
    }
    displayed_tail_.clear();
}

void Core::note_displayed(std::string_view output)
{
    last_displayed_ = output.back();
    displayed_tail_.append(output.substr(output.size() > kDisplayedTail ? output.size() - kDisplayedTail : 0));
    if (displayed_tail_.size() > kDisplayedTail)
    {
        displayed_tail_.erase(0, displayed_tail_.size() - kDisplayedTail);
    }
}

std::expected<void, IoError> Core::display(std::string_view output)
{
    if (!shelf_ || output.empty())
    {
        return present(output);
    }
    // Only what reaches the screen is changed; execution capture has the bytes as bash wrote
    // them.
    ShelfStep step = shelf_->output(output, shelf_context());
    if (std::expected<void, IoError> presented = present(std::exchange(step.screen, {})); !presented)
    {
        return presented;
    }
    return apply(std::move(step));
}

std::expected<void, IoError> Core::present(std::string_view output)
{
    if (output.empty())
    {
        return {};
    }
    if (typing_.active())
    {
        // Output after a command being typed comes after all of it, in order: readline may
        // finish its redraw in a second write.
        note_displayed(output);
        typing_.append(output);
        // A command typed slowly never holds back much of a noisy program's output.
        if (typing_.waiting_bytes() > kMaxOutputWhileTyping)
        {
            return write_screen(typing_.finish());
        }
        return {};
    }
    // The toast, the thinking line and the indicator are drawn relative to the cursor, which
    // the output is about to move. The indicator is drawn again afterwards, while it is wanted
    // (`update_indicator`).
    const bool status_shown = status_follows_output_ && toast_.visible();
    if (std::expected<void, IoError> removed = write_screen(toast_.dismiss() + thinking_.hide() + indicator_.hide());
        !removed)
    {
        return removed;
    }
    note_displayed(output);
    if (awaited_redraw_)
    {
        // Readline's redraw of the line with the placed command: typed out (SUG-12). Its
        // start, which clears the old line and draws the prompt, is written at once. The
        // thinking line is not drawn again: bash's acknowledgement came first, or comes in
        // this same output.
        if (std::optional<std::string> now =
                typing_.start(output, awaited_redraw_->command, readline::Clock::now(), insert_delay_))
        {
            awaited_redraw_.reset();
            status_follows_output_ = false;
            typing_size_ = screen_size();
            return write_screen(*now);
        }
    }
    if (std::expected<void, IoError> written = write_screen(output); !written)
    {
        return written;
    }
    if (thinking())
    {
        // Below where the output leaves the cursor: after readline's redraw, below the line.
        return write_screen(draw_thinking(screen_size()));
    }
    if (status_shown && prompt_state_ == readline::PromptState::AtPrompt)
    {
        // Readline's redraw after bash's handler, or other output at the prompt.
        return write_screen(
            toast_.show(status_, screen_size(), readline::Clock::now(), kStatusLifetime, status_lines_));
    }
    status_follows_output_ = false;
    return {};
}

std::expected<void, IoError> Core::update_indicator()
{
    // Below the line, only where nothing else is: not while the command is being typed, a
    // request or placement is pending, or the toast or a status is shown, and only while the
    // cursor is where bash left it, at the end of the line.
    const bool wanted = suggestions_ && suggestions_->active && suggestions_->cursor_at_end && !waiting() &&
                        !typing_.active() && !toast_.visible() && !model_dialog_ &&
                        prompt_state_ == readline::PromptState::AtPrompt;
    if (!wanted)
    {
        return write_screen(indicator_.hide());
    }
    if (const WindowSize size = screen_size(); !indicator_.visible() || indicator_.size() != size)
    {
        const std::string_view shortcut = ai_shortcut_key(handoff_.ai_shortcut()).name;
        // The hint under a troubleshooting command says what to do where the viewer cannot be drawn.
        std::string text = indicator_text(shortcut, charset_);
        if (suggestions_->explained)
        {
            text = shelf_unavailable() ? "Make the terminal larger to view the AI explanation"
                                       : explanation_hint_text(ai_shortcut_key(shelf_options_.focus_shortcut).name);
        }
        return write_screen(indicator_.show(text, size));
    }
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

bool Core::has_ai_shortcut(std::string_view bytes) const
{
    return bytes.find(ai_shortcut_key(handoff_.ai_shortcut()).bytes) != std::string_view::npos;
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
        if (capture_)
        {
            const SystemTime now = std::chrono::system_clock::now();
            record_execution(
                *message == readline::ShellMessage::Prompt
                    ? capture_->prompt(readline::parse_prompt_report(*authenticated), now)
                    : capture_->start(readline::parse_start_report(*authenticated), now));
        }
        // A new prompt or a command: the line asked about, or placed, is gone, and bash has
        // forgotten the question.
        ++shell_messages_;
        awaited_redraw_.reset();
        suggestions_.reset();
        owned_.reset();
        step_.reset();
        shortcut_from_shelf_ = false;
        recall_.reset();
        escape_toggle_until_.reset();
        if (*message == readline::ShellMessage::Prompt)
        {
            handoff_.prompt_shown();
            // Once, at the first prompt: whether this terminal can have the shelf at all.
            if (shelf_ && focus_available_)
            {
                if (std::expected<void, IoError> probed = apply(shelf_->probe(readline::Clock::now())); !probed)
                {
                    return probed;
                }
            }
        }
        if (*message == readline::ShellMessage::Start)
        {
            if (std::optional<readline::Resolution> resolution = handoff_.command_started())
            {
                return resolve(std::move(*resolution));
            }
        }
    }
    else if (authenticated->fields() == "focus-available")
    {
        focus_available_ = true;
    }
    else if (const std::optional<readline::SubmittedLine> line = readline::parse_submitted_line(*authenticated))
    {
        if (capture_)
        {
            capture_->submitted(*line);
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
        // Bash's last word on the ask sequence Esc sent: it toggled, or declined an edited line.
        if (std::holds_alternative<readline::activation_message::Toggled>(*activation) ||
            std::holds_alternative<readline::activation_message::Declined>(*activation))
        {
            escape_toggle_until_.reset();
        }
        if (const auto* toggled = std::get_if<readline::activation_message::Toggled>(&*activation);
            toggled != nullptr && suggestions_)
        {
            // Bash left the question or the selected command on the line, cursor at the end,
            // before any key held meanwhile is handled. The command, as bash checked it, resumes
            // suggestion mode; the question suspends it, and Ctrl+Up and Ctrl+Down are bash's.
            const bool command = toggled->shown == readline::Shown::Command;
            suggestions_->active = command;
            suggestions_->cursor_at_end = command;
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
