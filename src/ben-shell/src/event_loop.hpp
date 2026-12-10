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
// The core also owns the session token, `LineAccess` and the prompt state. It authenticates
// each of Ben's messages once, then gives a prompt message to the prompt state and anything
// else to `LineAccess`. Typed bytes go to bash unchanged; the core only follows bracketed
// pastes in them.
//
// A line request never blocks the loop: while it is pending, the loop waits for events no
// longer than the request's deadline, and checks the deadline after every event, so
// continuous output cannot postpone a timeout.

#pragma once

#include "event_queue.hpp"
#include "io_error.hpp"
#include "pty_writer.hpp"
#include "readline/filter.hpp"
#include "readline/line_access.hpp"
#include "readline/message.hpp"
#include "readline/prompt.hpp"
#include "session_token.hpp"

#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <thread>
#include <variant>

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

} // namespace event

using Event = std::variant<event::Input, event::Output, event::OutputClosed>;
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

// The core: owns everything written to bash and to the screen, the session token, the line
// requests and the prompt state.
class Core
{
public:
    // `screen` is the descriptor the user sees, normally standard output; it must outlive
    // the core.
    Core(PtyWriter pty, int screen, SessionToken token, readline::LineAccess line_access);

    // Asks bash for the current line. The reply, or the timeout, is handled by `run`. Not
    // used by the running application until the Chat Component needs it.
    [[nodiscard]] std::expected<void, readline::LineError> start_read(readline::Clock::duration timeout);

    // Handles events until bash's output ends or `events` is closed. Typed bytes go to bash
    // unchanged, output is displayed as it arrives, and each message payload is handled.
    // Fails only if the screen cannot be written.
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

private:
    // Forwards typed bytes to bash, following bracketed pastes.
    void handle_input(const std::string& bytes);
    // Displays bash's output on the screen.
    [[nodiscard]] std::expected<void, IoError> display(const std::string& output);
    // Authenticates a payload once, then updates the prompt state or offers it to the
    // pending line request. A payload without the token is discarded and changes nothing.
    void handle_payload(const std::string& payload);

    PtyWriter pty_;
    int screen_;
    // The secret shared with this session's bash. Lent to `LineAccess` for each request.
    SessionToken token_;
    readline::LineAccess line_access_;
    readline::PromptState prompt_state_ = readline::PromptState::Unknown;
    // Whether the user's input is inside a bracketed paste.
    readline::PasteTracker paste_;
    // The last byte of bash's output displayed, to tell whether the cursor is at the start
    // of a line.
    std::optional<char> last_displayed_;
    std::optional<LineOutcome> outcome_;
};

} // namespace ben::shell
