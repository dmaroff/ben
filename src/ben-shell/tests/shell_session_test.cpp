#include "shell_session.hpp"

#include <gtest/gtest.h>

#include <signal.h>
#include <sys/wait.h>

#include <chrono>
#include <thread>

#include "shell_test_support.hpp"

namespace
{

using ben::shell::SessionDir;
using ben::shell::ShellSession;
using ben::shell::WindowSize;
using namespace ben::shell::testing;

constexpr WindowSize kSize{.rows = 24, .columns = 80};

struct Started
{
    SessionDir dir;
    ShellSession session;
};

Started start_bash(ben::shell::ChildCommand command = {})
{
    SessionDir dir = SessionDir::create().value();
    if (command.program.empty())
    {
        command = bash_in(make_home(dir, std::nullopt));
    }
    std::expected<ShellSession, std::string> session = ShellSession::spawn(kSize, command);
    EXPECT_TRUE(session.has_value()) << (session ? "" : session.error());
    return Started{.dir = std::move(dir), .session = std::move(session.value())};
}

TEST(ShellSession, BashOutputReachesTheReader)
{
    Started bash = start_bash();
    OutputReader reader(bash.session.master());
    // The typed text is echoed back, so the expected output is built by bash itself.
    write_all(bash.session.master(), "echo ready-$((40+2))\n");
    EXPECT_TRUE(reader.wait_for("ready-42")) << reader.output();
}

TEST(ShellSession, ResizeIsReportedByBash)
{
    Started bash = start_bash();
    OutputReader reader(bash.session.master());
    bash.session.resize(WindowSize{.rows = 30, .columns = 100});
    write_all(bash.session.master(), "stty size\n");
    EXPECT_TRUE(reader.wait_for("30 100")) << reader.output();
}

TEST(ShellSession, BashHasTheTerminalAsControllingTerminalInItsOwnSession)
{
    Started bash = start_bash();
    OutputReader reader(bash.session.master());
    write_all(bash.session.master(), "[ \"$(ps -o sid= -p $$)\" -eq $$ ] && tty -s && echo session-$((40+2))\n");
    EXPECT_TRUE(reader.wait_for("session-42")) << reader.output();
    // Job control needs a controlling terminal: bash would warn without one.
    EXPECT_EQ(reader.output().find("no job control"), std::string::npos) << reader.output();
}

TEST(ShellSession, BashGetsOnlyTheTerminalAndDefaultSignals)
{
    // Ben ignores SIGPIPE; bash and its commands must not inherit that.
    ::signal(SIGPIPE, SIG_IGN);
    Started bash = start_bash();
    OutputReader reader(bash.session.master());
    write_all(
        bash.session.master(),
        "ls /proc/$$/fd | tr '\\n' ' '; echo; grep -E '^Sig(Ign|Blk)' /proc/$$/status; echo done-$((40+2))\n");
    ASSERT_TRUE(reader.wait_for("done-42")) << reader.output();
    // Descriptors 0, 1, 2, and 255, bash's own copy of the terminal.
    EXPECT_NE(reader.output().find("0 1 2 255 \r\n"), std::string::npos) << reader.output();
    // SIGPIPE is bit 13 (value 0x1000): an interactive bash ignores some signals itself,
    // but not this one.
    const std::size_t ignored = reader.output().find("SigIgn:\t");
    ASSERT_NE(ignored, std::string::npos);
    const unsigned long mask = std::stoul(reader.output().substr(ignored + 8, 16), nullptr, 16);
    EXPECT_EQ(mask & (1UL << (SIGPIPE - 1)), 0UL) << reader.output();
    ::signal(SIGPIPE, SIG_DFL);
}

TEST(ShellSession, StartsInTheCommandsDirectory)
{
    SessionDir dir = SessionDir::create().value();
    ben::shell::ChildCommand command = bash_in(make_home(dir, std::nullopt));
    std::filesystem::create_directory(dir.path() / "work");
    command.directory = dir.path() / "work";
    Started bash = start_bash(command);
    OutputReader reader(bash.session.master());
    write_all(bash.session.master(), "pwd\n");
    EXPECT_TRUE(reader.wait_for((dir.path() / "work").string() + "\r\n")) << reader.output();
}

TEST(ShellSession, TerminateStopsBashAndEndsTheOutput)
{
    Started bash = start_bash();
    OutputReader reader(bash.session.master());
    write_all(bash.session.master(), "echo ready-$((40+2))\n");
    ASSERT_TRUE(reader.wait_for("ready-42"));
    bash.session.terminate();
    EXPECT_TRUE(reader.wait_for_end());
    // Bash closes its terminal just before it exits. Once it has, it is still there to be
    // collected, so its ID cannot have been reused.
    siginfo_t info{};
    for (int attempt = 0; attempt < 100 && info.si_pid == 0; ++attempt)
    {
        ASSERT_EQ(::waitid(P_PID, static_cast<id_t>(bash.session.pid()), &info, WEXITED | WNOHANG | WNOWAIT), 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_EQ(info.si_pid, bash.session.pid());
}

TEST(ShellSession, TerminateKillsABashThatIgnoresHangups)
{
    Started bash = start_bash();
    OutputReader reader(bash.session.master());
    write_all(bash.session.master(), "trap '' HUP; echo trapped-$((40+2))\n");
    ASSERT_TRUE(reader.wait_for("trapped-42"));
    bash.session.terminate();
    EXPECT_TRUE(reader.wait_for_end());
}

TEST(ShellSession, DestroyingCollectsBash)
{
    pid_t pid = -1;
    {
        Started bash = start_bash();
        pid = bash.session.pid();
    }
    // Collected: no zombie is left, so the ID is no longer this process's child.
    EXPECT_EQ(::waitpid(pid, nullptr, WNOHANG), -1);
    EXPECT_EQ(errno, ECHILD);
}

TEST(ShellSession, AMissingProgramIsReported)
{
    SessionDir dir = SessionDir::create().value();
    ben::shell::ChildCommand command = bash_in(make_home(dir, std::nullopt));
    command.program = (dir.path() / "absent").string();
    const auto session = ShellSession::spawn(kSize, command);
    ASSERT_FALSE(session.has_value());
    EXPECT_TRUE(session.error().starts_with("Unable to spawn")) << session.error();
}

} // namespace
