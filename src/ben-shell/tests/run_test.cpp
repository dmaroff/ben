// `run` end to end: Ben runs in a child process whose terminal is a PTY the test controls,
// as a terminal emulator would. The child gets a home directory and a temporary directory of
// its own, so nothing outside the test's directory is read or written.

#include "ben/shell/run.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "file_descriptor.hpp"
#include "session_dir.hpp"
#include "shell_test_support.hpp"

namespace
{

using namespace ben::shell;
using namespace std::chrono_literals;
using ben::shell::testing::OutputReader;
using ben::shell::testing::read_file;
using ben::shell::testing::write_all;
namespace fs = std::filesystem;

ChatSettings settings()
{
    return ChatSettings{
        .provider = ChatProvider::Local,
        .model = "claude-haiku-5-5",
        .api_key = ben::ai::ApiKey::create("sk-ant-test-key").value(),
    };
}

// Ben, started with `run` in a child process on a PTY. The test holds the PTY's master, as
// the terminal emulator, and a copy of its other side, to check the terminal's settings.
// The provider is the local stand-in, so nothing is ever sent.
// The local flags a restore puts back. On macOS the kernel sets `PENDIN`, a state flag ("retype
// pending input"), whenever a terminal goes back to canonical mode, whatever was saved; every
// other flag must be as it was.
tcflag_t local_flags(const termios& settings)
{
#if defined(__APPLE__)
    return settings.c_lflag & ~static_cast<tcflag_t>(PENDIN);
#else
    return settings.c_lflag;
#endif
}

class RunningBen
{
public:
    // `path` replaces `PATH` in the child, if given. `run` gets `chat_settings` and `editing`.
    explicit RunningBen(
        const std::optional<std::string>& path = std::nullopt,
        const ChatSettings& chat_settings = settings(),
        const ModelEditing& editing = {})
        : dir_(SessionDir::create().value()), home_(dir_.path() / "home"), temporary_(dir_.path() / "tmp")
    {
        fs::create_directory(home_);
        fs::create_directory(temporary_);
        int master = -1;
        int slave = -1;
        winsize size{.ws_row = 24, .ws_col = 80, .ws_xpixel = 0, .ws_ypixel = 0};
        EXPECT_EQ(::openpty(&master, &slave, nullptr, nullptr, &size), 0);
        master_ = FileDescriptor(master);
        slave_ = FileDescriptor(slave);
        EXPECT_EQ(::tcgetattr(slave, &original_), 0);

        std::fflush(nullptr);
        pid_ = ::fork();
        if (pid_ == 0)
        {
            // The child: the PTY becomes its controlling terminal and standard streams.
            ::setsid();
            ::ioctl(slave, TIOCSCTTY, 0);
            ::dup2(slave, STDIN_FILENO);
            ::dup2(slave, STDOUT_FILENO);
            ::dup2(slave, STDERR_FILENO);
            ::close(master);
            ::close(slave);
            ::setenv("HOME", home_.c_str(), 1);
            ::setenv("TMPDIR", temporary_.c_str(), 1);
            if (path)
            {
                ::setenv("PATH", path->c_str(), 1);
            }
            const std::expected<void, std::string> result = run(chat_settings, editing);
            if (!result)
            {
                std::fprintf(stderr, "ben: %s\n", result.error().c_str());
                std::fflush(stderr);
                ::_exit(1);
            }
            ::_exit(0);
        }
        ::fcntl(master_.get(), F_SETFL, O_NONBLOCK);
        reader_.emplace(master_.get());
    }

    RunningBen(const RunningBen&) = delete;
    RunningBen& operator=(const RunningBen&) = delete;

    ~RunningBen()
    {
        if (pid_ > 0 && !status_)
        {
            ::kill(pid_, SIGKILL);
            ::waitpid(pid_, nullptr, 0);
        }
    }

    bool wait_for(std::string_view text, std::chrono::milliseconds limit = ben::shell::testing::kWaitLimit)
    {
        return reader_->wait_for(text, limit);
    }

