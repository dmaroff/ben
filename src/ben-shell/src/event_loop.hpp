// The core event loop (ARCHITECTURE.md, "Runtime and Concurrency"). Private to ben-shell.
//
// The core runs on one thread and receives every event. It alone decides what is written to
// bash and to the screen. Producer threads only read and send events:
// - the keyboard reader sends what the user types;
// - the output reader sends bash's output, with Ben's messages already separated out.
//
// The event queue is bounded, so a producer waits when the core falls behind, instead of
// using more and more memory. Closing the queue ends the loop and releases any producer
// waiting on it.
//
// Bytes for bash go through the core's `PtyWriter`, the only writer of the PTY (see
// `pty_writer.hpp`).
//
// The core also owns the session token, `LineAccess`, the prompt state and the session's
// machine fingerprint. It authenticates each of Ben's messages once, then gives a prompt
// message to the prompt state, an activation message to the activation key's `Handoff`, the
// Bash version report to the fingerprint, and anything else to `LineAccess`.
//
// The fingerprint's platform facts are collected once, when the session starts. Its Bash
// version comes from the integration script's first authenticated `version=` report; a
// report without the token, or any later one, changes nothing. Nothing sends the fingerprint
// yet.
//
// Focus decides where typed bytes go. With shell focus they go through `Handoff`, which
// forwards them to bash unchanged, except that after an activation key at the prompt it holds
// them until bash confirms. On confirmation the held bytes go to the Chat preview, which then
// has focus: it is shown on the alternate screen, and bash receives nothing until `Ctrl+]` or
// Escape returns focus to the shell. Held bytes never reach bash; when a hold fails, the bell
// rings. The preview exists only when bash has bound the key, which `run` asks for with
// `BEN_CHAT_PREVIEW=1`.
//
// Alt+M at the prompt opens the model dialog the same way (see `model_dialog.hpp`). Its `E`
// reads the models on a second worker thread, which sends them back as an event; Enter saves
// the choice through `ModelEditing::save`, then the dialog closes and Chat uses the new model
// from its next question. A question already sent keeps its provider, which is never
// destroyed while it answers. Back at the shell, a toast below the prompt confirms the model
// (see `toast.hpp`); it is removed before anything else is displayed.
//
// The AI shortcut at the prompt (D-37) uses the same handoff. Bash's confirmation carries the
// line, which the core checks (`check_request_line`) and, if it may be sent, sends with the
// machine fingerprint to the provider's `generate_commands` on a worker thread of its own.
// From the confirmation until the reply, `Thinking, please wait...` is shown below the prompt
// (`ThinkingLine`), and every key typed is discarded, Enter included, never forwarded or
// replayed (ASK-6), except Escape, which cancels the request (ASK-8). The reply's placeable
// commands are kept as the ask's outcome, and the first is placed (SUG-1): the core sends a
// conditional `place` request over the line it asked about (`LineAccess::start_place`), and
// bash replaces the line only if it is still exactly that line, then acknowledges. Until the
// acknowledgement, the thinking line stays and keys are still discarded, Escape included: the
// request cannot be taken back. It is sent only while bash is at its prompt, and only if bash
// has reported no prompt and no command start since it confirmed the request. Nothing is ever
// executed, and no key that submits the line is sent. A line that cannot be sent, an error,
// `unable`, no command that passes `CommandLine`, and a placement bash refuses or does not
// confirm ring the bell and show a short status below the prompt (SUG-7), which bash's output
// moves below the line again until a key is typed or it fades.
//
// From an acknowledged placement until Enter, a prompt or command start, the AI shortcut or
// the first Up or Down, the first Up or Down that arrives whole in one read, at the prompt and
// outside a paste, is sent with `kRestoreSequence` in front, in the same write (SUG-10, D-40).
// Bash's `__ben_restore` then puts the question back if the line is still exactly the
// suggestion, before readline moves through the history, so returning to the unfinished line
// shows the question. An edited line stays as it is.
//
// Cancelling is immediate and does not wait for the provider. The request's worker is asked
// to stop, which ends its network transfer soon after where it can, and is set aside; its
// reply, whenever it comes, is not for the pending request and is ignored, and the worker is
// joined then. So a new request can start at once, while a cancelled one is still ending.
//
// A question submitted in Chat goes to the provider on a worker thread, which sends the reply
// back as an event, so the core never waits for it. One question is answered at a time; a
// reply that is not for the pending question is ignored. The core owns the worker and joins
// it when it is destroyed, after restoring the shell's screen: no thread outlives the core.
//
// A line request, a hold or a pending Escape never blocks the loop: the loop waits for events
// no longer than the earliest deadline, and checks the deadlines after every event, so
// continuous output cannot postpone a timeout.

