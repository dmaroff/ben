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
// them until bash confirms. Held bytes never reach bash; when a hold fails, the bell rings.
//
// Alt+M at the prompt opens the model dialog (see `model_dialog.hpp`), which then has focus:
// it is shown on the alternate screen, and bash receives nothing until it closes. Its `E`
// reads the models on a worker thread, which sends them back as an event; Enter saves the
// choice through `ModelEditing::save`, then the dialog closes and the next request uses the
// new model. A request already sent keeps its provider, which is never destroyed while it
// answers. Back at the shell, a toast below the prompt confirms the model
// (see `toast.hpp`); it is removed before anything else is displayed.
//
// The AI shortcut at the prompt (D-37) uses the same handoff. Bash's confirmation carries the
// line, which the core checks (`check_request_line`) and, if it may be sent, sends with the
// machine fingerprint to the provider's `generate_commands` on a worker thread of its own.
// From the confirmation until the reply, `Thinking, please wait...` is shown below the prompt
// (`LineBelow`), and every key typed is discarded, Enter included, never forwarded or
// replayed (ASK-6), except Escape and the AI shortcut, which cancel the request (ASK-8). The
// reply's placeable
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
// Readline's redraw of the line with the placed command is typed out on the screen over about
// half a second (`TypingEffect`, SUG-12): the output is only slowed down, and bash holds the
// whole command from the start. Output that comes meanwhile follows the command; a status, a
// toast or a key first writes the rest at once, and a key then acts as usual, except that a
// read holding a key that runs the line (Enter, Ctrl+J, and Ctrl+O in emacs mode) is
// discarded, with the bell, so a command is never run before it is fully shown (D-28).
//
// Bash's acknowledgement of the placement starts suggestion mode (SUG-2, SUG-5, SUG-6,
// D-40, D-64). One command is placed. A line beneath it, `Ctrl+] shows your request · or add
// a correction, then Ctrl+]`, with the configured shortcut, is drawn with the thinking line's
// technique once the command is fully shown; it is only on the screen, never part of bash's
// line. Keys that only move the cursor keep suggestion mode; any other key ends it and is
// forwarded, and so do a prompt, a command start and a new request. Every forwarded key
// removes that line first, as Enter must (SUG-6): once the cursor may have moved, the row
// below it may be part of the command line, so it is drawn again only when bash next leaves
// the cursor at the end, after a toggle. In emacs mode Esc alone puts the question back
// (SUG-11): the core forwards the ask sequence in its place, so bash's toggle does it, and no
// request can follow, as nothing is held. Until bash answers it, with `toggled` or
// `declined`, keys are discarded, so no AI shortcut reaches bash behind it whose answer could
// be taken for this one's (D-28). In vi modes Esc is forwarded.
//
// A reason for giving no command is shown below the prompt on up to three rows (SUG-7).
//
// The AI shortcut over the placed command, or over the question it replaced, swaps the two
// back and forth (SUG-10, D-43). Bash decides, by comparing the line itself with both, and
// swaps them without a request; Ben only ends its hold when bash says `toggled`, and handles
// the keys held meanwhile as if just typed, except the keys that run the line when the
// command comes back: typed before the command was on the screen, they are dropped, with the
// bell (D-28). Suggestion mode resumes with the
// command. Any other line is a new request, whose reply replaces it. Up and Down are always
// bash's own.
//
// Recall (AIH-5 to AIH-12, D-47, D-54). The AI shortcut on an exactly empty line sends no
// request: the core reads the session's distinct requests, newest first, from AI History and
// asks bash to place the newest over the empty line (`LineAccess::start_recall`), as a
// placement is made: conditionally, acknowledged, and never run. Bash forgets the question and
// the suggestion it held, so the shortcut over a recalled request submits it as a new request.
// Once placed, recall mode: Ctrl+Up and Ctrl+Down, each alone in a read at the prompt outside
// a paste, place the next older or newer request over the one shown; Ctrl+Down on the newest
// places the empty line and ends recall. Enter, Ctrl+J and, in emacs, Ctrl+O are discarded, the
// whole read as D-28 does, and `Press Ctrl+] to ask Ben` (with the configured shortcut) is
// shown below the line while the cursor is still at its end, or only the bell otherwise, as
// the row below may then be part of the line. In emacs mode Esc places the empty line, the line
// before recall began, and ends recall; in vi modes it is forwarded. Keys that only move the
// cursor keep recall; any other key ends it, keeping the text, and is forwarded. A prompt or a
// command start ends it too. Keys typed while a recall placement awaits bash are discarded
// with the bell. Recall writes nothing to AI History or to Bash's history.
//
// Cancelling is immediate and does not wait for the provider. The request's worker is asked
// to stop, which ends its network transfer soon after where it can, and is set aside; its
// reply, whenever it comes, is not for the pending request and is ignored, and the worker is
// joined then. So a new request can start at once, while a cancelled one is still ending.
//
// Review in the user's editor (S6e). In the Send step, Review runs the editor on a private copy of the
// context (`review_editor.hpp`) on the core thread, which waits for it: the keyboard reader is paused
// (`KeyboardGate`) so it cannot take the editor's keys, the terminal has the settings it had before Ben's
// raw mode, and the editor is the terminal's foreground group until it ends. Bash's output queues
// meanwhile. When it returns, what was saved is checked and prepared again (control characters removed,
// secrets replaced by markers, both counted and said), shown whole in the viewer, and the choice is back at
// Cancel. Keys read before the editor ran are dropped, so none chosen for the old screen can choose Send
// on the new one. Nothing is sent by editing, saving or closing the editor, and `send_offer` is still the
// only place that approves a context. Any failure leaves the text as it was.
//
// The core owns its worker threads and joins them when it is destroyed, after restoring the
// shell's screen: no thread outlives the core.
//
// A line request, a hold or a pending Escape never blocks the loop: the loop waits for events
// no longer than the earliest deadline, and checks the deadlines after every event, so
// continuous output cannot postpone a timeout.