    void type(std::string_view text)
    {
        write_all(master_.get(), text);
    }

    // Waits for Ben to exit, reading its output meanwhile, and returns its exit status.
    std::optional<int> wait_for_exit(std::chrono::milliseconds limit = ben::shell::testing::kWaitLimit)
    {
        const auto deadline = std::chrono::steady_clock::now() + limit;
        while (!status_ && std::chrono::steady_clock::now() < deadline)
        {
            reader_->collect_for(20ms);
            int status = 0;
            if (::waitpid(pid_, &status, WNOHANG) == pid_)
            {
                status_ = status;
            }
        }
        reader_->collect_for(50ms);
        if (!status_ || !WIFEXITED(*status_))
        {
            return std::nullopt;
        }
        return WEXITSTATUS(*status_);
    }

    // Whether the terminal's settings are as they were before Ben started.
    [[nodiscard]] bool terminal_restored() const
    {
        // On macOS the kernel revokes the terminal's slave side when Ben, its session leader,
        // exits, so this copy of it no longer answers; the master side reports the same
        // settings.
#if defined(__APPLE__)
        const int terminal = master_.get();
#else
        const int terminal = slave_.get();
#endif
        termios now{};
        if (::tcgetattr(terminal, &now) != 0)
        {
            return false;
        }
        return now.c_iflag == original_.c_iflag && now.c_oflag == original_.c_oflag &&
               local_flags(now) == local_flags(original_) && now.c_cflag == original_.c_cflag;
    }

    // Whether Ben left anything in its temporary directory, such as a session directory.
    [[nodiscard]] bool left_temporary_files() const
    {
        return !fs::is_empty(temporary_);
    }

    void resize(unsigned short rows, unsigned short columns) const
    {
        const winsize size{.ws_row = rows, .ws_col = columns, .ws_xpixel = 0, .ws_ypixel = 0};
        ::ioctl(master_.get(), TIOCSWINSZ, &size);
    }

    [[nodiscard]] pid_t pid() const
    {
        return pid_;
    }
    [[nodiscard]] const std::string& output() const
    {
        return reader_->output();
    }
    [[nodiscard]] const fs::path& temporary() const
    {
        return temporary_;
    }
    [[nodiscard]] const fs::path& home() const
    {
        return home_;
    }

private:
    SessionDir dir_;
    fs::path home_;
    fs::path temporary_;
    FileDescriptor master_;
    FileDescriptor slave_;
    termios original_{};
    pid_t pid_ = -1;
    std::optional<int> status_;
    // Created once the PTY is open.
    std::optional<OutputReader> reader_;
};

// What a terminal would show of `output`: escape sequences removed, a carriage return moving back to the start
// of the line so that what follows overwrites it, one string per line, and no empty line at the end.
std::vector<std::string> visible_lines(const std::string& output)
{
    std::vector<std::string> lines{""};
    std::size_t column = 0;
    for (std::size_t at = 0; at < output.size(); ++at)
    {
        const char byte = output[at];
        if (byte == '\x1b')
        {
            // `ESC [` then parameters, then a final letter or `~`; or `ESC` and one more character.
            if (at + 1 < output.size() && output[at + 1] == '[')
            {
                at += 2;
                while (at < output.size() && !std::isalpha(static_cast<unsigned char>(output[at])) && output[at] != '~')
                {
                    ++at;
                }
            }
            else
            {
                ++at;
            }
        }
        else if (byte == '\r')
        {
            column = 0;
        }
        else if (byte == '\n')
        {
            lines.emplace_back();
            column = 0;
        }
        else
        {
            std::string& line = lines.back();
            if (column < line.size())
            {
                line[column] = byte;
            }
            else
            {
                line += byte;
            }
            ++column;
        }
    }
    while (!lines.empty() && lines.back().empty())
    {
        lines.pop_back();
    }
    return lines;
}

// Whether a line of its own says only `exit`, as bash prints it when the shell ends.
bool shows_bash_exit_line(const std::string& output)
{
    const std::vector<std::string> lines = visible_lines(output);
    return std::ranges::find(lines, std::string("exit")) != lines.end();
}

TEST(Run, BashRunsInsideBenAndExitingRestoresTheTerminal)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    EXPECT_FALSE(ben.terminal_restored()) << "the terminal is in raw mode while Ben runs";
    EXPECT_TRUE(ben.left_temporary_files()) << "the session directory exists while Ben runs";

