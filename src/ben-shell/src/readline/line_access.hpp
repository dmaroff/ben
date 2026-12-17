// Reads and replaces bash's command line through the key bindings in
// `shell/readline-integration.bash`. Owned by the core loop (`core.hpp`). Private to
// ben-shell.
//
// To read or replace the line, Ben first writes a command to the command pipe, then presses
// the key. Each command carries a request number, and bash puts that number in its reply,
// so a reply to an earlier request is recognised and discarded.
//
// Commands and replies both carry the session token. Bash ignores commands without it. The
// core owns the token: it lends it to each request it starts, and authenticates every
// payload once before offering it here, so output that imitates a reply never reaches
// `handle_reply` and changes nothing, not even which request is awaited.
//
// Nothing here waits. A request is started, and its reply or timeout arrives later through
// `handle_reply` and `check_timeout`, so the caller can keep displaying output meanwhile.
// One request can be pending at a time.
//
// A placement (SUG-9) is a request too: Ben writes `place <n> <expiry> <expected> <command>`
// and presses the replace key, and bash replaces the line only if it is still exactly the
// expected text, the request has not expired or been served, and no input is queued behind
// the key. Bash always replies with what it did (`PlacementMessage`). The expiry, in
// microseconds since the epoch, is the request's deadline, so a key that reaches bash late
// changes nothing. See ARCHITECTURE.md, "Placement: Bash performs and acknowledges it".
// A command chosen in the AI shelf is `shelf <n> <expiry> <expected> <command> [<previous>]`,
// which also accepts an empty line, or the line holding the previous command (D-61).
// Recall uses the same request as `recall <n> <expiry> <expected> <request>`, where `-`
// stands for an empty line.
//
// A request that times out has already handed its key to bash's input, and Ben cannot take
// it back. Bash may still act on that key later, and an edit it makes cannot be undone. So
// after a timeout, line requests are suspended for the rest of the session, and a late
// reply does not resume them. See ARCHITECTURE.md, "Readline line access".

#pragma once

