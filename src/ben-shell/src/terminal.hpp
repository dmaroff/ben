// The user's terminal: its window size, and raw mode for as long as Ben runs. Private to
// ben-shell.
//
// In raw mode the terminal passes every key to Ben as typed, without echoing it or acting
// on Ctrl+C or Ctrl+Z, so Ben can forward the keys to bash's own terminal unchanged.

#pragma once

#include "file_descriptor.hpp"
#include "io_error.hpp"

#include <termios.h>

#include <cstdint>
#include <expected>
#include <string_view>

namespace ben::shell
{

struct WindowSize
{
    std::uint16_t rows = 0;
    std::uint16_t columns = 0;

    bool operator==(const WindowSize&) const = default;
};

// The terminal's size: from `/dev/tty`, or else standard output, or else `tput cols` and
// `tput lines`.
[[nodiscard]] std::expected<WindowSize, IoError> terminal_size();

// The size `tput` reports, from its output for `cols` and `lines`: the digits it printed,
// ignoring anything else. Nothing unless both are above zero. Exposed for testing.
[[nodiscard]] std::uint16_t tput_digits(std::string_view output);

// Puts the terminal in raw mode, and restores its previous settings when destroyed: on a
// normal return, on an error, and when bash was stopped by a signal, because each of those
// returns through the owner of the guard.
//
// Move-only: only one guard may restore the settings. Restoring cannot be done for a
// process killed by a signal it does not handle; Ben handles SIGTERM and SIGHUP.
class RawModeGuard
{
public:
    // Raw mode on standard input if it is a terminal, otherwise on `/dev/tty`.
    [[nodiscard]] static std::expected<RawModeGuard, IoError> enable();

    // Raw mode on the terminal `descriptor`, which must outlive the guard. For testing.
    [[nodiscard]] static std::expected<RawModeGuard, IoError> enable_on(int descriptor);

    RawModeGuard(const RawModeGuard&) = delete;
    RawModeGuard& operator=(const RawModeGuard&) = delete;
    RawModeGuard(RawModeGuard&& other) noexcept;
    RawModeGuard& operator=(RawModeGuard&&) = delete;
    ~RawModeGuard();

    // The settings the terminal had before raw mode, put back while a program that expects an
    // ordinary terminal, such as an editor, runs on it. `use_raw` puts raw mode back. Both wait
    // for the output already written to be sent, and ignore failure: the terminal may be gone.
    void use_original() const noexcept;
    void use_raw() const noexcept;

    // The terminal's descriptor.
    [[nodiscard]] int descriptor() const noexcept
    {
        return descriptor_;
    }

private:
    RawModeGuard(FileDescriptor owned, int descriptor, const termios& original, const termios& raw)
        : owned_(std::move(owned)), descriptor_(descriptor), original_(original), raw_(raw)
    {
    }

    // `/dev/tty`, when Ben opened it; otherwise nothing.
    FileDescriptor owned_;
    // The terminal whose settings are restored; -1 once moved from.
    int descriptor_ = -1;
    termios original_{};
    termios raw_{};
};

} // namespace ben::shell