    ben.type("echo hello-$((40+2))\r");
    ASSERT_TRUE(ben.wait_for("hello-42")) << ben.output();

    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
    // Bash's own `exit` line is not shown, and the message follows the typed command on the next line.
    const std::vector<std::string> lines = visible_lines(ben.output());
    ASSERT_GE(lines.size(), 2U) << ben.output();
    EXPECT_TRUE(lines[lines.size() - 2].ends_with("$ exit")) << ben.output();
    EXPECT_EQ(lines.back(), "Exiting Ben...") << ben.output();
    EXPECT_TRUE(ben.terminal_restored());
    EXPECT_FALSE(ben.left_temporary_files()) << "the session directory is removed";
}

// Bash itself prints `exit` when an interactive shell ends, after the line the user typed (or after Ctrl+D). Ben
// does not show that line: the typed command stays, and only Ben's own message follows it.
TEST(Run, ExitShowsOnlyTheTypedCommandAndBensMessage)
{
    for (const std::string_view command : {"exit\r", "exit 3\r", "  exit  \r"})
    {
        RunningBen ben;
        ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
        ben.type(command);
        EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
        EXPECT_FALSE(shows_bash_exit_line(ben.output())) << command << ": " << ben.output();
        const std::vector<std::string> lines = visible_lines(ben.output());
        ASSERT_GE(lines.size(), 2U) << ben.output();
        EXPECT_TRUE(lines[lines.size() - 2].contains("$ ")) << ben.output();
        EXPECT_TRUE(lines[lines.size() - 2].contains("exit")) << "the user's own entry stays: " << ben.output();
        EXPECT_EQ(lines.back(), "Exiting Ben...") << ben.output();
        EXPECT_TRUE(ben.terminal_restored());
        EXPECT_FALSE(ben.left_temporary_files());
    }
}

TEST(Run, ExitAfterAnotherCommandKeepsThatCommandsOutput)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type("echo kept-$((40+2)); exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
    const std::vector<std::string> lines = visible_lines(ben.output());
    EXPECT_NE(std::ranges::find(lines, std::string("kept-42")), lines.end()) << ben.output();
    EXPECT_FALSE(shows_bash_exit_line(ben.output())) << ben.output();
    EXPECT_EQ(lines.back(), "Exiting Ben...") << ben.output();
}

TEST(Run, CtrlDEndsTheSessionWithoutBashsExitLine)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type("\x04");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
    EXPECT_FALSE(shows_bash_exit_line(ben.output())) << ben.output();
    const std::vector<std::string> lines = visible_lines(ben.output());
    EXPECT_EQ(lines.back(), "Exiting Ben...") << ben.output();
    EXPECT_TRUE(ben.terminal_restored());
    EXPECT_FALSE(ben.left_temporary_files());
}

TEST(Run, ACommandThatPrintsExitIsShownAndTheSessionGoesOn)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type("echo exit\r");
    // Bash's output, not its own message: the shell does not end, so it is shown.
    ASSERT_TRUE(ben.wait_for("\rexit\r\n")) << ben.output();
    ben.type("echo still-here-$((40+2))\r");
    ASSERT_TRUE(ben.wait_for("still-here-42\r\n")) << ben.output();
    EXPECT_TRUE(shows_bash_exit_line(ben.output())) << ben.output();
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
}

