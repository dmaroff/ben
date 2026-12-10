// The prompt for the API key: what is typed is never shown (Unix). Private to the `ben`
// program.
//
// It reads from the terminal itself (`/dev/tty`), never from piped input. While it waits,
// the terminal does not echo, edit lines or turn keys into signals, and the key is read
// byte by byte: Enter finishes, Backspace deletes, `Ctrl+U` clears, and `Ctrl+C` or
// `Ctrl+D` cancels. Only printable ASCII can be part of a key; anything else is ignored.
//
// SIGTERM, SIGHUP and SIGINT sent from elsewhere also cancel it. Their handlers only
// record the signal. The prompt sees it within `kPollInterval`, returns, and the terminal
// is restored before Ben exits. A guard restores the terminal's settings and the previous
// signal handlers however the prompt ends, so echo is never left off.
//
// Nothing here writes the key anywhere: not to the terminal, and not into an error.

#pragma once

#include <chrono>
#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <variant>

namespace ben::app
{

// The longest key accepted, in bytes. Further characters are ignored.
inline constexpr std::size_t kMaxKeyBytes = 1024;
// How often the prompt checks for a signal while no key is pressed.
inline constexpr std::chrono::milliseconds kPollInterval{100};

// The alternatives of `Outcome`: how the prompt ended.
namespace outcome
{

// Enter was pressed after this text. It may be empty.
struct Entered
{
    std::string text;

    bool operator==(const Entered&) const = default;
};

// `Ctrl+C` or `Ctrl+D` was pressed, or the terminal went away.
struct Cancelled
{
    bool operator==(const Cancelled&) const = default;
};

// This signal arrived.
struct Signalled
{
    int signal = 0;

    bool operator==(const Signalled&) const = default;
};

} // namespace outcome

using Outcome = std::variant<outcome::Entered, outcome::Cancelled, outcome::Signalled>;

// What one byte of input does to the text typed so far.
enum class Step
{
    More,
    Done,
    Cancel,
};

[[nodiscard]] Step feed(std::string& entry, unsigned char byte);

// Shows `prompt` on the terminal and reads a line without showing it. The error is a
// message to show; it never holds what was typed.
[[nodiscard]] std::expected<Outcome, std::string> read_hidden(std::string_view prompt);

} // namespace ben::app
