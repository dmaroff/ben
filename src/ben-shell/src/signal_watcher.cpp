#include "signal_watcher.hpp"

#include "file_descriptor.hpp"

#include <algorithm>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cerrno>
#include <system_error>

namespace ben::shell
{

namespace
{

// The pipe from the signal handler to the watcher's thread. Created by the first watcher
// and never closed: see the header.
struct SignalPipe
{
    FileDescriptor read_end;
    FileDescriptor write_end;
};

// The write end for the handler, or -1 while no watcher is active. The handler can read
// only lock-free atomics.
std::atomic<int> g_handler_pipe{-1};
static_assert(std::atomic<int>::is_always_lock_free);

// The bytes a fatal signal writes, and where. The length is published after the bytes, so the
// handler reads a complete reset or none.
std::array<char, 64> g_reset_bytes{};
std::atomic<std::size_t> g_reset_size{0};
std::atomic<int> g_reset_descriptor{-1};
static_assert(std::atomic<std::size_t>::is_always_lock_free);

void handle_fatal_signal(int signal)
{
    const std::size_t size = g_reset_size.load();
    const int descriptor = g_reset_descriptor.load();
    if (size > 0 && descriptor >= 0)
    {
        [[maybe_unused]] const ssize_t written = ::write(descriptor, g_reset_bytes.data(), size);
    }
    // `SA_RESETHAND` has given the signal its default action back.
    ::raise(signal);
}

void handle_signal(int signal)
{
    const int saved_errno = errno;
    const int descriptor = g_handler_pipe.load();
    if (descriptor >= 0)
    {
        // Non-blocking: if the pipe is full, the signal is dropped, and the watcher already
        // has unread signals of its own.
        const auto byte = static_cast<unsigned char>(signal);
        [[maybe_unused]] const ssize_t written = ::write(descriptor, &byte, 1);
    }
    errno = saved_errno;
}

// The process-wide pipe, created on first use.
std::expected<const SignalPipe*, IoError> signal_pipe()
{
    static std::expected<SignalPipe, IoError> pipe = []() -> std::expected<SignalPipe, IoError>
    {
        int ends[2];
        if (::pipe2(ends, O_CLOEXEC | O_NONBLOCK) != 0)
        {
            return std::unexpected(last_os_error());
        }
        return SignalPipe{.read_end = FileDescriptor(ends[0]), .write_end = FileDescriptor(ends[1])};
    }();
    if (!pipe)
    {
        return std::unexpected(pipe.error());
    }
    return &*pipe;
}

// Discards signals written while no watcher was active.
void drain(int descriptor)
{
    std::array<unsigned char, 64> buffer{};
    while (::read(descriptor, buffer.data(), buffer.size()) > 0)
    {
    }
}

// The thread: acts on each signal until the stop signal is raised or bash is stopped.
void watch(int signals, int stop, const ShellSession& session, const std::function<void()>& on_resize)
{
    std::array<pollfd, 2> entries{
        pollfd{.fd = signals, .events = POLLIN, .revents = 0},
        pollfd{.fd = stop, .events = POLLIN, .revents = 0},
    };
    while (true)
    {
        if (::poll(entries.data(), entries.size(), -1) < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return;
        }
        if ((entries[1].revents & POLLIN) != 0)
        {
            return;
        }
        unsigned char signal = 0;
        while (::read(signals, &signal, 1) == 1)
        {
            if (signal == SIGWINCH)
            {
                on_resize();
            }
            else
            {
                session.terminate();
                return;
            }
        }
    }
}

} // namespace

std::expected<SignalWatcher, IoError> SignalWatcher::start(const ShellSession& session, std::function<void()> on_resize)
{
    const std::expected<const SignalPipe*, IoError> pipe = signal_pipe();
    if (!pipe)
    {
        return std::unexpected(pipe.error());
    }
    std::expected<StopSignal, IoError> stop = StopSignal::create();
    if (!stop)
    {
        return std::unexpected(stop.error());
    }
    drain((*pipe)->read_end.get());

    struct sigaction action{};
    action.sa_handler = handle_signal;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    for (const int signal : {SIGWINCH, SIGTERM, SIGHUP})
    {
        if (::sigaction(signal, &action, nullptr) != 0)
        {
            return std::unexpected(last_os_error());
        }
    }

    SignalWatcher watcher(std::move(*stop));
    try
    {
        // The thread gets its own copy of `on_resize`.
        watcher.thread_ = std::jthread(
            watch, (*pipe)->read_end.get(), watcher.stop_.descriptor(), std::cref(session), std::move(on_resize));
    }
    catch (const std::system_error& error)
    {
        // Nobody would act on the signals, so they get their default handling back.
        for (const int signal : {SIGWINCH, SIGTERM, SIGHUP})
        {
            ::signal(signal, SIG_DFL);
        }
        return std::unexpected(IoError{.code = error.code(), .message = error.what()});
    }
    g_handler_pipe.store((*pipe)->write_end.get());
    return watcher;
}

void install_terminal_reset(int descriptor)
{
    g_reset_descriptor.store(descriptor);
    for (const int signal : {SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGINT, SIGQUIT, SIGSEGV})
    {
        struct sigaction current{};
        if (::sigaction(signal, nullptr, &current) != 0 || (current.sa_flags & SA_SIGINFO) != 0 ||
            current.sa_handler != SIG_DFL)
        {
            continue;
        }
        struct sigaction action{};
        action.sa_handler = handle_fatal_signal;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESETHAND | SA_NODEFER;
        ::sigaction(signal, &action, nullptr);
    }
}

void set_terminal_reset(std::string_view bytes)
{
    g_reset_size.store(0);
    if (bytes.size() <= g_reset_bytes.size())
    {
        std::ranges::copy(bytes, g_reset_bytes.begin());
        g_reset_size.store(bytes.size());
    }
}

SignalWatcher::~SignalWatcher()
{
    if (thread_.joinable())
    {
        g_handler_pipe.store(-1);
        stop_.raise();
        thread_.join();
    }
}

} // namespace ben::shell