TEST(Run, ALineOfExitThatIsFollowedByMoreOutputIsNotHeldBackForLong)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    // The line is shown within a moment, well before the command ends: the shell is not ending.
    ben.type("echo exit; sleep 3\r");
    EXPECT_TRUE(ben.wait_for("\rexit\r\n", 1500ms)) << ben.output();
    ben.type("\x03");
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
}

TEST(Run, ExitRefusedBecauseOfAStoppedJobShowsBashsLineAndTheWarning)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    // `exit` with a stopped job: bash prints `exit`, then warns and stays, so its line is real output to show.
    ben.type("sleep 300 & kill -STOP $!\r");
    ASSERT_TRUE(ben.wait_for("Stopped")) << ben.output();
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    const std::size_t before = ben.output().size();
    ben.type("exit\r");
    ASSERT_TRUE(ben.wait_for("There are stopped jobs.")) << ben.output();
    EXPECT_TRUE(shows_bash_exit_line(ben.output().substr(before))) << ben.output().substr(before);
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
}

TEST(Run, TheMessageStartsOnANewLineAfterAnUnfinishedLine)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    // Bash's last output is a prompt, not a line ending, when a shutdown signal stops it.
    // Quoted in two parts, so the echoed command does not match the prompt.
    ben.type("PS1='last''-prompt> '\r");
    ASSERT_TRUE(ben.wait_for("last-prompt> ")) << ben.output();
    ::kill(ben.pid(), SIGTERM);
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
    // Bash's last output did not end a line, so Ben ends it before its message.
    const std::size_t message = ben.output().find("\r\nExiting Ben...\r\n");
    ASSERT_NE(message, std::string::npos) << ben.output();
    ASSERT_GT(message, 0u);
    EXPECT_NE(ben.output()[message - 1], '\n') << ben.output();
}

TEST(Run, ShutdownSignalsStopBashAndRestoreTheTerminal)
{
    for (const int signal : {SIGTERM, SIGHUP})
    {
        RunningBen ben;
        ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
        ::kill(ben.pid(), signal);
        EXPECT_EQ(ben.wait_for_exit(), 0) << "signal " << signal << ": " << ben.output();
        EXPECT_NE(ben.output().find("Exiting Ben..."), std::string::npos) << ben.output();
        EXPECT_TRUE(ben.terminal_restored()) << "signal " << signal;
        EXPECT_FALSE(ben.left_temporary_files()) << "signal " << signal;
    }
}

TEST(Run, CtrlCReachesTheCommandNotBen)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type("sleep 30; echo slept-$((40+2))\r");
    std::this_thread::sleep_for(300ms);
    ben.type("\x03");
    ben.type("echo after-$((40+2))\r");
    ASSERT_TRUE(ben.wait_for("after-42")) << ben.output();
    EXPECT_EQ(ben.output().find("slept-42"), std::string::npos) << "Ctrl+C interrupted the command";
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
}

TEST(Run, BashFollowsTheTerminalsSize)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type("stty size\r");
    ASSERT_TRUE(ben.wait_for("24 80")) << ben.output();
    // Resizing the terminal sends Ben SIGWINCH, and Ben resizes bash's terminal.
    ben.resize(30, 100);
    std::this_thread::sleep_for(200ms);
    ben.type("stty size\r");
    EXPECT_TRUE(ben.wait_for("30 100")) << ben.output();
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
}

TEST(Run, BashStartsInTheDirectoryBenWasStartedIn)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type("pwd\r");
    EXPECT_TRUE(ben.wait_for(fs::current_path().string() + "\r\n")) << ben.output();
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0);
}

TEST(Run, BashDoesNotInheritBensSettingsOrTheToken)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type(
        "env | grep -c -E "
        "'^(BEN_SESSION_TOKEN_FILE|BEN_COMMAND_FIFO|BEN_AI_SHORTCUT|BEN_HINT_SGR|__ben_|"
        "BASH_FUNC___ben_)'; echo checked-$((40+2))\r");
    ASSERT_TRUE(ben.wait_for("checked-42")) << ben.output();
    EXPECT_NE(ben.output().find("\r0\r\nchecked-42"), std::string::npos) << ben.output();
    EXPECT_EQ(ben.output().find("sk-ant-test-key"), std::string::npos);
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0);
}

