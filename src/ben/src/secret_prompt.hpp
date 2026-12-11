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
//
// `RawTerminal` is the terminal handling behind the prompt. Setup's menu
// (terminal_menu.hpp) uses it too.

#pragma once

#include <termios.h>

#include <chrono>
#include <csignal>
#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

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

// The terminal's size in characters.
struct TerminalSize
{
    std::size_t rows = 0;
    std::size_t columns = 0;

    bool operator==(const TerminalSize&) const = default;
};

// What a wait for input brought.
struct TerminalInput
{
    // What was typed. Empty when nothing came within the wait.
    std::string bytes;
    // The input ended (the terminal went away) or a cancelling signal arrived.
    bool finished = false;
};

// The terminal itself (`/dev/tty`), for one prompt at a time.
//
// `start` turns off echo, line editing and signal keys, discards input typed before it, and
// records SIGTERM, SIGHUP and SIGINT instead of letting them end the program. Their handlers
// only record the signal, which `read` sees within `kPollInterval`. `restore`, or the
// destructor, puts back the terminal's settings and then the previous handlers, however the
// prompt ends, also when `start` failed part way.
//
// Neither copyable nor movable: it is a guard for one scope, like a C# `using` block. Only
// one may be started at a time, since the signal handlers share one record.
class RawTerminal
{
public:
    // Opens the terminal. Without one, `is_open` is false and nothing else works.
    RawTerminal();
    RawTerminal(const RawTerminal&) = delete;
    RawTerminal& operator=(const RawTerminal&) = delete;
    ~RawTerminal();

    [[nodiscard]] bool is_open() const;

    // Writes all of `text`. On failure, `errno` says why.
    [[nodiscard]] bool write(std::string_view text) const;

    // The error is a message to show.
    [[nodiscard]] std::expected<void, std::string> start();

    // Waits for input, for at most `wait` when given. The error is a message to show.
    [[nodiscard]] std::expected<TerminalInput, std::string> read(
        std::optional<std::chrono::milliseconds> wait = std::nullopt) const;

    // The cancelling signal recorded since `start`, or 0.
    [[nodiscard]] int signal() const;

    // The terminal's size, if it reports one.
    [[nodiscard]] std::optional<TerminalSize> size() const;

    // Puts back the settings and the handlers now. Later calls do nothing.
    void restore();

private:
    int descriptor_ = -1;
    termios saved_settings_{};
    bool settings_saved_ = false;
    std::vector<std::pair<int, struct sigaction>> previous_handlers_;
};

// Shows `prompt` on the terminal and reads a line without showing it. The error is a
// message to show; it never holds what was typed.
[[nodiscard]] std::expected<Outcome, std::string> read_hidden(std::string_view prompt);

} // namespace ben::app
