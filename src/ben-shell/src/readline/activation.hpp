// The activation keys and their handoff from bash to Ben (ARCHITECTURE.md, "Model dialog"
// and "Inline assistance"). Alt+M (`ESC m`) opens the model dialog, and is bound unless the
// user has their own binding. The AI shortcut sends the line as a request for a command.
//
// The AI shortcut, one of `kAiShortcuts` (Ctrl+] by default), whole in one read, never
// reaches bash (D-37, D-42). Ben recognizes it itself, at the prompt, outside a paste, once
// bash has reported its ask binding installed, and forwards `kAskSequence` in its place,
// which bash binds to its ask handler. After Ben forwards Enter (`CR` or `LF`) outside a
// paste, it recognizes no AI shortcut until bash's next prompt: a command that starts in the
// same read must receive the key unchanged, not Ben's sequence. The ask handler's
// confirmation carries the line, which Ben then checks and sends; the line is never changed.
// When the line is exactly the question or the suggestion the shortcut last left there, the
// handler swaps them itself and says `toggled` instead (SUG-10, D-43): the input held after
// the key is then given back, to be handled as if it had just been typed.
//
// Readline recognizes the key itself, only when it reads it at the prompt, and tells Ben
// with `activate;id=n`. Bash keeps reading input as soon as its handler returns, so Ben
// must make sure no key typed after the activation key can reach bash once it might belong
// to the dialog:
// 1. Ben forwards input up to and including the key, and holds everything after it.
// 2. On `activate`, Ben answers `focus n` through the command pipe.
// 3. Bash answers `focused;id=n` only if nothing is queued behind the key.
//
// Ben starts a hold for Alt+M only when `ESC` and `m` arrive in the same read, as a terminal
// sends the chord. Typed one after the other, they arrive in two reads, and readline in vi
// mode may then take them as Esc and `m` rather than as the key, so bash would never
// confirm, and the input held after them would be lost.
//
// The held bytes go to the model dialog only on a timely `focused` with the matching number. On anything
// else (a decline, a timeout, too much input, a confirmation that does not match, or a
// command that starts before any activation) they are discarded. Held bytes are never
// forwarded to bash.
//
// `Handoff` makes these decisions and does no I/O: the core forwards, writes the answers
// and opens the dialog.

#pragma once