#include "ben/shell/command_line.hpp"
#include "io_error.hpp"
#include "readline/activation.hpp"
#include "readline/message.hpp"
#include "session_token.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace ben::shell::readline
{

// The key that makes bash send the current line: `Ctrl+X Ctrl+A`.
inline constexpr std::string_view kReadTrigger = "\x18\x01";
// The key that makes bash replace the current line: `Ctrl+X Ctrl+B`.
inline constexpr std::string_view kReplaceTrigger = "\x18\x02";

// The alternatives of `LineError`.
namespace line_error
{

// Another request is still pending.
struct Busy
{
};

// The command could not be written to the pipe, so the key was not sent.
struct CommandNotSent
{
    IoError error;
};

// The command was written, but the key could not be sent, because bash's input is closed.
// Line requests are now suspended, because part of the key may have reached bash.
struct KeyNotSent
{
};

// An earlier request timed out, so line requests are suspended for this session.
struct Suspended
{
};

} // namespace line_error

// Why a request could not be started.
using LineError =
    std::variant<line_error::Busy, line_error::CommandNotSent, line_error::KeyNotSent, line_error::Suspended>;

[[nodiscard]] std::string to_string(const LineError& error);

// Sends keys to bash, behind any keys the user typed before. Returns false if bash's input
// is closed.
using KeySender = std::function<bool(std::string_view)>;

class LineAccess
{
public:
    // `commands` is the named pipe that carries commands to bash.
    explicit LineAccess(std::filesystem::path commands) : commands_(std::move(commands))
    {
    }

    // Asks bash for the current line: writes the command, tagged with `token`, then sends
    // the read key with `keys`. The reply arrives through `handle_reply`, or the request
    // times out at `now + timeout`.
    [[nodiscard]] std::expected<void, LineError> start_read(
        const SessionToken& token,
        const KeySender& keys,
        Clock::time_point now,
        Clock::duration timeout);

    // Asks bash to replace the current line with `line`. Only a validated `CommandLine` can
    // be placed (SH-7). The reply holds bash's line after the replacement. Not used by the
    // running application.
    [[nodiscard]] std::expected<void, LineError> start_replace(
        const SessionToken& token,
        const CommandLine& line,
        const KeySender& keys,
        Clock::time_point now,
        Clock::duration timeout);

    // Asks bash to replace the line with `command`, but only if the line is still exactly
    // `expected`, and only before `now + timeout`, on the system clock as well. Only a
    // validated `CommandLine` can be placed (SH-7). The reply arrives through
    // `handle_placement`, or the request times out as a line request does. For a refinement
    // bash keeps the question it holds, the original request, in place of `expected`.
    [[nodiscard]] std::expected<void, LineError> start_place(
        const SessionToken& token,
        std::string_view expected,
        const CommandLine& command,
        const KeySender& keys,
        Clock::time_point now,
        Clock::duration timeout,
        bool refinement = false);

    // As `start_place`, for a command chosen in the AI shelf (D-61): bash places it over
    // `expected`, the request it answers, over an exactly empty line, or over `previous`, the
    // command of the same request that the shelf placed before, if not empty; and it forgets
    // the question and the suggestion it held, as for recall.
    [[nodiscard]] std::expected<void, LineError> start_shelf_place(
        const SessionToken& token,
        std::string_view expected,
        const CommandLine& command,
        std::string_view previous,
        const KeySender& keys,
        Clock::time_point now,
        Clock::duration timeout);

    // As `start_place`, for recall (AIH-12): places the recalled `request`, or with none the
    // empty line, over `expected`, which may be empty. Bash forgets the question and the
    // suggestion it held, so the AI shortcut over a recalled request is a new request. Only a
    // validated `CommandLine`, or nothing, can be placed (SH-7). The reply arrives through
    // `handle_placement`.
    [[nodiscard]] std::expected<void, LineError> start_recall(
        const SessionToken& token,
        std::string_view expected,
        const std::optional<CommandLine>& request,
        const KeySender& keys,
        Clock::time_point now,
        Clock::duration timeout);

    // Checks an authenticated payload from bash's output, received at `now`. Returns the
    // reply if it is well formed and answers the pending read or replace request, which is
    // then complete.
    // The deadline is checked first, so an expired request cannot succeed. Anything else is
    // discarded and changes nothing.
    [[nodiscard]] std::optional<BashLineMessage> handle_reply(
        const AuthenticatedPayload& payload,
        Clock::time_point now);

    // As `handle_reply`, for the pending placement.
    [[nodiscard]] std::optional<PlacementMessage> handle_placement(
        const AuthenticatedPayload& payload,
        Clock::time_point now);

    // Ends the pending request if its deadline has passed, and suspends line requests for
    // the rest of the session. Returns whether it did. A reply that arrives afterwards is
    // discarded.
    bool check_timeout(Clock::time_point now);

    // When the pending request times out, if one is pending.
    [[nodiscard]] std::optional<Clock::time_point> deadline() const;

    // Writes Ben's answer to an activation to the command pipe, tagged with `token`. It
    // fails at once if bash is not reading the pipe.
    [[nodiscard]] std::expected<void, IoError> send_answer(const SessionToken& token, const Answer& answer) const;

private:
    // The request whose reply is awaited.
    struct Pending
    {
        std::uint64_t request = 0;
        Clock::time_point deadline;
        // Whether it is a placement, whose reply is a `PlacementMessage`.
        bool placement = false;
    };

    // Writes the command for the next request, then the key. The key is sent only if the
    // command was written, so a key never reaches bash without its command.
    std::expected<void, LineError> start(
        const SessionToken& token,
        const std::function<std::string(std::uint64_t)>& command,
        std::string_view trigger,
        const KeySender& keys,
        Clock::time_point now,
        Clock::duration timeout,
        bool placement = false);

    // Writes `command` to the pipe, preceded by the token, as one line.
    [[nodiscard]] std::expected<void, IoError> send_command(const SessionToken& token, std::string_view command) const;

    std::filesystem::path commands_;
    std::uint64_t last_request_ = 0;
    std::optional<Pending> pending_;
    // Set once a request has timed out, or its key could not be handed off. Never cleared.
    bool suspended_ = false;
};

} // namespace ben::shell::readline