#pragma once

#include "ben/ai.hpp"
#include "ben/fingerprint.hpp"
#include "ben/shell/chat_settings.hpp"
#include "ben/shell/run.hpp"
#include "chat_preview.hpp"
#include "event_queue.hpp"
#include "io_error.hpp"
#include "model_dialog.hpp"
#include "pty_writer.hpp"
#include "readline/activation.hpp"
#include "readline/filter.hpp"
#include "readline/line_access.hpp"
#include "readline/message.hpp"
#include "readline/prompt.hpp"
#include "request_line.hpp"
#include "session_token.hpp"
#include "suggestions.hpp"
#include "terminal.hpp"
#include "toast.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace ben::shell
{

// How many events can wait for the core before producers have to wait.
inline constexpr std::size_t kEventCapacity = 64;

// The alternatives of `Event`.
namespace event
{

// Bytes typed by the user, unchanged.
struct Input
{
    std::string bytes;
};

// A chunk of bash's output: the bytes to display, and the payloads of Ben's messages.
struct Output
{
    readline::FilterOutput output;
};

// Bash's output has ended, usually because bash exited.
struct OutputClosed
{
};

// A provider's answer to question `id`, from the core's worker thread.
struct Reply
{
    std::uint64_t id = 0;
    ai::ReplyResult result;
};

// The provider's answer to the AI shortcut's request `id`, from the core's ask worker.
struct CommandReply
{
    std::uint64_t id = 0;
    ai::CommandReplyResult result;
};

// The models for the model dialog's listing `id`, from the core's listing thread.
struct ModelsListed
{
    std::uint64_t id = 0;
    std::expected<ModelOptions, std::string> result;
};

} // namespace event

using Event = std::
    variant<event::Input, event::Output, event::OutputClosed, event::Reply, event::CommandReply, event::ModelsListed>;
using EventQueue = Queue<Event>;

// Starts the thread that reads the keyboard `keyboard` and sends what it reads to `events`.
// It ends at the end of the input, when `events` is closed, or when `stop` (a
// `StopSignal`'s descriptor) is raised. Throws `std::system_error` if the thread cannot be
// started.
[[nodiscard]] std::jthread start_keyboard_reader(int keyboard, EventQueue& events, int stop);

// Starts the thread that reads bash's output from the non-blocking `output`, separates Ben's
// messages from it, and sends it to `events`. When the output ends, it sends any bytes still
// held by the filter, then `OutputClosed`. It also ends when `events` is closed or `stop` is
// raised. Throws `std::system_error` if the thread cannot be started.
[[nodiscard]] std::jthread start_output_reader(int output, EventQueue& events, int stop);

// The alternatives of `LineOutcome`.
namespace line_outcome
{

// Bash's authenticated reply.
struct Line
{
    readline::BashLineMessage message;

    bool operator==(const Line&) const = default;
};

// No reply in time. Line requests are now suspended for the session.
struct TimedOut
{
    bool operator==(const TimedOut&) const = default;
};

// Bash's output ended while the request was pending.
struct ShellExited
{
    bool operator==(const ShellExited&) const = default;
};

} // namespace line_outcome

// How the last line request ended.
using LineOutcome = std::variant<line_outcome::Line, line_outcome::TimedOut, line_outcome::ShellExited>;

// The alternatives of `AskOutcome`.
namespace ask_outcome
{

// The line could not be sent; nothing was.
struct Refused
{
    RequestLineError error;

    bool operator==(const Refused&) const = default;
};

// The request failed: no reply, or one that was refused, cut off or malformed.
struct Failed
{
    std::string message;

    bool operator==(const Failed&) const = default;
};

// The provider could give no command, and said why.
struct Unable
{
    std::string reason;

    bool operator==(const Unable&) const = default;
};

// The user cancelled the request with Escape. Nothing that comes for it is used.
struct Cancelled
{
    bool operator==(const Cancelled&) const = default;
};

// The commands of a successful reply that pass `CommandLine`, best first. Empty when none
// passes.
struct Suggested
{
    std::vector<Suggestion> suggestions;

    bool operator==(const Suggested&) const = default;
};

} // namespace ask_outcome

// How the last AI shortcut request ended. `Suggested` with commands is followed by a
// placement (`PlacementOutcome`).
using AskOutcome = std::variant<
    ask_outcome::Refused,
    ask_outcome::Failed,
    ask_outcome::Unable,
    ask_outcome::Cancelled,
    ask_outcome::Suggested>;

// The alternatives of `PlacementOutcome`.
namespace placement_outcome
{

// Bash acknowledged it: the line holds the command, not executed.
struct Placed
{
    std::string command;

    bool operator==(const Placed&) const = default;
};

// Bash refused it, and the line is unchanged.
struct Refused
{
    readline::PlacementResult result = readline::PlacementResult::Changed;

    bool operator==(const Refused&) const = default;
};

// Bash did not reply in time. Line requests are now suspended for the session.
struct NotConfirmed
{
    bool operator==(const NotConfirmed&) const = default;
};

// The request could not be sent: bash was not at its prompt, had started a command or shown
// a prompt since the request, or line requests were unavailable.
struct NotSent
{
    std::string reason;

    bool operator==(const NotSent&) const = default;
};

} // namespace placement_outcome

// How the placement of the last request's first suggestion ended.
using PlacementOutcome = std::variant<
    placement_outcome::Placed,
    placement_outcome::Refused,
    placement_outcome::NotConfirmed,
    placement_outcome::NotSent>;

// What answers Chat's questions and the AI shortcut's requests: the provider, and the queue
// its replies come back on. Both are borrowed, and must outlive the core, which joins its
// workers when it is destroyed.
struct Assistant
{
    const ai::Provider* provider;
    EventQueue& replies;
};

// What the model dialog shows and may change. `events` is borrowed, and must outlive the
// core, which joins its listing thread when it is destroyed.
struct ModelSession
{
    ChatSettings settings;
    ModelEditing editing;
    // A provider for a newly saved model, for Chat's next questions; null when Chat has
    // none. The one it replaces must stay alive until the session ends.
    std::function<const ai::Provider*(const std::string& model)> use_model;
    EventQueue& events;
    // What the dialog's border and title are drawn with.
    Charset charset = Charset::Utf8;
};

// The core: owns everything written to bash and to the screen, the session token, the line
// requests, the prompt state, the Chat preview and its worker thread.
class Core
{
public:
    // `screen` is the descriptor the user sees, normally standard output; it must outlive
    // the core.
    Core(PtyWriter pty, int screen, SessionToken token, readline::LineAccess line_access);

    // Not copyable or movable: the core is the single owner of what it writes and of its
    // worker, and stays where it was created.
    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;
    Core(Core&&) = delete;
    Core& operator=(Core&&) = delete;

    // Restores the shell's screen if Chat is still shown, then waits for the worker, if a
    // question is still being answered. That wait lasts as long as the provider takes to
    // return, so the provider must be told to stop first. The worker's reply is dropped: the
    // queue must be closed by then, or still have room.
    ~Core();

    // Lets Chat's questions be answered by `assistant`. Chat names it before anything is
    // submitted. Call before `run`.
    void set_assistant(Assistant assistant);

    // Which key is the AI shortcut (`ai-shortcut`). Ctrl+Space unless set. Call before `run`.
    void set_ai_shortcut(AiShortcut shortcut);

    // Replaces how the core reads the terminal's size, which is otherwise `terminal_size`, or
    // 24 rows of 80 columns when that fails. For tests. Call before `run`.
    void set_screen_size(std::function<WindowSize()> screen_size);

    // Lets Alt+M show and change the model. Without it, a confirmed Alt+M rings the bell.
    // Call before `run`.
    void set_model_session(ModelSession session);

    // The session's machine fingerprint, with the platform facts collected when the session
    // started. Without it, every fact is `unknown`. Its Bash version is replaced by the
    // first report from bash. Call before `run`.
    void set_machine_fingerprint(ai::MachineFingerprint fingerprint);

    // Asks bash for the current line. The reply, or the timeout, is handled by `run`. Not
    // used by the running application until the Chat Component needs it.
    [[nodiscard]] std::expected<void, readline::LineError> start_read(readline::Clock::duration timeout);

    // Handles events until bash's output ends or `events` is closed. Typed bytes go to bash or
    // to Chat, output is displayed as it arrives, or kept while Chat is shown, and each message
    // payload is handled. Fails only if the screen cannot be written.
    [[nodiscard]] std::expected<void, IoError> run(EventQueue& events);

    // Whether bash's output left the cursor at the start of an empty line, as far as the
    // core can tell: its last byte was a line feed, or nothing was displayed. A carriage
    // return alone does not count: the text after it on the line is still shown.
    [[nodiscard]] bool at_line_start() const;

    // Where bash is, from its authenticated prompt messages.
    [[nodiscard]] readline::PromptState prompt_state() const
    {
        return prompt_state_;
    }

    // How the last line request ended, if one has.
    [[nodiscard]] const std::optional<LineOutcome>& outcome() const
    {
        return outcome_;
    }

    // How the last AI shortcut request ended, if one has.
    [[nodiscard]] const std::optional<AskOutcome>& ask_outcome() const
    {
        return ask_outcome_;
    }

    // Whether an AI shortcut request is waiting for its reply.
    [[nodiscard]] bool asking() const
    {
        return pending_ask_.has_value();
    }

    // Whether a placement is waiting for bash's acknowledgement.
    [[nodiscard]] bool placing() const
    {
        return placing_;
    }

    // How the last placement ended, if one has.
    [[nodiscard]] const std::optional<PlacementOutcome>& placement_outcome() const
    {
        return placement_outcome_;
    }

    // Whether the next Up or Down will be preceded by the restore sequence.
    [[nodiscard]] bool restore_window_open() const
    {
        return restore_window_;
    }

    // Whether bash reported that the user's configuration binds the AI shortcut, so it is
    // unavailable in this session.
    [[nodiscard]] bool ask_conflict() const
    {
        return ask_conflict_;
    }

    // The session's machine fingerprint, with the Bash version once bash has reported it.
    [[nodiscard]] const ai::MachineFingerprint& machine_fingerprint() const
    {
        return fingerprint_;
    }

private:
    // Sends typed bytes to Chat while it has focus, and otherwise through `Handoff`.
    [[nodiscard]] std::expected<void, IoError> handle_input(std::string_view bytes);
    // Forwards typed bytes to bash, except those `Handoff` holds.
    [[nodiscard]] std::expected<void, IoError> shell_input(std::string_view bytes);
    // Ends a hold: shows Chat with the held bytes, or rings the bell for discarded ones.
    [[nodiscard]] std::expected<void, IoError> resolve(readline::Resolution resolution);
    // Checks the line bash confirmed for the AI shortcut and, if it may be sent, sends it to
    // the provider on the ask worker. Otherwise rings the bell.
    [[nodiscard]] std::expected<void, IoError> start_ask(const std::string& line);
    // Cancels the pending AI shortcut request at once: asks its worker to stop, sets it aside,
    // and removes the thinking line. Keys reach bash again.
    [[nodiscard]] std::expected<void, IoError> cancel_ask();
    // Keeps the outcome of the pending request and places its first placeable command;
    // otherwise removes the thinking line, rings the bell and shows why. A reply for a
    // cancelled request only ends its worker.
    [[nodiscard]] std::expected<void, IoError> handle_command_reply(event::CommandReply reply);
    // Sends the conditional placement of `suggestion` over the line asked about. If it cannot
    // be sent, removes the thinking line, rings the bell and shows why.
    [[nodiscard]] std::expected<void, IoError> place(const Suggestion& suggestion);
    // Ends the pending placement with bash's reply.
    [[nodiscard]] std::expected<void, IoError> handle_placement(const readline::PlacementMessage& reply);
    // Ends the pending placement that bash did not confirm in time.
    [[nodiscard]] std::expected<void, IoError> placement_timed_out();
    // Rings the bell and shows `message` below the prompt, as a status that bash's output at
    // the prompt moves below the line again until a key is typed or it fades.
    [[nodiscard]] std::expected<void, IoError> show_status(std::string_view message);
    // Whether the thinking line is wanted: a request or its placement is pending.
    [[nodiscard]] bool thinking() const
    {
        return pending_ask_ || placing_;
    }
    // The terminal's size, as `set_screen_size` decides.
    [[nodiscard]] WindowSize screen_size() const;
    // Sends the question just submitted in Chat, if any, to the provider on the worker.
    void send_question();
    // Shows the reply to the pending question. Chat keeps it while hidden.
    [[nodiscard]] std::expected<void, IoError> handle_reply(event::Reply reply);
    [[nodiscard]] std::expected<void, IoError> draw_chat();
    // Returns to the shell's screen, as it was, and displays the output kept meanwhile.
    [[nodiscard]] std::expected<void, IoError> close_chat();
    // Shows the model dialog with the bytes held after Alt+M.
    [[nodiscard]] std::expected<void, IoError> open_model_dialog(std::string_view held);
    // Passes typed bytes to the model dialog, and acts on what it asks for.
    [[nodiscard]] std::expected<void, IoError> model_input(std::string_view bytes);
    // Starts reading the models for the dialog, or says why it cannot.
    void list_models();
    // Saves `model` and closes the dialog, or shows why it could not be saved.
    [[nodiscard]] std::expected<void, IoError> choose_model(const std::string& model);
    // Shows the models read for the dialog, if they are still wanted.
    [[nodiscard]] std::expected<void, IoError> handle_models(event::ModelsListed listed);
    [[nodiscard]] std::expected<void, IoError> draw_model_dialog();
    // Closes the dialog with nothing changed, and stops a listing in progress.
    [[nodiscard]] std::expected<void, IoError> close_model_dialog();
    // Shows `message` in a toast below the prompt, when the row below the cursor is free.
    [[nodiscard]] std::expected<void, IoError> show_toast(std::string_view message);
    // Leaves the alternate screen and displays the output kept while it was shown.
    [[nodiscard]] std::expected<void, IoError> leave_screen();
    // Displays bash's output on the screen, after removing the toast and the thinking line;
    // the thinking line is drawn again after it while a request is pending.
    [[nodiscard]] std::expected<void, IoError> display(std::string_view output);
    // Writes all of `bytes` to the screen.
    [[nodiscard]] std::expected<void, IoError> write_screen(std::string_view bytes) const;
    // Authenticates a payload once, then updates the prompt state, gives it to `Handoff`,
    // takes the Bash version from it, or offers it to the pending line request. A payload
    // without the token is discarded and changes nothing.
    [[nodiscard]] std::expected<void, IoError> handle_payload(const std::string& payload);

    PtyWriter pty_;
    int screen_;
    // Reads the terminal's size. Empty: `terminal_size`.
    std::function<WindowSize()> screen_size_;
    // The secret shared with this session's bash. Lent to `LineAccess` for each request.
    SessionToken token_;
    readline::LineAccess line_access_;
    readline::PromptState prompt_state_ = readline::PromptState::Unknown;
    // The facts sent with a command-generation request (FP).
    ai::MachineFingerprint fingerprint_;
    // Whether bash has reported its version. Only the first report counts.
    bool bash_version_reported_ = false;
    // Whether the user's input is inside a bracketed paste.
    readline::PasteTracker paste_;
    // The activation key: whether input is held for Chat, and what happens to it.
    readline::Handoff handoff_;
    // The Chat preview, kept while hidden so its messages stay.
    ChatPreview chat_;
    // Whether Chat is shown and has focus.
    bool chat_open_ = false;
    // Answers Chat's questions. Without it, a question gets no reply.
    std::optional<Assistant> assistant_;
    // The question awaiting a reply, and the number of the last one sent.
    std::optional<std::uint64_t> pending_question_;
    std::uint64_t last_question_ = 0;
    // The model dialog's settings and what it may change, and the dialog while it is shown.
    std::optional<ModelSession> model_session_;
    std::optional<ModelDialog> model_dialog_;
    // The terminal's size when the dialog was last drawn. It is drawn again when that changes.
    WindowSize model_dialog_size_;
    // Whether bash's cursor was at the end of the command line when the dialog opened. The
    // line cannot change while the dialog is open.
    bool model_dialog_at_line_end_ = false;
    // The toast below the prompt, while it is shown.
    Toast toast_;
    // `Thinking, please wait...` below the prompt, while an AI shortcut request is pending.
    ThinkingLine thinking_;
    // The listing the dialog waits for, and the number of the last one started.
    std::optional<std::uint64_t> pending_listing_;
    std::uint64_t last_listing_ = 0;
    // Bash's output while Chat or the model dialog is shown, displayed when it closes.
    std::string output_while_chat_;
    // The last byte of bash's output displayed, to tell whether the cursor is at the start
    // of a line.
    std::optional<char> last_displayed_;
    std::optional<LineOutcome> outcome_;
    // The AI shortcut request awaiting a reply, the number of the last one sent, and how the
    // last one ended.
    std::optional<std::uint64_t> pending_ask_;
    std::uint64_t last_ask_ = 0;
    std::optional<AskOutcome> ask_outcome_;
    bool ask_conflict_ = false;
    // The line bash confirmed for the last request, which a placement expects to replace, and
    // how many prompt and command-start messages bash had sent then. A placement is sent only
    // if none has come since.
    std::string ask_line_;
    std::uint64_t ask_shell_messages_ = 0;
    std::uint64_t shell_messages_ = 0;
    // Whether a placement awaits bash's reply, and how the last one ended.
    bool placing_ = false;
    std::optional<PlacementOutcome> placement_outcome_;
    // Whether the next Up or Down gets the restore sequence in front (SUG-10).
    bool restore_window_ = false;
    // The status shown below the prompt, and whether bash's output still moves it below the
    // line: until a key is typed or it fades.
    std::string status_;
    bool status_follows_output_ = false;
    // Answers the pending AI shortcut request. A new one replaces it only after the previous
    // reply has arrived, or once the previous request has been cancelled and its worker moved
    // to `stopping_asks_`, so the assignment never waits for a provider. Joined before the
    // members above are destroyed.
    std::jthread ask_worker_;
    // The workers of cancelled requests, each asked to stop, until their reply arrives and
    // they are joined. Each sends its reply last, so the join waits only for it to return.
    // Destroying the core asks any left to stop and joins them, as it does `ask_worker_`.
    struct StoppingAsk
    {
        std::uint64_t id = 0;
        std::jthread worker;
    };
    std::vector<StoppingAsk> stopping_asks_;
    // Answers the pending question. At most one runs: a question is sent only once the
    // previous reply has arrived, after which its worker has nothing left to do. Declared
    // last, so it is joined before anything else is destroyed.
    std::jthread worker_;
    // Reads the models for the dialog. A new listing replaces it only after asking the old
    // one to stop; destroying the core asks it to stop and joins it, before `model_session_`
    // goes.
    std::jthread lister_;
};

} // namespace ben::shell