TEST(Run, BashAndItsProgramsAreMarkedAndSeparateSessionsRunTogether)
{
    // Two sessions at once, as in two terminals: neither stops the other from starting.
    RunningBen first;
    RunningBen second;
    for (RunningBen* ben : {&first, &second})
    {
        ASSERT_TRUE(ben->wait_for("$ ")) << ben->output();
        // Bash and a program it starts both see the marker (SH-12). The echoed command
        // matches neither pattern.
        ben->type(
            "printf 'marker[%s]\\n' \"$__BEN_SHELL_ACTIVE_SESSION__\"; "
            "bash -c 'echo child-$__BEN_SHELL_ACTIVE_SESSION__-$((40+2))'\r");
        EXPECT_TRUE(ben->wait_for("marker[1]\r\n")) << ben->output();
        EXPECT_TRUE(ben->wait_for("child-1-42\r\n")) << ben->output();
    }
    for (RunningBen* ben : {&first, &second})
    {
        ben->type("exit\r");
        EXPECT_EQ(ben->wait_for_exit(), 0) << ben->output();
    }
}

TEST(Run, WithoutBashNothingStartsAndTheTerminalIsUntouched)
{
    RunningBen ben(std::string("/nonexistent"));
    EXPECT_EQ(ben.wait_for_exit(), 1) << ben.output();
    EXPECT_NE(ben.output().find("ben: "), std::string::npos) << ben.output();
    EXPECT_TRUE(ben.terminal_restored());
    EXPECT_FALSE(ben.left_temporary_files()) << "no session directory was created";
}

constexpr std::string_view kEnterScreen = "\x1b[?1049h";
constexpr std::string_view kLeaveScreen = "\x1b[?1049l";

TEST(Run, TheDefaultShortcutPlacesTheLocalStandInsCommandWithoutRunningIt)
{
    // Ctrl+], the default, even with the old switch for the Chat preview set: it opens no Chat.
    ::setenv("BEN_CHAT_PREVIEW", "1", 1);
    RunningBen ben;
    ::unsetenv("BEN_CHAT_PREVIEW");
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type("list files");
    ASSERT_TRUE(ben.wait_for("list files")) << ben.output();
    ben.type("\x1d");
    ASSERT_TRUE(ben.wait_for("Thinking, please wait...")) << ben.output();
    // The local stand-in's first command replaces the question, and nothing runs.
    ASSERT_TRUE(ben.wait_for("ls -la")) << ben.output();
    EXPECT_EQ(ben.output().find(kEnterScreen), std::string::npos) << "no Chat screen";
    EXPECT_EQ(ben.output().find("Ben Chat"), std::string::npos);
    EXPECT_EQ(ben.output().find("total "), std::string::npos) << "ls never ran";
    // Ctrl+] again puts the question back at once, with no second request: `echo "restored:"`
    // in front of it, with Ctrl+A, shows the line bash holds. The quotes keep the echoed line
    // from matching. First the placed command finishes appearing.
    std::this_thread::sleep_for(800ms);
    // The thinking line is drawn again after each redraw while a request is pending: the last
    // time it was.
    const std::size_t thinking = ben.output().rfind("Thinking, please wait...");
    ben.type("\x1d");
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(ben.output().find("Thinking, please wait...", thinking + 1), std::string::npos) << "no request";
    ben.type(
        "\x01"
        "echo \"restored:\"\r");
    ASSERT_TRUE(ben.wait_for("restored:list files\r\n")) << ben.output();
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
    EXPECT_TRUE(ben.terminal_restored());
}

