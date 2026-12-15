// Window resizing and shutdown signals. Private to ben-shell.
//
// While a `SignalWatcher` runs:
// - SIGWINCH, sent when the user's terminal window changes size, calls `on_resize`, which
//   posts an event to the core. The core alone sizes bash's PTY, as the AI shelf may take rows
//   from it;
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
#include <functional>
#include <string_view>
#include <thread>

namespace ben::shell
{

class SignalWatcher
{
public:
    // Installs the handlers and starts watching for `session`, which must outlive the
    // watcher. `on_resize` is called on the watcher's thread after each SIGWINCH, so it must be
    // thread-safe and must not outlive what it refers to.
    [[nodiscard]] static std::expected<SignalWatcher, IoError> start(
        const ShellSession& session,
        std::function<void()> on_resize);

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

// The terminal reset for a fatal signal (SHF-13): the AI shelf leaves a smaller scrolling
// region, which would outlive a Ben that dies without restoring it.
//
// `install_terminal_reset` handles SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGINT, SIGQUIT and
// SIGSEGV, each only where it has its default disposition, so a sanitizer's handler is kept.
// The handler writes the bytes of the last `set_terminal_reset` to `descriptor` with one
// `write`, then lets the signal take its default action. SIGKILL cannot be handled.
void install_terminal_reset(int descriptor);

// Sets the bytes the handler writes, empty for none. Longer than 64 bytes writes nothing.
// Call from one thread.
void set_terminal_reset(std::string_view bytes);

} // namespace ben::shell