#pragma once

#include "ben/ai.hpp"
#include "ben/fingerprint.hpp"
#include "ben/shell/chat_settings.hpp"
#include "ben/shell/run.hpp"
#include "event_queue.hpp"
#include "execution_capture.hpp"
#include "io_error.hpp"
#include "model_dialog.hpp"
#include "pty_writer.hpp"
#include "readline/activation.hpp"
#include "readline/filter.hpp"
#include "readline/line_access.hpp"
#include "readline/message.hpp"
#include "readline/prompt.hpp"
#include "request_line.hpp"
#include "review_editor.hpp"
#include "session_history.hpp"
#include "session_token.hpp"
#include "shelf.hpp"
#include "suggestions.hpp"
#include "terminal.hpp"
#include "toast.hpp"
#include "transcript.hpp"
#include "transcript_view.hpp"
#include "troubleshooting.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <mutex>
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

// Bytes typed by the user, unchanged. `epoch` is the keyboard gate's epoch when they were read; a
// core with a gate drops bytes read before the editor ran (see `KeyboardGate`).
struct Input
{
    std::string bytes;
    std::uint64_t epoch = 0;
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

// The user's terminal changed size.
struct Resized
{
};

// The classification of the AI shortcut's request `id`, from the core's ask worker (CLS-1).
struct Classified
{
    std::uint64_t id = 0;
    ai::ClassificationResult result;
};

// The provider's answer to the AI shortcut's request `id`, from the core's ask worker.
struct CommandReply
{
    std::uint64_t id = 0;
    ai::CommandReplyResult result;
};

// The provider's answer to the troubleshooting request `id`, from the core's ask worker.
struct Troubleshot
{
    std::uint64_t id = 0;
    ai::TroubleshootingReplyResult result;
};

// The models for the model dialog's listing `id`, from the core's listing thread.
struct ModelsListed
{
    std::uint64_t id = 0;
    std::expected<ModelOptions, std::string> result;
};

} // namespace event

using Event = std::variant<
    event::Input,
    event::Output,
    event::OutputClosed,
    event::Resized,
    event::Classified,
    event::CommandReply,
    event::Troubleshot,
    event::ModelsListed>;
using EventQueue = Queue<Event>;

// Lets the core take the keyboard away from the keyboard reader while an editor owns the
// terminal (S6e). The reader reads only while it is not paused, and does the whole read under the
// gate's lock, so once `pause` returns, no read is in progress and none will start before
// `resume`: the editor's keys can never be consumed by Ben. Bytes the reader read before the
// pause are already on their way to the core, and carry the old epoch; `resume` starts a new
// one, so the core can tell them from what is typed afterwards and drop them.
class KeyboardGate
{
public:
    // Core thread. Returns once the reader is out of the keyboard.
    void pause();
    // Core thread. The reader may read again; what it read before is stale.
    void resume();
    // The current epoch, which `event::Input` carries from the read.
    [[nodiscard]] std::uint64_t epoch() const
    {
        return epoch_.load();
    }

    // Reader thread: runs `read` with the epoch, under the gate, unless it is paused: then waits
    // for `resume` or for `stop`. Returns false when `stop` was raised.
    [[nodiscard]] bool read_unpaused(int stop, const std::function<void(std::uint64_t epoch)>& read);

private:
    std::mutex mutex_;
    std::condition_variable resumed_;
    bool paused_ = false;
    std::atomic<std::uint64_t> epoch_{0};
};

