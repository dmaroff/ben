#include "terminal.hpp"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <optional>
#include <string>
#include <utility>

namespace ben::shell
{

namespace
{

// The size of the terminal `descriptor`, if it is one.
std::optional<WindowSize> window_size(int descriptor)
{
    winsize size{};
    if (::ioctl(descriptor, TIOCGWINSZ, &size) != 0)
    {
        return std::nullopt;
    }
    return WindowSize{.rows = size.ws_row, .columns = size.ws_col};
}

// The value `tput <capability>` prints, if above zero. Its input is empty and its errors
// are discarded, so it neither reads keys nor prints anything.
std::optional<std::uint16_t> tput_value(const char* capability)
{
    const std::string command = std::string("tput ") + capability + " </dev/null 2>/dev/null";
    FILE* pipe = ::popen(command.c_str(), "r");
    if (pipe == nullptr)
    {
        return std::nullopt;
    }
    std::string output;
    std::array<char, 256> buffer{};
    std::size_t count = 0;
    while ((count = std::fread(buffer.data(), 1, buffer.size(), pipe)) > 0)
    {
        output.append(buffer.data(), count);
    }
    ::pclose(pipe);
    const std::uint16_t value = tput_digits(output);
    if (value == 0)
    {
        return std::nullopt;
    }
    return value;
}

// Opens `/dev/tty` for reading and writing.
std::expected<FileDescriptor, IoError> open_controlling_terminal()
{
    const int descriptor = ::open("/dev/tty", O_RDWR | O_CLOEXEC);
    if (descriptor < 0)
    {
        return std::unexpected(last_os_error());
    }
    return FileDescriptor(descriptor);
}

} // namespace

std::uint16_t tput_digits(std::string_view output)
{
    // Wraps around on overflow, as a 16-bit count does.
    std::uint16_t value = 0;
    for (const char character : output)
    {
        if (character >= '0' && character <= '9')
        {
            value = static_cast<std::uint16_t>(value * 10 + (character - '0'));
        }
    }
    return value;
}

std::expected<WindowSize, IoError> terminal_size()
{
    std::optional<WindowSize> size;
    std::expected<FileDescriptor, IoError> tty = open_controlling_terminal();
    size = window_size(tty ? tty->get() : STDOUT_FILENO);
    if (size)
    {
        return *size;
    }
    // Saved before `tput` runs, which changes `errno`.
    const IoError error = last_os_error();
    const std::optional<std::uint16_t> columns = tput_value("cols");
    const std::optional<std::uint16_t> rows = tput_value("lines");
    if (columns && rows)
    {
        return WindowSize{.rows = *rows, .columns = *columns};
    }
    return std::unexpected(error);
}

std::expected<RawModeGuard, IoError> RawModeGuard::enable()
{
    if (::isatty(STDIN_FILENO) == 1)
    {
        return enable_on(STDIN_FILENO);
    }
    std::expected<FileDescriptor, IoError> tty = open_controlling_terminal();
    if (!tty)
    {
        return std::unexpected(tty.error());
    }
    std::expected<RawModeGuard, IoError> guard = enable_on(tty->get());
    if (guard)
    {
        guard->owned_ = std::move(*tty);
    }
    return guard;
}

std::expected<RawModeGuard, IoError> RawModeGuard::enable_on(int descriptor)
{
    termios original{};
    if (::tcgetattr(descriptor, &original) != 0)
    {
        return std::unexpected(last_os_error());
    }
    termios raw = original;
    ::cfmakeraw(&raw);
    if (::tcsetattr(descriptor, TCSANOW, &raw) != 0)
    {
        return std::unexpected(last_os_error());
    }
    return RawModeGuard(FileDescriptor(), descriptor, original, raw);
}

RawModeGuard::RawModeGuard(RawModeGuard&& other) noexcept
    : owned_(std::move(other.owned_)), descriptor_(std::exchange(other.descriptor_, -1)), original_(other.original_),
      raw_(other.raw_)
{
}

void RawModeGuard::use_original() const noexcept
{
    if (descriptor_ >= 0)
    {
        ::tcsetattr(descriptor_, TCSADRAIN, &original_);
    }
}

void RawModeGuard::use_raw() const noexcept
{
    if (descriptor_ >= 0)
    {
        ::tcsetattr(descriptor_, TCSADRAIN, &raw_);
    }
}

RawModeGuard::~RawModeGuard()
{
    if (descriptor_ >= 0)
    {
        // The terminal may be gone (SIGHUP), so failure is ignored.
        ::tcsetattr(descriptor_, TCSANOW, &original_);
    }
}

} // namespace ben::shell
