#include "signal_watcher.hpp"

#include "file_descriptor.hpp"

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
void watch(int signals, int stop, const ShellSession& session)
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
                const std::expected<WindowSize, IoError> size = terminal_size();
                if (size)
                {
                    session.resize(*size);
                }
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

std::expected<SignalWatcher, IoError> SignalWatcher::start(const ShellSession& session)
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
        watcher.thread_ = std::jthread(watch, (*pipe)->read_end.get(), watcher.stop_.descriptor(), std::cref(session));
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