TEST(Run, WithAnotherShortcutCtrlRightBracketIsBashs)
{
    ChatSettings f5 = settings();
    f5.ai_shortcut = AiShortcut::F5;
    RunningBen ben(std::nullopt, f5);
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    // Readline's own binding for the key searches for the next character typed.
    ben.type("\x1dq");
    ben.type("echo done-$((40+2))\r");
    ASSERT_TRUE(ben.wait_for("done-42")) << ben.output();
    EXPECT_EQ(ben.output().find("Thinking"), std::string::npos) << "no request";
    EXPECT_EQ(ben.output().find(kEnterScreen), std::string::npos) << "no Chat screen";
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
}

TEST(Run, AShutdownSignalWhileARequestIsPendingRestoresTheTerminal)
{
    for (const int signal : {SIGTERM, SIGHUP})
    {
        RunningBen ben;
        ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
        ben.type("list files\x1d");
        ASSERT_TRUE(ben.wait_for("Thinking, please wait...")) << ben.output();

        // The local stand-in is still in its one-second pause.
        const auto signalled = std::chrono::steady_clock::now();
        ::kill(ben.pid(), signal);
        EXPECT_EQ(ben.wait_for_exit(), 0) << "signal " << signal << ": " << ben.output();
        EXPECT_LT(std::chrono::steady_clock::now() - signalled, 3s) << "signal " << signal;
        EXPECT_NE(ben.output().find("Exiting Ben..."), std::string::npos) << "signal " << signal;
        EXPECT_TRUE(ben.terminal_restored()) << "signal " << signal;
        EXPECT_FALSE(ben.left_temporary_files()) << "signal " << signal;
    }
}

// Settings for Anthropic, with a fake model list: nothing is ever sent.
ChatSettings anthropic_settings()
{
    ChatSettings anthropic = settings();
    anthropic.provider = ChatProvider::Anthropic;
    anthropic.model = "claude-sonnet-5-5";
    return anthropic;
}

// The file the fake `save` writes the chosen model to, in Ben's home directory.
constexpr std::string_view kSavedFile = "saved-model";

// Stands in for the `ben` program: three models, and a save that writes the model to
// `kSavedFile` in `HOME`, or fails when `fail` is set. Called in Ben's child process.
ModelEditing fake_editing(bool fail = false)
{
    return ModelEditing{
        .list = [](const ben::ai::ApiKey&, std::stop_token) -> std::expected<ModelOptions, std::string>
        {
            return ModelOptions{
                .options =
                    {
                        {.id = "claude-opus-5-5", .label = "Claude Opus 5.5"},
                        {.id = "claude-sonnet-5-5", .label = "Claude Sonnet 5.5"},
                        {.id = "claude-haiku-5-5", .label = "Claude Haiku 5.5"},
                    },
                .default_index = 2,
            };
        },
        .save = [fail](const std::string& model) -> std::expected<void, std::string>
        {
            if (fail)
            {
                return std::unexpected("Permission denied (os error 13)");
            }
            std::ofstream(fs::path(std::getenv("HOME")) / kSavedFile) << model;
            return {};
        },
    };
}

// Types a line with the cursor three characters from its end, so a test can check both
// the line and the cursor: typing `p` there and Enter prints `pxyz`.
void type_line_with_cursor_inside(RunningBen& ben)
{
    ben.type("echo xyz");
    ben.type("\x1b[D\x1b[D\x1b[D");
}

// Finishes the line typed by `type_line_with_cursor_inside`, checks it ran as typed, and
// waits for the next prompt, so that keys typed next reach it rather than the command.
void expect_line_kept(RunningBen& ben)
{
    ben.type("p\r");
    // The command prints `pxyz` at the start of a line, not after the typed `p`. Readline
    // then turns bracketed paste back on for the next prompt.
    EXPECT_TRUE(ben.wait_for("\rpxyz\r\n\x1b[?2004h")) << ben.output();
}