// Starts the thread that reads the keyboard `keyboard` and sends what it reads to `events`.
// It ends at the end of the input, when `events` is closed, or when `stop` (a
// `StopSignal`'s descriptor) is raised. With a `gate`, which must outlive the thread, it does not
// read while the gate is paused. Throws `std::system_error` if the thread cannot be started.
[[nodiscard]] std::jthread start_keyboard_reader(
    int keyboard,
    EventQueue& events,
    int stop,
    KeyboardGate* gate = nullptr);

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

// The command of a successful reply, where it passes `CommandLine`. Empty when it does not.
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

// How the placement of the last request's command ended.
using PlacementOutcome = std::variant<
    placement_outcome::Placed,
    placement_outcome::Refused,
    placement_outcome::NotConfirmed,
    placement_outcome::NotSent>;

// What answers the AI shortcut's requests: the provider, and the queue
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
    // A provider for a newly saved model, for the next requests; null when there is none.
    // The one it replaces must stay alive until the session ends.
    std::function<const ai::Provider*(const std::string& model)> use_model;
    EventQueue& events;
    // What the dialog's border and title are drawn with.
    Charset charset = Charset::Utf8;
};

// What Review in the user's editor needs (S6e). Borrowed parts must outlive the core.
struct ReviewEditorSetup
{
    // The editor command line, as `choose_editor` returns it.
    std::string command;
    // Whether the `review-editor` setting named it (`EditorChoice::configured`).
    bool configured = false;
    // The private session directory, where the editor's own directory is made.
    std::filesystem::path directory;
    // What the editor is given as its terminal.
    EditorTerminal terminal;
    // Taken away from the keyboard reader while the editor runs; null where nothing else reads.
    KeyboardGate* keyboard = nullptr;
    // True once the shell has gone, which ends the editor. May be empty.
    std::function<bool()> shell_gone;
};

