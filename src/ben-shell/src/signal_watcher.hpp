// Window resizing and shutdown signals. Private to ben-shell.
//
// While a `SignalWatcher` runs:
// - SIGWINCH, sent when the user's terminal window changes size, resizes bash's PTY to
//   match, and the kernel tells bash with its own SIGWINCH;
// - SIGTERM and SIGHUP (the terminal was closed) stop bash. Bash's output then ends, the core
//   loop returns, and Ben restores the terminal and exits normally. After the first of them,
//   the watcher stops: later signals of these three kinds are ignored.
//
// The signal handler only writes the signal's number to a pipe, which is all a handler can
// safely do. The watcher's thread reads the pipe and acts. Any thread may receive the
// signal, including threads started by libraries, so nothing depends on which one does.
//
// Only one `SignalWatcher` may exist at a time, because a signal handler has only global
// state to reach it: the pipe, created once and kept open for the life of the process, so
// the handler never writes to a descriptor that was closed and reused. Destroying the
// watcher stops and joins its thread; the handlers stay installed and do nothing, so a late
// signal can no longer stop Ben before the terminal is restored. Move-only: the thread
// refers to descriptors that move with the object, not to the object.

#pragma once

#include "io_error.hpp"
#include "shell_session.hpp"
#include "stop_signal.hpp"

#include <expected>
#include <thread>

namespace ben::shell
{

class SignalWatcher
{
public:
    // Installs the handlers and starts watching for `session`, which must outlive the
    // watcher.
    [[nodiscard]] static std::expected<SignalWatcher, IoError> start(const ShellSession& session);

    SignalWatcher(const SignalWatcher&) = delete;
    SignalWatcher& operator=(const SignalWatcher&) = delete;
    SignalWatcher(SignalWatcher&&) noexcept = default;
    SignalWatcher& operator=(SignalWatcher&&) = delete;
    ~SignalWatcher();

private:
    explicit SignalWatcher(StopSignal stop) : stop_(std::move(stop))
    {
    }

    StopSignal stop_;
    // Declared last, so it is destroyed first: it never runs after the stop signal it waits
    // on is closed.
    std::jthread thread_;
};

} // namespace ben::shell