// Waits a little longer than a lone Esc takes to be read as Esc.
void press_esc(RunningBen& ben)
{
    ben.type("\x1b");
    std::this_thread::sleep_for(300ms);
}

TEST(Run, AltMShowsTheModelAndEscReturnsToTheLineAndCursorAsTheyWere)
{
    RunningBen ben(std::nullopt, anthropic_settings(), fake_editing());
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    type_line_with_cursor_inside(ben);
    ben.type("\x1bm");
    ASSERT_TRUE(ben.wait_for("Model:    claude-sonnet-5-5")) << ben.output();
    EXPECT_TRUE(ben.wait_for("Provider: Anthropic")) << ben.output();
    EXPECT_TRUE(ben.wait_for("E: Edit     Esc: Close")) << ben.output();
    EXPECT_EQ(ben.output().find("Claude Opus 5.5"), std::string::npos) << "no list before E";
    // A box of 42 by 8 centred on 80 by 24, its border faint.
    EXPECT_TRUE(ben.wait_for("\x1b[9;20H\x1b[2m\u250c")) << ben.output();
    // Centred again when the terminal is resized.
    ben.resize(30, 100);
    EXPECT_TRUE(ben.wait_for("\x1b[12;30H\x1b[2m\u250c")) << ben.output();
    press_esc(ben);
    // The cursor, hidden while the box is shown, comes back with the shell's screen.
    EXPECT_TRUE(ben.wait_for("\x1b[?25h\x1b[?1049l")) << ben.output();
    expect_line_kept(ben);
    EXPECT_FALSE(fs::exists(ben.home() / kSavedFile));
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0);
}

TEST(Run, EThenEscCancelsWithNothingSaved)
{
    RunningBen ben(std::nullopt, anthropic_settings(), fake_editing());
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    type_line_with_cursor_inside(ben);
    ben.type("\x1bm");
    ASSERT_TRUE(ben.wait_for("E: Edit")) << ben.output();
    ben.type("e");
    ASSERT_TRUE(ben.wait_for("Claude Haiku 5.5")) << ben.output();
    // The current model is highlighted.
    EXPECT_TRUE(ben.wait_for("\x1b[7m> Claude Sonnet 5.5")) << ben.output();
    ben.type("\x1b[B");
    press_esc(ben);
    expect_line_kept(ben);
    EXPECT_FALSE(fs::exists(ben.home() / kSavedFile));
    // The dialog still shows the model it had.
    const std::size_t before = ben.output().size();
    ben.type("\x1bm");
    EXPECT_TRUE(ben.wait_for("Model:    claude-sonnet-5-5")) << ben.output().substr(before);
    press_esc(ben);
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output().substr(before);
}

TEST(Run, EnterSavesTheHighlightedModelAndReturnsStraightToBash)
{
    RunningBen ben(std::nullopt, anthropic_settings(), fake_editing());
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    type_line_with_cursor_inside(ben);
    ben.type("\x1bm");
    ASSERT_TRUE(ben.wait_for("E: Edit")) << ben.output();
    ben.type("e");
    ASSERT_TRUE(ben.wait_for("Claude Haiku 5.5")) << ben.output();
    ben.type("\x1b[B\r");
    // Keys that come in the same read as Enter are dropped, so wait for the dialog to close.
    ASSERT_TRUE(ben.wait_for("\x1b[?1049l")) << ben.output();
    expect_line_kept(ben);
    EXPECT_EQ(read_file(ben.home() / kSavedFile), "claude-haiku-5-5");
    EXPECT_EQ(ben.output().find("Now using"), std::string::npos)
        << "no toast: part of the line was on the cursor's right, perhaps on the row below";
    // The session now uses it.
    const std::size_t before = ben.output().size();
    ben.type("\x1bm");
    EXPECT_TRUE(ben.wait_for("Model:    claude-haiku-5-5")) << ben.output().substr(before);
    press_esc(ben);
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output().substr(before);
}

