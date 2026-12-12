#include "secret_prompt.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <format>
#include <utility>
#include <vector>

namespace ben::app
{

namespace
{

// The signals that cancel the prompt.
constexpr std::array kSignals = {SIGTERM, SIGHUP, SIGINT};

// The signal last recorded by `record`, or 0. `volatile std::sig_atomic_t` is the type
// the C++ standard guarantees a signal handler may write. This is the only state shared
// with a handler, and it is global because a handler cannot be given anything else.
volatile std::sig_atomic_t g_received = 0;

// The signal handler. It only stores the signal; restoring the terminal waits for the
// prompt's loop, outside the handler.
extern "C" void record(int signal)
{
    g_received = signal;
}

// The system's message and the error number: `No such device (os error 19)`.
std::string describe(int error)
{
    return std::format("{} (os error {})", std::strerror(error), error);
}

// Writes all of `text`, carrying on after interruptions.
bool write_all(int descriptor, std::string_view text)
{
    while (!text.empty())
    {
        const ssize_t count = ::write(descriptor, text.data(), text.size());
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0)
        {
            return false;
        }
        text.remove_prefix(static_cast<std::size_t>(count));
    }
    return true;
}

// Reads until Enter, a cancel key, the end of input or a signal.
std::expected<Outcome, std::string> read_entry(const RawTerminal& terminal)
{
    std::string entry;
    while (true)
    {
        std::expected<TerminalInput, std::string> input = terminal.read();
        if (!input)
        {
            return std::unexpected(std::move(input.error()));
        }
        if (input->finished)
        {
            break;
        }
        for (const char byte : input->bytes)
        {
            switch (feed(entry, static_cast<unsigned char>(byte)))
            {
                case Step::More:
                    break;
                case Step::Done:
                    return outcome::Entered{.text = std::move(entry)};
                case Step::Cancel:
                    return outcome::Cancelled{};
            }
        }
    }
    // A hangup can end the input before its signal is seen: the signal is the reason.
    if (const int signal = terminal.signal(); signal != 0)
    {
        return outcome::Signalled{.signal = signal};
    }
    return outcome::Cancelled{};
}

} // namespace

Step feed(std::string& entry, unsigned char byte)
{
    switch (byte)
    {
        case '\r':
        case '\n':
            return Step::Done;
        case 0x03:
        case 0x04:
            return Step::Cancel;
        case 0x7F:
        case 0x08:
            if (!entry.empty())
            {
                entry.pop_back();
            }
            return Step::More;
        case 0x15:
            entry.clear();
            return Step::More;
        default:
            // Spaces, other control keys and non-ASCII bytes are never part of a key.
            if (byte >= 0x21 && byte <= 0x7E && entry.size() < kMaxKeyBytes)
            {
                entry.push_back(static_cast<char>(byte));
            }
            return Step::More;
    }
}

RawTerminal::RawTerminal() : descriptor_(::open("/dev/tty", O_RDWR | O_CLOEXEC))
{
}

RawTerminal::~RawTerminal()
{
    restore();
    if (descriptor_ >= 0)
    {
        ::close(descriptor_);
    }
}

bool RawTerminal::is_open() const
{
    return descriptor_ >= 0;
}

bool RawTerminal::write(std::string_view text) const
{
    return write_all(descriptor_, text);
}

std::expected<void, std::string> RawTerminal::start()
{
    g_received = 0;
    if (::tcgetattr(descriptor_, &saved_settings_) != 0)
    {
        return std::unexpected(describe(errno));
    }
    settings_saved_ = true;
    // The handlers first, so a signal is never missed while echo is off. No SA_RESTART, so
    // a signal interrupts a waiting `poll`.
    for (int signal : kSignals)
    {
        struct sigaction action{};
        action.sa_handler = record;
        sigemptyset(&action.sa_mask);
        struct sigaction previous{};
        if (::sigaction(signal, &action, &previous) != 0)
        {
            return std::unexpected(describe(errno));
        }
        previous_handlers_.emplace_back(signal, previous);
    }
    termios settings = saved_settings_;
    settings.c_lflag &= ~static_cast<tcflag_t>(ECHO | ICANON | ISIG | IEXTEN);
    settings.c_iflag &= ~static_cast<tcflag_t>(IXON | ICRNL);
    settings.c_cc[VMIN] = 1;
    settings.c_cc[VTIME] = 0;
    // Discards anything typed before the prompt, so it cannot become part of the answer.
    if (::tcsetattr(descriptor_, TCSAFLUSH, &settings) != 0)
    {
        return std::unexpected(describe(errno));
    }
    return {};
}

std::expected<TerminalInput, std::string> RawTerminal::read(std::optional<std::chrono::milliseconds> wait) const
{
    using std::chrono::steady_clock;
    const std::optional<steady_clock::time_point> deadline =
        wait ? std::optional(steady_clock::now() + *wait) : std::nullopt;
    std::array<char, 256> buffer{};
    while (true)
    {
        if (g_received != 0)
        {
            return TerminalInput{.bytes = {}, .finished = true};
        }
        auto timeout = kPollInterval;
        if (deadline)
        {
            const auto left = std::chrono::ceil<std::chrono::milliseconds>(*deadline - steady_clock::now());
            if (left <= std::chrono::milliseconds::zero())
            {
                return TerminalInput{};
            }
            timeout = std::min(timeout, left);
        }
        pollfd wanted{.fd = descriptor_, .events = POLLIN, .revents = 0};
        const int ready = ::poll(&wanted, 1, static_cast<int>(timeout.count()));
        if (ready < 0 && errno == EINTR)
        {
            continue;
        }
        if (ready < 0)
        {
            return std::unexpected(describe(errno));
        }
        if (ready == 0)
        {
            continue;
        }
        const ssize_t count = ::read(descriptor_, buffer.data(), buffer.size());
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        // The end of input, or an error such as a terminal that went away.
        if (count <= 0)
        {
            return TerminalInput{.bytes = {}, .finished = true};
        }
        return TerminalInput{.bytes = std::string(buffer.data(), static_cast<std::size_t>(count)), .finished = false};
    }
}

int RawTerminal::signal() const
{
    return g_received;
}

std::optional<TerminalSize> RawTerminal::size() const
{
    winsize window{};
    if (::ioctl(descriptor_, TIOCGWINSZ, &window) != 0 || window.ws_row == 0 || window.ws_col == 0)
    {
        return std::nullopt;
    }
    return TerminalSize{.rows = window.ws_row, .columns = window.ws_col};
}

void RawTerminal::restore()
{
    if (settings_saved_)
    {
        // A failure, such as a terminal that went away, leaves nothing else to do.
        ::tcsetattr(descriptor_, TCSANOW, &saved_settings_);
        settings_saved_ = false;
    }
    for (auto it = previous_handlers_.rbegin(); it != previous_handlers_.rend(); ++it)
    {
        ::sigaction(it->first, &it->second, nullptr);
    }
    previous_handlers_.clear();
}

std::expected<Outcome, std::string> read_hidden(std::string_view prompt)
{
    RawTerminal terminal;
    if (!terminal.is_open())
    {
        return std::unexpected("a terminal is needed to type the key");
    }
    if (!terminal.write(prompt))
    {
        return std::unexpected(describe(errno));
    }
    if (auto started = terminal.start(); !started)
    {
        return std::unexpected(std::move(started.error()));
    }
    std::expected<Outcome, std::string> outcome = read_entry(terminal);
    terminal.restore();
    // After the terminal is restored. It may be gone (SIGHUP).
    static_cast<void>(terminal.write("\r\n"));
    return outcome;
}

} // namespace ben::app
