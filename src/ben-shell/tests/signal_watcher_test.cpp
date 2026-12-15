#include "signal_watcher.hpp"

#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <gtest/gtest.h>
#include <string_view>

#include <signal.h>

#include <chrono>

#include "shell_test_support.hpp"

namespace
{

using ben::shell::SessionDir;
using ben::shell::ShellSession;
using ben::shell::SignalWatcher;
using namespace ben::shell::testing;
using namespace std::chrono_literals;

constexpr ben::shell::WindowSize kSize{.rows = 24, .columns = 80};

ShellSession start_bash(const SessionDir& dir)
{
    return ShellSession::spawn(kSize, bash_in(make_home(dir, std::nullopt))).value();
}

// SIGTERM and SIGHUP each stop bash, which ends its output, so Ben can restore the
// terminal and exit normally.
TEST(SignalWatcher, ShutdownSignalsStopBash)
{
    for (const int signal : {SIGTERM, SIGHUP})
    {
        const SessionDir dir = SessionDir::create().value();
        const ShellSession session = start_bash(dir);
        OutputReader reader(session.master());
        write_all(session.master(), "echo ready-$((40+2))\n");
        ASSERT_TRUE(reader.wait_for("ready-42"));

        const auto watcher = SignalWatcher::start(
            session,
            []
            {
            });
        ASSERT_TRUE(watcher.has_value());
        ASSERT_EQ(::kill(::getpid(), signal), 0);
        EXPECT_TRUE(reader.wait_for_end()) << "signal " << signal;
    }
}

// SIGQUIT, which sanitizers leave alone, in a child that shares only the pipe.
TEST(TerminalReset, AFatalSignalWritesTheResetAndStillEndsTheProcess)
{
    int ends[2];
    ASSERT_EQ(::pipe(ends), 0);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0)
    {
        const rlimit no_core{.rlim_cur = 0, .rlim_max = 0};
        ::setrlimit(RLIMIT_CORE, &no_core);
        ::signal(SIGQUIT, SIG_DFL);
        ben::shell::install_terminal_reset(ends[1]);
        ben::shell::set_terminal_reset("reset");
        ::raise(SIGQUIT);
        ::_exit(0);
    }
    ::close(ends[1]);
    std::array<char, 16> bytes{};
    const ssize_t count = ::read(ends[0], bytes.data(), bytes.size());
    ::close(ends[0]);
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    EXPECT_TRUE(WIFSIGNALED(status));
    EXPECT_EQ(WTERMSIG(status), SIGQUIT);
    ASSERT_EQ(count, 5);
    EXPECT_EQ(std::string_view(bytes.data(), 5), "reset");
}

TEST(SignalWatcher, ResizingDoesNotStopBash)
{
    const SessionDir dir = SessionDir::create().value();
    const ShellSession session = start_bash(dir);
    OutputReader reader(session.master());
    const auto watcher = SignalWatcher::start(
        session,
        []
        {
        });
    ASSERT_TRUE(watcher.has_value());
    ASSERT_EQ(::kill(::getpid(), SIGWINCH), 0);
    write_all(session.master(), "echo alive-$((40+2))\n");
    EXPECT_TRUE(reader.wait_for("alive-42")) << reader.output();
}

TEST(SignalWatcher, AfterTheWatcherIsDestroyedShutdownSignalsAreIgnored)
{
    const SessionDir dir = SessionDir::create().value();
    const ShellSession session = start_bash(dir);
    OutputReader reader(session.master());
    {
        const auto watcher = SignalWatcher::start(
            session,
            []
            {
            });
        ASSERT_TRUE(watcher.has_value());
    }
    // This process survives, and so does bash.
    ASSERT_EQ(::kill(::getpid(), SIGTERM), 0);
    ASSERT_EQ(::kill(::getpid(), SIGHUP), 0);
    write_all(session.master(), "echo alive-$((40+2))\n");
    EXPECT_TRUE(reader.wait_for("alive-42")) << reader.output();
}

TEST(SignalWatcher, DestroyingStopsTheThreadPromptly)
{
    const SessionDir dir = SessionDir::create().value();
    const ShellSession session = start_bash(dir);
    const auto started = std::chrono::steady_clock::now();
    {
        const auto watcher = SignalWatcher::start(
            session,
            []
            {
            });
        ASSERT_TRUE(watcher.has_value());
    }
    EXPECT_LT(std::chrono::steady_clock::now() - started, 1s);
}

} // namespace