// How the toast ends its drawing, after the model's name: the colour back to the default, and
// the cursor restored.
constexpr std::string_view kToastEnd = "claude-haiku-5-5\x1b[39m\0338";
// How the toast is removed: from the row below the cursor to the end of the screen.
constexpr std::string_view kToastRemoved = "\033D\033M\0337\033D\r\033[J\0338";

TEST(Run, AChosenModelIsConfirmedBelowThePromptUntilBashDisplaysMore)
{
    RunningBen ben(std::nullopt, anthropic_settings(), fake_editing());
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    ben.type("echo xyz");
    ASSERT_TRUE(ben.wait_for("echo xyz")) << ben.output();
    ben.type("\x1bm");
    ASSERT_TRUE(ben.wait_for("E: Edit")) << ben.output();
    ben.type("e");
    ASSERT_TRUE(ben.wait_for("Claude Haiku 5.5")) << ben.output();
    ben.type("\x1b[B\r");
    ASSERT_TRUE(ben.wait_for(kToastEnd)) << ben.output();
    const std::size_t left = ben.output().rfind(kLeaveScreen);
    const std::size_t toast = ben.output().find("  Now using Anthropic", left);
    EXPECT_LT(left, toast) << "below the prompt, back on the shell's screen";

    // Typed at once: the echo removes the toast first, and the line and cursor are as they
    // were.
    ben.type("p\r");
    EXPECT_TRUE(ben.wait_for("xyzp\r\n")) << ben.output();
    const std::size_t removed = ben.output().find(kToastRemoved, toast);
    ASSERT_NE(removed, std::string::npos) << ben.output();
    EXPECT_EQ(ben.output().substr(removed + kToastRemoved.size(), 1), "p") << "removed before the echo";
    EXPECT_EQ(ben.output().find(kToastRemoved, removed + 1), std::string::npos) << "removed once";
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output().substr(left);
}

TEST(Run, AFailedSaveShowsWhyAndKeepsThePreviousModel)
{
    RunningBen ben(std::nullopt, anthropic_settings(), fake_editing(true));
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    type_line_with_cursor_inside(ben);
    ben.type("\x1bm");
    ASSERT_TRUE(ben.wait_for("E: Edit")) << ben.output();
    ben.type("e");
    ASSERT_TRUE(ben.wait_for("Claude Haiku 5.5")) << ben.output();
    ben.type("\x1b[A\r");
    EXPECT_TRUE(ben.wait_for("The model could not be saved: Permission denied (os error 13)")) << ben.output();
    press_esc(ben);
    expect_line_kept(ben);
    const std::size_t before = ben.output().size();
    ben.type("\x1bm");
    EXPECT_TRUE(ben.wait_for("Model:    claude-sonnet-5-5")) << ben.output().substr(before);
    press_esc(ben);
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output().substr(before);
}

TEST(Run, AltMWhileAProgramRunsIsTheProgramsAndTheLocalStandInHasNoList)
{
    RunningBen ben;
    ASSERT_TRUE(ben.wait_for("$ ")) << ben.output();
    // `cat` echoes what it reads, so Alt+M reaches it as `ESC m`.
    ben.type("cat -v\r");
    std::this_thread::sleep_for(300ms);
    ben.type("\x1bm\r");
    EXPECT_TRUE(ben.wait_for("^[m\r\n^[m\r\n")) << ben.output();
    EXPECT_EQ(ben.output().find("AI Model"), std::string::npos) << ben.output();
    ben.type("\x04");
    // At the prompt, the local stand-in has no models to list.
    std::this_thread::sleep_for(300ms);
    ben.type("\x1bm");
    ASSERT_TRUE(ben.wait_for("Provider: Local stand-in (testing)")) << ben.output();
    ben.type("e");
    EXPECT_TRUE(ben.wait_for("The local stand-in has no models to choose from.")) << ben.output();
    press_esc(ben);
    ben.type("exit\r");
    EXPECT_EQ(ben.wait_for_exit(), 0) << ben.output();
}

} // namespace