// The core: owns everything written to bash and to the screen, the session token, the line
// requests, the prompt state and the worker threads.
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

    // Restores the shell's screen if the model dialog is still shown, then asks the workers
    // to stop and waits for them. Their replies are dropped: the queue must be closed by then,
    // or still have room.
    ~Core();

    // Lets the AI shortcut's requests be answered by `assistant`. Call before `run`.
    void set_assistant(Assistant assistant);

    // Which key is the AI shortcut (`ai-shortcut`). `kDefaultAiShortcut` unless set. Call
    // before `run`.
    void set_ai_shortcut(AiShortcut shortcut);

    // The most exchanges a troubleshooting conversation may hold (`conversation-limit`).
    void set_conversation_limit(std::size_t exchanges)
    {
        conversation_limit_ = exchanges;
    }

    // The troubleshooting session, for tests.
    [[nodiscard]] const TroubleshootingSession& troubleshooting() const
    {
        return troubleshooting_;
    }

    // The shelf's conversation as shown, for tests.
    [[nodiscard]] const Transcript& transcript() const
    {
        return transcript_;
    }

    // How fast a placed command appears (`command-insert-delay-ms`).
    void set_command_insert_delay(std::chrono::milliseconds per_character)
    {
        insert_delay_ = per_character;
    }

    // Replaces how the core reads the terminal's size, which is otherwise `terminal_size`, or
    // 24 rows of 80 columns when that fails. For tests. Call before `run`.
    void set_screen_size(std::function<WindowSize()> screen_size);

    // The characters the terminal can show, for the line beneath a command. `Charset::Utf8`
    // unless set. Call before `run`.
    void set_charset(Charset charset);

    // Lets Alt+M show and change the model. Without it, a confirmed Alt+M rings the bell.
    // Call before `run`.
    void set_model_session(ModelSession session);

    // Lets Review in the Send step open the user's editor (S6e). Without it, Review says so and
    // sends nothing. Call before `run`.
    void set_review_editor(ReviewEditorSetup setup);

    // The session's machine fingerprint, with the platform facts collected when the session
    // started. Without it, every fact is `unknown`. Its Bash version is replaced by the
    // first report from bash. Call before `run`.
    void set_machine_fingerprint(ai::MachineFingerprint fingerprint);

    // Records the AI shortcut's requests (AIH-1) and the session's executions (HIST-1) in
    // `history`. Without it, nothing is recorded. Call before `run`.
    void set_session_history(SessionHistory history);

    // How the core gives bash's terminal a new size, after `event::Resized` and as the AI shelf
    // takes and gives back rows. Call before `run`.
    void set_pty_resize(std::function<void(WindowSize)> resize_pty)
    {
        resize_pty_ = std::move(resize_pty);
    }

    // Turns on the AI shelf, where the terminal allows (SHF-14): the focus shortcut at the prompt moves the focus to
    // it, opening it. `conversation` is what it starts with, for tests. Call after `set_charset`, `set_screen_size` and
    // `set_pty_resize`, and before `run`.
    void enable_shelf(
        ShelfAppearance appearance = {},
        ShelfOptions options = {},
        Transcript conversation = Transcript{});

    // Whether the shelf is drawn, for tests.
    [[nodiscard]] bool shelf_drawn() const
    {
        return shelf_ && shelf_->drawn();
    }

    // The session's history, if it has one. The core is its only user: for tests, read it
    // only while `run` is not running.
    [[nodiscard]] SessionHistory* session_history()
    {
        return history_ ? &*history_ : nullptr;
    }

    // Asks bash for the current line. The reply, or the timeout, is handled by `run`. Not
    // used by the running application.
    [[nodiscard]] std::expected<void, readline::LineError> start_read(readline::Clock::duration timeout);

    // Handles events until bash's output ends or `events` is closed. Typed bytes go to bash or
    // to the model dialog, output is displayed as it arrives, or kept while the dialog is
    // shown, and each message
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

    // The classification of the last request that was classified, for tests.
    [[nodiscard]] std::optional<ai::RequestKind> classification() const
    {
        return classification_;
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

    // Whether recall mode is on: a recalled request is on the line, placed by bash, and only
    // keys that move the cursor have been typed since.
    [[nodiscard]] bool recalling() const
    {
        return recall_ && recall_->active;
    }

    // How the last placement ended, if one has.
    [[nodiscard]] const std::optional<PlacementOutcome>& placement_outcome() const
    {
        return placement_outcome_;
    }

    // Whether a placed command is still being typed out on the screen.
    [[nodiscard]] bool typing() const
    {
        return typing_.active();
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
    // Sends typed bytes to the model dialog while it is shown, and otherwise through `Handoff`.
    [[nodiscard]] std::expected<void, IoError> handle_input(std::string_view bytes);
    // Forwards typed bytes to bash, except those `Handoff` holds.
    [[nodiscard]] std::expected<void, IoError> shell_input(std::string_view bytes);
    // Ends a hold: starts the request or opens the dialog, or rings the bell for discarded
    // bytes.
    [[nodiscard]] std::expected<void, IoError> resolve(readline::Resolution resolution);
    // Checks the line bash confirmed for the AI shortcut and, if it may be sent, starts its
    // classification on the ask worker (CLS-1). Otherwise rings the bell.
    // `from_shelf`: the shortcut was pressed while the shelf had the keyboard.
    [[nodiscard]] std::expected<void, IoError> start_ask(const std::string& line, bool from_shelf);
    // Records the pending request's classification and starts its answer; on a failure,
    // removes the thinking line, rings the bell and shows why, with the line unchanged
    // (CLS-5). A classification for a cancelled request only ends its worker.
    [[nodiscard]] std::expected<void, IoError> handle_classified(event::Classified classified);
    // Starts command generation for the pending request on the ask worker.
    [[nodiscard]] std::expected<void, IoError> start_answer();
    // Sends the pending request as a troubleshooting request and shows it in the shelf, or says
    // why it cannot and leaves the line (D-63, TRB-19, TRB-26). `context`: what the user approved with
    // Send, which only `send_offer` supplies. `history_note`: what to say under the reply about
    // the session history, empty where the request did not ask for it.
    [[nodiscard]] std::expected<void, IoError> start_troubleshooting(
        std::optional<ai::AuthorizedContext> context = std::nullopt,
        std::string history_note = {});
    // Refuses the pending request: nothing more is sent, the line stays as typed, and `message` is shown.
    [[nodiscard]] std::expected<void, IoError> refuse_ask(std::string message);
    // The step after the classifier asked for session history, and any Continue or Start new choice
    // (S6d, D-75): prepares the context and offers it. With none to offer, the request goes on without
    // it, and says so. `start_new` is carried out only when the request is sent.
    [[nodiscard]] std::expected<void, IoError> offer_context(bool start_new);
    // A key read while the Send step is shown, and what it confirms or cancels.
    [[nodiscard]] std::expected<void, IoError> offer_input(std::string_view bytes);
    [[nodiscard]] std::expected<void, IoError> confirm_offer();
    // Review (S6e): the context in the user's editor, then back to the choice at Cancel with what was
    // saved, prepared again and shown whole. Sends nothing; a failure leaves the text as it was.
    [[nodiscard]] std::expected<void, IoError> review_in_editor();
    // Moves the viewer to the first row of the context to send.
    void scroll_to_context_start();
    // Shows `text`, prepared from the editor's file, as the context to send, and returns to Cancel.
    [[nodiscard]] std::expected<void, IoError> show_edited_context(EditedText edited);
    // Sends the request with exactly the context that was shown: the only place that approves one.
    [[nodiscard]] std::expected<void, IoError> send_offer();
    [[nodiscard]] std::expected<void, IoError> cancel_offer();
    // The viewer returns to Bash while the Send step is shown: the choice is back at Cancel.
    [[nodiscard]] std::expected<void, IoError> close_viewer_of_offer();
    // Returns the keyboard to Bash and the shelf to how it was before the Send step.
    [[nodiscard]] std::expected<void, IoError> close_viewer_after_offer(bool opened_shelf);
    // Shows the reply in the shelf and, where it can be seen, clears the request from the line
    // (TRB-25); a failure leaves the conversation and the line (TRB-24). A reply for a
    // cancelled request only ends its worker: it changes nothing else.
    [[nodiscard]] std::expected<void, IoError> handle_troubleshooting_reply(event::Troubleshot reply);
    // Shows `message` below the prompt without the bell.
    [[nodiscard]] std::expected<void, IoError> show_note(std::string_view message);
    // Places the empty line over the answered request, only while it is unchanged.
    // Ends the conversation locally, as the user chose to start a new one (TRB-18, D-71).
    [[nodiscard]] std::expected<void, IoError> end_conversation();
    // The line below the prompt: `Thinking...`, or the conversation choice while it is shown.
    [[nodiscard]] std::string draw_thinking(WindowSize size);
    // A key read while the conversation choice is shown, and what it confirms or cancels
    // (TRB-27).
    [[nodiscard]] std::expected<void, IoError> choice_input(std::string_view bytes);
    [[nodiscard]] std::expected<void, IoError> confirm_choice();
    [[nodiscard]] std::expected<void, IoError> cancel_choice();
    [[nodiscard]] std::expected<void, IoError> clear_request_line();
    // Why the shelf cannot be drawn and used now, or nothing where it can.
    [[nodiscard]] std::optional<ShelfRefusal> shelf_unavailable() const;
    // Scrolls a view that follows the newest messages to the start of the last reply, once the
    // shelf can be laid out: at once, or when it is next opened (SHF-8).
    void show_new_reply();
    // Cancels the pending AI shortcut request at once: asks its worker to stop, sets it aside,
    // and removes the thinking line. Keys reach bash again.
    [[nodiscard]] std::expected<void, IoError> cancel_ask();
    // Keeps the outcome of the pending request and places its first placeable command;
    // otherwise removes the thinking line, rings the bell and shows why. A reply for a
    // cancelled request only ends its worker.
    [[nodiscard]] std::expected<void, IoError> handle_command_reply(event::CommandReply reply);
    // Sends the conditional placement of `suggestion` over `expected`, the line asked about or
    // the selected suggestion. Bash's redraw of the line is typed out if `type_out`. If it
    // cannot be sent, removes the thinking line, rings the bell and shows why.
    [[nodiscard]] std::expected<void, IoError> place(
        const Suggestion& suggestion,
        const std::string& expected,
        bool type_out);
    // Starts recall over the empty line with the newest request, or says there is none (AIH-5).
    [[nodiscard]] std::expected<void, IoError> start_recall();
    // Places the older or newer request over the one shown, or the empty line past the newest
    // (AIH-6).
    [[nodiscard]] std::expected<void, IoError> browse_recall(CycleDirection direction);
    // Sends the conditional placement of recalled request `target`, or of the empty line, over
    // `expected`. If it cannot be sent, ends recall, rings the bell and shows why.
    [[nodiscard]] std::expected<void, IoError> place_recalled(
        std::optional<std::size_t> target,
        std::string_view expected);
    // Ends the pending recall placement with bash's reply.
    [[nodiscard]] std::expected<void, IoError> handle_recall_placement(
        const readline::PlacementMessage& reply,
        std::optional<std::size_t> target);
    // Draws the suggestion indicator when it is wanted and not drawn, or at a new width, and
    // removes it when it is drawn and no longer wanted.
    [[nodiscard]] std::expected<void, IoError> update_indicator();
    // Ends the pending placement with bash's reply.
    [[nodiscard]] std::expected<void, IoError> handle_placement(const readline::PlacementMessage& reply);
    // Ends the pending placement that bash did not confirm in time.
    [[nodiscard]] std::expected<void, IoError> placement_timed_out();
    // Rings the bell and shows `message` below the prompt, as a status that bash's output at
    // the prompt moves below the line again until a key is typed or it fades.
    [[nodiscard]] std::expected<void, IoError> show_status(std::string_view message, std::size_t max_lines = 1);
    // Whether `bytes` hold the AI shortcut, whole.
    [[nodiscard]] bool has_ai_shortcut(std::string_view bytes) const;
    // Whether keys are discarded: a request, a placement, or the toggle Esc asked for is pending.
    [[nodiscard]] bool waiting() const
    {
        return pending_ask_ || placing_ || escape_toggle_until_.has_value();
    }
    // The editing mode bash reported with the last placement; emacs, whose Ctrl+O runs the
    // line, before any.
    [[nodiscard]] readline::EditingMode editing_mode() const
    {
        if (suggestions_)
        {
            return suggestions_->mode;
        }
        return recall_ ? recall_->mode : readline::EditingMode::Emacs;
    }
    // Whether the shelf's keys work: also while a request is being answered, but not while bash
    // places a command.
    [[nodiscard]] bool shelf_takes_keys() const
    {
        return shelf_ && !placing_ && !escape_toggle_until_;
    }
    // Whether the thinking line is wanted: a request or its first placement is pending, not a
    // recall.
    [[nodiscard]] bool thinking() const
    {
        return pending_ask_ || (placing_ && !recalling_ && !clearing_);
    }
    // The terminal's size, as `set_screen_size` decides.
    [[nodiscard]] WindowSize screen_size() const;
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
    // Bash prints `exit` itself, on a line of its own, when an interactive shell ends: after the line the user
    // typed, or after Ctrl+D. Ben says it is exiting, so that line is not shown. It cannot be known to be that
    // line until the shell ends, so `hold_exit_line` keeps back a trailing `exit` line (returning the rest of
    // `output` to display now) for a moment; `release_exit_line` shows it when anything else happens first, as
    // it is then output of the user's own, and `drop_exit_line` forgets it when the shell ends next. The
    // capture has the bytes as bash wrote them whatever is shown.
    [[nodiscard]] std::string_view hold_exit_line(std::string_view output);
    [[nodiscard]] std::expected<void, IoError> release_exit_line();
    void drop_exit_line();
    // Remembers what was displayed: its last byte and its last few.
    void note_displayed(std::string_view output);
    // Writes all of `bytes` to the screen.
    [[nodiscard]] std::expected<void, IoError> write_screen(std::string_view bytes) const;
    // Authenticates a payload once, then updates the prompt state, gives it to `Handoff`,
    // takes the Bash version from it, or offers it to the pending line request. A payload
    // without the token is discarded and changes nothing.
    [[nodiscard]] std::expected<void, IoError> handle_payload(const std::string& payload);
    // Writes bash's output, already filtered, with Ben's own lines around it.
    [[nodiscard]] std::expected<void, IoError> present(std::string_view output);
    // What the shelf needs to know of the session.
    [[nodiscard]] ShelfContext shelf_context() const;
    // Does what the shelf decided, in the order `ShelfStep` gives.
    [[nodiscard]] std::expected<void, IoError> apply(ShelfStep step);
    // The rows of the transcript as the shelf draws them, and how many the view has. Nothing
    // while the shelf is not to be shown.
    struct ShelfView
    {
        std::vector<TranscriptRow> rows;
        std::size_t height = 0;
    };
    [[nodiscard]] std::optional<ShelfView> shelf_view() const;
    // What the shelf's header says the keys do now, or why nothing was placed.
    [[nodiscard]] std::string shelf_hint() const;
    // The first of those in a shorter form for a narrow terminal, or nothing where the header shows a notice.
    [[nodiscard]] std::string shelf_hint_short() const;
    // Moves the focus to the shelf, opening it if it is closed, at bash's prompt.
    [[nodiscard]] std::expected<void, IoError> focus_shelf();
    // Gives bash the focus back, and draws the shelf so.
    [[nodiscard]] std::expected<void, IoError> focus_bash();
    // Acts on keys typed while the shelf has focus. None reaches bash.
    [[nodiscard]] std::expected<void, IoError> shelf_key_input(std::string_view bytes);
    [[nodiscard]] std::expected<void, IoError> shelf_key(ShelfKey key);
    // The shelf's key decoder, for the focus key, the dismiss key and the AI shortcut.
    void make_shelf_keys();
    // The AI shortcut with the shelf focused: focus back to bash, then the shortcut as typed
    // there (SHF-5).
    [[nodiscard]] std::expected<void, IoError> ask_from_shelf();
    // Takes the focus back from a shelf that is no longer shown, or a prompt that is gone.
    [[nodiscard]] std::expected<void, IoError> check_shelf_focus();
    // Takes the keys read: the shelf's cursor reply and the focus key are Ben's, the rest go on.
    [[nodiscard]] std::expected<void, IoError> shelf_input(std::string keys);
    std::function<void(WindowSize)> resize_pty_;
    // The shelf's conversation and where its view is.
    Transcript transcript_;
    TranscriptScroll transcript_scroll_;
    ShelfAppearance shelf_appearance_;
    std::optional<Shelf> shelf_;
    // Bash has bound the focus key, so Ben may take it.
    bool focus_available_ = false;
    ShelfOptions shelf_options_;
    // Reads the keys while the shelf has focus, which `shelf_appearance_.focus` says.
    std::optional<ShelfKeyDecoder> shelf_keys_;
    // What the header says instead of the keys, until the next key in the shelf or change of focus.
    std::string shelf_notice_;
    std::chrono::milliseconds insert_delay_ = kDefaultCommandInsertDelay;
    // The terminal's size when the typing effect started: a new size ends it.
    WindowSize typing_size_;
    // Gives the execution capture bash's output between two messages.
    void capture_output(std::string_view output);
    // Records an execution the capture closed, if any.
    void record_execution(const std::optional<FinishedExecution>& execution);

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
    // The activation keys: whether input is held for bash's confirmation, and what happens to
    // it.
    readline::Handoff handoff_;
    // Answers the AI shortcut's requests. Without it, a request gets no reply.
    std::optional<Assistant> assistant_;
    // The session's AI History, and the pending request's id in it (AIH-1).
    std::optional<SessionHistory> history_;
    std::optional<std::int64_t> pending_message_;
    // Follows bash's reports and output, and decides which executions Execution History
    // records (D-48). Only with a history.
    std::optional<ExecutionCapture> capture_;
    // The last classification received, for tests.
    std::optional<ai::RequestKind> classification_;
    // Records how the pending request ended, once.
    void record_request_end(const RequestEnd& end);
    // The model dialog's settings and what it may change, and the dialog while it is shown.
    std::optional<ModelSession> model_session_;
    std::optional<ReviewEditorSetup> review_editor_;
    std::optional<ModelDialog> model_dialog_;
    // The terminal's size when the dialog was last drawn. It is drawn again when that changes.
    WindowSize model_dialog_size_;
    // Whether bash's cursor was at the end of the command line when the dialog opened. The
    // line cannot change while the dialog is open.
    bool model_dialog_at_line_end_ = false;
    // The toast below the prompt, while it is shown.
    Toast toast_;
    // `Thinking, please wait...` below the prompt, while an AI shortcut request is pending.
    LineBelow thinking_;
    // The listing the dialog waits for, and the number of the last one started.
    std::optional<std::uint64_t> pending_listing_;
    std::uint64_t last_listing_ = 0;
    // Bash's output while the model dialog is shown, displayed when it closes.
    std::string output_while_dialog_;
    // The last byte of bash's output displayed, to tell whether the cursor is at the start
    // of a line.
    std::optional<char> last_displayed_;
    // The last few bytes of it, to tell where a line that bash is about to write would start.
    std::string displayed_tail_;
    // Bash's own `exit` line, held back for a moment (`hold_exit_line`) and until when.
    std::string held_exit_;
    std::optional<readline::Clock::time_point> held_exit_until_;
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
    // The command of the last request, from its reply until a new request, a prompt or a
    // command start, or a placement bash did not make or did not confirm (SUG-2, SUG-5, SUG-6).
    struct SuggestionState
    {
        Suggestion suggestion;
        // Suggestion mode: the command is on the line, placed or toggled back by bash, and only
        // keys that move the cursor have been typed since. Only then is the line beneath shown.
        bool active = false;
        // The cursor is still at the end of the line, where bash left it: no key has been
        // forwarded since. Only then is the row below free for the indicator.
        bool cursor_at_end = false;
        // The editing mode bash reported with the last placement.
        readline::EditingMode mode = readline::EditingMode::Emacs;
        // A troubleshooting command: the line beneath points to its explanation (SUG-17), and a
        // correction after it is a follow-up, not a refinement (TRB-23).
        bool explained = false;
    };
    std::optional<SuggestionState> suggestions_;
    // The command Ben placed on this prompt's line, with what led to it: the record that makes
    // that command, with a correction after it, a refinement (SUG-13). Set only when bash
    // acknowledges a placement, so the text of a line alone never creates it. Cleared by a new
    // prompt or command, another request, recall, a command placed from the shelf, an
    // unconfirmed placement, and a key that leaves the line (`leaves_the_line`).
    struct OwnedCommand
    {
        // The request as first typed.
        std::string request;
        // The corrections applied since, oldest first, at most `ai::kMaxEarlierCorrections`.
        std::vector<std::string> corrections{};
        std::string command{};
    };
    std::optional<OwnedCommand> owned_;
    // What `owned_` becomes once bash places the reply of the pending request.
    std::optional<OwnedCommand> asked_;
    // The pending request, where it is a refinement.
    std::optional<ai::RefinementRequest> refinement_;
    // The troubleshooting conversation (TRB-20), and the most exchanges it may hold (TRB-19).
    TroubleshootingSession troubleshooting_;
    std::size_t conversation_limit_ = kDefaultConversationLimit;
    // The pending troubleshooting request, as the shelf shows it.
    struct PendingTroubleshooting
    {
        std::uint64_t exchange = 0;
        // Ben's own words to show under the reply.
        std::vector<std::string> notes{};
        // The request carries the context the user sent (S7-3): a flag only, never the context.
        bool used_context = false;
    };
    std::optional<PendingTroubleshooting> troubleshoot_;
    // The pending request is still being classified.
    bool classifying_ = false;
    // Shown while a troubleshooting request waits for the user to continue the conversation or
    // start a new one. The request stays pending, and nothing has been sent (TRB-27).
    std::optional<ConversationChoice> choice_;
    // The Send step (S6d, D-75): the prepared context, held exactly as shown in the viewer and
    // sent only if the user confirms Send. The request stays pending, nothing has been sent, and
    // no key reaches bash. Never stored in the transcript, logged or changed.
    struct ContextOffer
    {
        ContextChoice choice{};
        // A new conversation was chosen: the old one ends when the request is sent, not before.
        bool start_new = false;
        // The viewer was closed when the step began, and is closed again if it is cancelled.
        bool opened_shelf = false;
        std::size_t executions = 0;
        std::string text{};
        // The user saved changes in the editor: `text` is what was prepared from the saved file, and
        // the counts say what that did. `executions` no longer describes it.
        bool edited = false;
        std::size_t redactions = 0;
        std::size_t removed_characters = 0;
        // Shown in the choice line in place of the counts until the next key: why Review changed nothing.
        std::string notice{};
    };
    std::optional<ContextOffer> offer_;
    // A reply not yet brought into view.
    std::optional<std::uint64_t> unseen_reply_;
    // To show once the shelf has left the screen.
    std::optional<std::string> note_when_closed_;
    // The step Ben placed from the shelf, while the line may still be taken for it: a
    // correction after it is a follow-up (TRB-23). Lost as `owned_` is.
    std::optional<std::string> step_;
    // The shortcut being confirmed by bash was pressed in the shelf.
    bool shortcut_from_shelf_ = false;
    // The pending placement clears an answered request (TRB-25).
    bool clearing_ = false;
    // Recall (AIH-5 to AIH-12): the requests to browse, from its start until it ends.
    struct RecallState
    {
        // The session's distinct requests that pass `CommandLine`, newest first (AIH-7).
        std::vector<CommandLine> requests;
        // The one on the line.
        std::size_t shown = 0;
        // Recall mode: the shown request is on the line, placed by bash, and only keys that
        // move the cursor have been typed since. Only then do Ben's recall keys act.
        bool active = false;
        // No key has been forwarded since bash left the cursor at the end of the line, so the
        // row below is free for the reminder.
        bool cursor_at_end = false;
        // The editing mode bash reported with the last placement.
        readline::EditingMode mode = readline::EditingMode::Emacs;
    };
    std::optional<RecallState> recall_;
    // A recall placement awaiting bash's reply, and what it places: a request, or the empty
    // line when `target` is empty.
    struct RecallPlacement
    {
        std::optional<std::size_t> target;
    };
    std::optional<RecallPlacement> recalling_;
    // Esc in emacs sent the ask sequence for bash's toggle: until bash says `toggled` or
    // `declined`, a prompt or a command start, or this deadline, keys are discarded (D-28).
    std::optional<readline::Clock::time_point> escape_toggle_until_;
    // The line beneath the placed command (`indicator_text`), in suggestion mode.
    LineBelow indicator_;
    Charset charset_ = Charset::Utf8;
    // The command whose redraw by readline is to be typed out, from its placement until the
    // redraw, a key, a refusal, or `until`.
    struct AwaitedRedraw
    {
        std::string command;
        readline::Clock::time_point until;
    };
    std::optional<AwaitedRedraw> awaited_redraw_;
    // The redraw being typed out.
    TypingEffect typing_;
    // The status shown below the prompt, and whether bash's output still moves it below the
    // line: until a key is typed or it fades.
    std::string status_;
    // How many rows it may take.
    std::size_t status_lines_ = 1;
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
    // Reads the models for the dialog. A new listing replaces it only after asking the old
    // one to stop; destroying the core asks it to stop and joins it, before `model_session_`
    // goes.
    std::jthread lister_;
};

} // namespace ben::shell