#include "ben/shell/chat_settings.hpp"
#include "readline/prompt.hpp"
#include "session_token.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace ben::shell::readline
{

// The clock of every deadline in the core: holds here, line requests in `LineAccess`.
using Clock = std::chrono::steady_clock;

// Alt+M, which opens the model dialog: `ESC` then this byte, in one read.
inline constexpr char kModelKey = 'm';

// The private key sequence Ben forwards in place of the AI shortcut: `\C-x\C-f`, bound to
// bash's ask handler. Never typed by the user as such: Ben sends it only for the shortcut.
inline constexpr std::string_view kAskSequence = "\x18\x06";

// What a confirmed hold opens.
enum class Target
{
    ModelDialog,
    // A command-generation request for the line bash reports.
    Ask,
};

// The most input Ben holds while it waits for bash. More is discarded.
inline constexpr std::size_t kMaxHeldBytes = 4096;

// How long Ben holds input for bash's `activate`.
inline constexpr std::chrono::milliseconds kActivationTimeout{1000};

// How long Ben waits for `focused` after answering `focus`. Longer than bash waits for the
// answer (0.5 seconds), so bash's own decline normally arrives first.
inline constexpr std::chrono::milliseconds kConfirmationTimeout{1000};

// What the AI shortcut's toggle left on the line (SUG-10).
enum class Shown
{
    // The question the first suggestion replaced.
    Question,
    // The suggestion placed last.
    Command,
};

// The messages from the integration script about the activation key.
namespace activation_message
{

// Alt+M is bound: bash will report it. Sent once, at startup.
struct ModelAvailable
{
    bool operator==(const ModelAvailable&) const = default;
};

// The ask handler is bound to `kAskSequence` and the configured AI shortcut: bash will
// report it. Sent once, at startup, and only if no binding of the user's was in the way.
struct AskAvailable
{
    bool operator==(const AskAvailable&) const = default;
};

// The user's Bash configuration binds the AI shortcut, or Ben's private sequence, so bash
// installed nothing for it. Sent once, at startup.
struct AskConflict
{
    bool operator==(const AskConflict&) const = default;
};

// Readline read the key at the prompt.
struct Activate
{
    std::uint32_t id = 0;
    bool operator==(const Activate&) const = default;
};

// No input was queued behind the key when Ben's `focus` arrived.
struct Focused
{
    std::uint32_t id = 0;
    // The cursor was at the end of the command line, so nothing of it is below the cursor.
    bool at_line_end = false;
    // From the ask handler only: the line, as bash holds it, not checked in any way, and the
    // cursor's byte offset in it before the handler moved the cursor to the end.
    std::optional<std::string> line = std::nullopt;
    std::size_t point = 0;
    bool operator==(const Focused&) const = default;
};

// The ask handler swapped the question and its suggestion on the line itself, without a
// request (SUG-10), and left `shown` there, with the cursor at the end.
struct Toggled
{
    std::uint32_t id = 0;
    Shown shown = Shown::Question;
    bool operator==(const Toggled&) const = default;
};

// Ben declined, input was queued, or no answer came in time.
struct Declined
{
    std::uint32_t id = 0;
    bool operator==(const Declined&) const = default;
};

} // namespace activation_message

using ActivationMessage = std::variant<
    activation_message::ModelAvailable,
    activation_message::AskAvailable,
    activation_message::AskConflict,
    activation_message::Activate,
    activation_message::Focused,
    activation_message::Toggled,
    activation_message::Declined>;

// The fields that follow the token, if they are an activation message in its exact form:
// `model-activation-available`, `ask-available`, `ask-conflict`, or
// `activate`, `focused`, `toggled` or `declined` with `;id=` and a decimal number. `focused` may end
// with `;at-end`, or with `;line=<hex>;point=<n>` from the ask handler, where the hex is
// encoded as in a line message and `point` is a decimal number no larger than the line.
// `toggled` ends with `;shown=question` or `;shown=command`.
[[nodiscard]] std::optional<ActivationMessage> parse_activation_message(const AuthenticatedPayload& payload);

// Ben's answer to an activation, written to the command pipe after the token.
struct Answer
{
    enum class Kind
    {
        Focus,
        // As `Focus`, for the AI shortcut's request when the shelf shows it: bash leaves the
        // cursor where it is.
        Shelf,
        Decline,
    };

    Kind kind = Kind::Decline;
    std::uint32_t id = 0;

    // The command, without the token: `focus <id>`, `shelf <id>` or `decline <id>`.
    [[nodiscard]] std::string command() const;

    bool operator==(const Answer&) const = default;
};

// Why held bytes were dropped.
enum class DiscardReason
{
    // Bash sent `declined`.
    Declined,
    // No `activate`, or no `focused`, in time.
    TimedOut,
    // A command started before any activation: the key went past the prompt.
    CommandStarted,
    // More than `kMaxHeldBytes` were typed.
    Overflow,
    // A confirmation or activation that does not match the one answered.
    Ambiguous,
    // The core could not write the answer.
    AnswerNotSent,
};

// How a hold ended.
namespace resolution
{

// Bash confirmed in time: `target` opens, and the held bytes belong to it, in the order
// they were typed.
struct Granted
{
    Target target = Target::ModelDialog;
    std::string held;
    // Bash's cursor was at the end of the command line.
    bool at_line_end = false;
    // For `Target::Ask` only, and always then: the line bash reported, unchecked.
    std::optional<std::string> line = std::nullopt;
    bool operator==(const Granted&) const = default;
};

// The held bytes were dropped.
struct Discarded
{
    DiscardReason reason = DiscardReason::Declined;
    bool operator==(const Discarded&) const = default;
};

// The AI shortcut toggled the line in bash, which asked nothing of Ben. The bytes held after
// the key were typed after the toggle: the core handles them now, in order, with the paste
// state as it was when the hold began, as if they had just been typed. `shown` is the line
// bash left: over a restored command, the core drops Enter from the held keys (D-28).
struct Toggled
{
    std::string held;
    PasteTracker paste;
    Shown shown = Shown::Question;
    bool operator==(const Toggled&) const = default;
};

} // namespace resolution

using Resolution = std::variant<resolution::Granted, resolution::Discarded, resolution::Toggled>;

// What the core does with a chunk of input.
struct InputDecision
{
    // The bytes to send to bash.
    std::string forward;
    std::optional<Resolution> resolution;
};

// What the core does after an activation message.
struct MessageDecision
{
    // To be written to the command pipe.
    std::optional<Answer> answer;
    std::optional<Resolution> resolution;
};

// The activation key's handoff: whether input is held, and what happens to it. Copying is
// not needed and not allowed: a copy would hold the same input twice.
class Handoff
{
public:
    Handoff() = default;
    Handoff(const Handoff&) = delete;
    Handoff& operator=(const Handoff&) = delete;
    Handoff(Handoff&&) = default;
    Handoff& operator=(Handoff&&) = default;
    ~Handoff() = default;

    // Decides what happens to `bytes`, the next input the user typed, in one read. `paste`
    // follows the input, held or not. A hold starts at an activation key that is outside a
    // paste, while bash is `at_prompt` and has bound the key: `ESC m` within `bytes`, or the
    // AI shortcut, whole within `bytes`, which is forwarded as `kAskSequence`.
    [[nodiscard]] InputDecision input(
        std::string_view bytes,
        PasteTracker& paste,
        bool at_prompt,
        Clock::time_point now);

    // Decides what happens after an authenticated activation message.
    [[nodiscard]] MessageDecision message(const ActivationMessage& message, Clock::time_point now);

    // Which key is the AI shortcut. `kDefaultAiShortcut` unless set.
    void set_ai_shortcut(AiShortcut shortcut)
    {
        ai_shortcut_ = shortcut;
    }

    [[nodiscard]] AiShortcut ai_shortcut() const
    {
        return ai_shortcut_;
    }

    // Enter was forwarded and bash has not shown its prompt since, so keys may be meant for
    // the command that is starting.
    // Whether the AI shortcut, typed at bash's prompt now and outside a paste, would be taken
    // by Ben rather than forwarded.
    [[nodiscard]] bool takes_ai_shortcut() const
    {
        return ask_available_ && !after_enter_ && std::holds_alternative<Idle>(state_);
    }

    [[nodiscard]] bool after_enter() const
    {
        return after_enter_;
    }

    // Bash showed its prompt (its `prompt` message): the AI shortcut is recognized again
    // after Enter.
    void prompt_shown()
    {
        after_enter_ = false;
    }

    // Bash accepted a command line (its `start` message). A hold that had no activation yet
    // ends: the key went past the prompt, to a program or into the queue for the next one.
    [[nodiscard]] std::optional<Resolution> command_started();

    // The core could not write the answer to the pipe.
    [[nodiscard]] std::optional<Resolution> answer_not_sent();

    // Ends a hold whose deadline has passed, and stops discarding after an overflow.
    [[nodiscard]] std::optional<Resolution> check_timeout(Clock::time_point now);

    // When `check_timeout` next has something to do.
    [[nodiscard]] std::optional<Clock::time_point> deadline() const;
    // Whether input is held for the AI shortcut.
    [[nodiscard]] bool holding_for_ask() const;

private:
    // Input passes through.
    struct Idle
    {
    };
    // Input after the key is held, waiting for bash.
    struct Holding
    {
        std::string held;
        Clock::time_point deadline;
        Target target = Target::ModelDialog;
        // The activation Ben answered `focus` to, if any.
        std::optional<std::uint32_t> answered;
        // The paste state just after the key, for held bytes given back by a toggle.
        PasteTracker paste;
    };
    // The held bytes overflowed and were discarded. Input is dropped until the hold would
    // have ended, so the rest of a long paste cannot reach bash either.
    struct Discarding
    {
        Clock::time_point until;
    };

    // Drops the held bytes. They are never returned, so they cannot be forwarded.
    Resolution discard(DiscardReason reason);

    // Whether bash bound each key. Until it says so, the key passes through.
    bool model_available_ = false;
    bool ask_available_ = false;
    AiShortcut ai_shortcut_ = kDefaultAiShortcut;
    // Enter was forwarded outside a paste, and bash has not shown its prompt since.
    bool after_enter_ = false;
    std::variant<Idle, Holding, Discarding> state_;
};

} // namespace ben::shell::readline
