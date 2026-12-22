// Bash running in a pseudo-terminal (PTY). Private to ben-shell.
//
// `ShellSession` owns the PTY's master side and the child process. Bash gets the PTY's
// other side as its controlling terminal, in a session of its own, so it behaves as in any
// terminal: job control works, and the window size reaches it with SIGWINCH.
//
// Ben reads bash's output from the master and writes the user's keys to it. The master is
// non-blocking, so the threads that read and write it wait in `poll`, where they can also be
// stopped. Writing is done by one thread only (see `pty_writer.hpp`).
//
// Destroying a `ShellSession` stops bash if it is still running (SIGHUP, then SIGKILL after
// a grace period), closes the master and collects bash's exit status, so no process is left
// behind. Move-only: two owners would both collect it.

#pragma once

#include "child_command.hpp"
#include "file_descriptor.hpp"
#include "terminal.hpp"

#include <sys/types.h>

#include <expected>
#include <string>

namespace ben::shell
{

class ShellSession
{
public:
    // Opens a PTY of `size` and starts `command` in it. The error is the message for the
    // user.
    [[nodiscard]] static std::expected<ShellSession, std::string> spawn(WindowSize size, const ChildCommand& command);

    ShellSession(const ShellSession&) = delete;
    ShellSession& operator=(const ShellSession&) = delete;
    ShellSession(ShellSession&& other) noexcept;
    ShellSession& operator=(ShellSession&&) = delete;
    ~ShellSession();

    // The master side, non-blocking, for reading bash's output and writing its input. Owned
    // by this object, so it must not be used after the session is destroyed.
    [[nodiscard]] int master() const
    {
        return master_.get();
    }

    // Tells the PTY, and so bash, the new window size. Safe to call from any thread.
    void resize(WindowSize size) const;

    // Stops bash: SIGHUP, which bash handles by passing it to its jobs and exiting, then
    // SIGKILL if it is still running after about 200 milliseconds. Safe to call from any
    // thread, more than once. Does not collect the exit status, so the process ID stays
    // bash's until this object is destroyed.
    void terminate() const;

    // Bash's process ID.
    [[nodiscard]] pid_t pid() const
    {
        return pid_;
    }

    // Whether bash has exited, without collecting its status. Safe to call from any thread.
    [[nodiscard]] bool has_exited() const;

private:
    ShellSession(FileDescriptor master, pid_t pid) : master_(std::move(master)), pid_(pid)
    {
    }

    FileDescriptor master_;
    // -1 once moved from.
    pid_t pid_ = -1;
};

} // namespace ben::shell
