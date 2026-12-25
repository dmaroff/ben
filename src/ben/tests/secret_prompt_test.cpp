#include "secret_prompt.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <poll.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <format>
#include <string>
#include <thread>
#include <vector>

namespace
{

using namespace ben::app;
using namespace std::chrono_literals;

constexpr std::string_view kPrompt = "API key (input is hidden): ";
constexpr std::chrono::seconds kTimeout{10};
// What a finished prompt shows: the prompt, then the "\r\n" written after it, which the
// terminal's output processing (ONLCR) turns into "\r\r\n".
const std::string kShown = std::string(kPrompt) + "\r\r\n";

std::pair<std::string, Step> typed(std::string_view bytes)
{
    std::string entry;
    for (char byte : bytes)
    {
        const Step step = feed(entry, static_cast<unsigned char>(byte));
        if (step != Step::More)
        {
            return {entry, step};
        }
    }
    return {entry, Step::More};
}

TEST(SecretPrompt, KeysEditFinishOrCancelTheEntry)
{
    // Backspace, a space, a tab, an escape and a non-ASCII byte: only the key remains.
    EXPECT_EQ(typed("sk-ant-x\x7fy z\t\x1b\xc3\r"), std::pair(std::string("sk-ant-yz"), Step::Done));
    EXPECT_EQ(typed("wrong\x15right\n"), std::pair(std::string("right"), Step::Done));
    EXPECT_EQ(typed("sk-ant\x03more\r").second, Step::Cancel);
    EXPECT_EQ(typed("sk-ant\x04").second, Step::Cancel);
    EXPECT_EQ(typed("\r"), std::pair(std::string(), Step::Done));
}

TEST(SecretPrompt, IgnoresCharactersBeyondTheLongestKey)
{
    std::string entry;
    for (std::size_t count = 0; count < kMaxKeyBytes + 10; ++count)
    {
        EXPECT_EQ(feed(entry, 'a'), Step::More);
    }
    EXPECT_EQ(entry.size(), kMaxKeyBytes);
    // Backspace still works at the limit, and Ctrl+H is Backspace too.
    EXPECT_EQ(feed(entry, 0x08), Step::More);
    EXPECT_EQ(entry.size(), kMaxKeyBytes - 1);
    std::string empty;
    EXPECT_EQ(feed(empty, 0x7F), Step::More);
    EXPECT_TRUE(empty.empty());
}

// The prompt on a real terminal: the child runs `read_hidden` with a pseudo-terminal as
// its controlling terminal, and the test types into the other end.

std::string hex(std::string_view bytes)
{
    std::string text;
    for (unsigned char byte : bytes)
    {
        text += std::format("{:02x}", byte);
    }
    return text;
}

std::string unhex(std::string_view text)
{
    std::string bytes;
    for (std::size_t index = 0; index + 1 < text.size(); index += 2)
    {
        bytes += static_cast<char>(std::stoi(std::string(text.substr(index, 2)), nullptr, 16));
    }
    return bytes;
}

// What the child saw.
struct Report
{
    // "entered", "cancelled", "signalled" or "error".
    std::string kind;
    // The text entered, or the error message.
    std::string text;
    int signal = 0;
    // Whether the terminal's settings were the same afterwards as before the prompt.
    bool terminal_restored = false;
    // Whether each cancelling signal had the same handler afterwards as before.
    bool handlers_restored = false;
};

struct ChildOptions
{
    // Waits before prompting, so input can be typed ahead of the prompt.
    bool wait_first = false;
    // Handles SIGUSR1 without SA_RESTART, so it interrupts the prompt's reads.
    bool handle_usr1 = false;
    // Installs handlers of its own for SIGTERM, SIGHUP and SIGINT first.
    bool own_handlers = false;
};

extern "C" void ignore_signal(int /*signal*/)
{
}

constexpr std::array kCancelSignals = {SIGTERM, SIGHUP, SIGINT};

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

bool same_settings(const termios& before, const termios& after)
{
    return local_flags(before) == local_flags(after) && before.c_iflag == after.c_iflag &&
           before.c_oflag == after.c_oflag && before.c_cc[VMIN] == after.c_cc[VMIN] &&
           before.c_cc[VTIME] == after.c_cc[VTIME];
}

// Runs in the child: prompts, then writes a report line to `report`, and exits.
[[noreturn]] void run_child(int report, ChildOptions options)
{
    if (options.handle_usr1)
    {
        struct sigaction action{};
        action.sa_handler = ignore_signal;
        sigemptyset(&action.sa_mask);
        ::sigaction(SIGUSR1, &action, nullptr);
    }
    if (options.own_handlers)
    {
        for (int signal : kCancelSignals)
        {
            struct sigaction action{};
            action.sa_handler = ignore_signal;
            sigemptyset(&action.sa_mask);
            ::sigaction(signal, &action, nullptr);
        }
    }
    if (options.wait_first)
    {
        std::this_thread::sleep_for(300ms);
    }
    termios before{};
    ::tcgetattr(STDIN_FILENO, &before);
    std::vector<struct sigaction> handlers_before(kCancelSignals.size());
    for (std::size_t index = 0; index < kCancelSignals.size(); ++index)
    {
        ::sigaction(kCancelSignals[index], nullptr, &handlers_before[index]);
    }

    const std::expected<Outcome, std::string> outcome = read_hidden(kPrompt);

    termios after{};
    // After a hangup the terminal is gone, so there is nothing to compare.
    const bool terminal_restored = ::tcgetattr(STDIN_FILENO, &after) == 0 && same_settings(before, after);
    bool handlers_restored = true;
    for (std::size_t index = 0; index < kCancelSignals.size(); ++index)
    {
        struct sigaction now{};
        ::sigaction(kCancelSignals[index], nullptr, &now);
        handlers_restored = handlers_restored && now.sa_handler == handlers_before[index].sa_handler;
    }
    std::string kind = "error";
    std::string text;
    int signal = 0;
    if (!outcome)
    {
        text = outcome.error();
    }
    else if (const auto* entered = std::get_if<outcome::Entered>(&*outcome))
    {
        kind = "entered";
        text = entered->text;
    }
    else if (const auto* signalled = std::get_if<outcome::Signalled>(&*outcome))
    {
        kind = "signalled";
        signal = signalled->signal;
    }
    else
    {
        kind = "cancelled";
    }
    const std::string line =
        std::format("{} {} {} {} {}\n", kind, signal, terminal_restored ? 1 : 0, handlers_restored ? 1 : 0, hex(text));
    ::write(report, line.data(), line.size());
    ::_exit(0);
}

Report parse_report(const std::string& line)
{
    Report report;
    char kind[16] = {};
    char text[4096] = {};
    int terminal = 0;
    int handlers = 0;
    if (std::sscanf(line.c_str(), "%15s %d %d %d %4095s", kind, &report.signal, &terminal, &handlers, text) < 4)
    {
        ADD_FAILURE() << "unexpected report: " << line;
    }
    report.kind = kind;
    report.text = unhex(text);
    report.terminal_restored = terminal == 1;
    report.handlers_restored = handlers == 1;
    return report;
}

// One run of the prompt in a child process on a pseudo-terminal.
class PromptSession
{
public:
    explicit PromptSession(ChildOptions options = {})
    {
        int pipe_ends[2] = {-1, -1};
        EXPECT_EQ(::pipe2(pipe_ends, O_CLOEXEC), 0);
        winsize size{.ws_row = 24, .ws_col = 80, .ws_xpixel = 0, .ws_ypixel = 0};
        child_ = ::forkpty(&master_, nullptr, nullptr, &size);
        if (child_ == 0)
        {
            ::close(pipe_ends[0]);
            run_child(pipe_ends[1], options);
        }
        EXPECT_GT(child_, 0);
        ::close(pipe_ends[1]);
        report_ = pipe_ends[0];
    }
    PromptSession(const PromptSession&) = delete;
    PromptSession& operator=(const PromptSession&) = delete;

    ~PromptSession()
    {
        if (child_ > 0)
        {
            ::kill(child_, SIGKILL);
            ::waitpid(child_, nullptr, 0);
        }
        close_terminal();
        if (report_ >= 0)
        {
            ::close(report_);
        }
    }

    // Types `bytes` into the terminal.
    void type(std::string_view bytes) const
    {
        ASSERT_EQ(::write(master_, bytes.data(), bytes.size()), static_cast<ssize_t>(bytes.size()));
    }

    void send(int signal) const
    {
        ASSERT_EQ(::kill(child_, signal), 0);
    }

    // Holds the child still, so that it reads nothing until `resume`. Returns once it is stopped.
    void stop_child()
    {
        ASSERT_EQ(::kill(child_, SIGSTOP), 0);
        int status = 0;
        ASSERT_EQ(::waitpid(child_, &status, WUNTRACED), child_);
        ASSERT_TRUE(WIFSTOPPED(status));
    }

    void resume_child() const
    {
        ASSERT_EQ(::kill(child_, SIGCONT), 0);
    }

    // Waits until the terminal holds exactly `count` typed bytes that the child has not read. A
    // write to the terminal reaches its line discipline later, on a worker of the kernel; the
    // line discipline applies the echo setting when it processes a byte, not when it is written.
    // This count, read on the terminal's other end, is the observable fact that it has.
    void wait_for_unread(int count)
    {
        const auto deadline = std::chrono::steady_clock::now() + kTimeout;
        const int terminal = ::open(::ptsname(master_), O_RDWR | O_NOCTTY | O_CLOEXEC);
        ASSERT_GE(terminal, 0);
        int unread = -1;
        while (std::chrono::steady_clock::now() < deadline)
        {
            ASSERT_EQ(::ioctl(terminal, FIONREAD, &unread), 0);
            if (unread == count)
            {
                ::close(terminal);
                return;
            }
            read_output(1ms);
        }
        ::close(terminal);
        FAIL() << "the terminal held " << unread << " unread bytes, not " << count;
    }

    // Waits until the prompt is shown and echo is off, so input is hidden from here on and
    // the cancelling signals are handled.
    void wait_until_hidden()
    {
        const auto deadline = std::chrono::steady_clock::now() + kTimeout;
        const int terminal = ::open(::ptsname(master_), O_RDWR | O_NOCTTY | O_CLOEXEC);
        ASSERT_GE(terminal, 0);
        while (std::chrono::steady_clock::now() < deadline)
        {
            read_output(10ms);
            termios settings{};
            if (output_.find(kPrompt) != std::string::npos && ::tcgetattr(terminal, &settings) == 0 &&
                (settings.c_lflag & ECHO) == 0)
            {
                ::close(terminal);
                return;
            }
        }
        ::close(terminal);
        FAIL() << "the prompt did not hide input; output: " << testing::PrintToString(output_);
    }

    // Closes the terminal's other end: the child's terminal hangs up.
    void close_terminal()
    {
        if (master_ >= 0)
        {
            ::close(master_);
            master_ = -1;
        }
    }

    // Waits for the child's report and its exit, collecting what it wrote to the terminal.
    Report finish()
    {
        std::string line;
        const auto deadline = std::chrono::steady_clock::now() + kTimeout;
        while (std::chrono::steady_clock::now() < deadline)
        {
            read_output(10ms);
            pollfd wanted{.fd = report_, .events = POLLIN, .revents = 0};
            if (::poll(&wanted, 1, 10) > 0)
            {
                char buffer[4096];
                const ssize_t count = ::read(report_, buffer, sizeof buffer);
                if (count <= 0)
                {
                    break;
                }
                line.append(buffer, static_cast<std::size_t>(count));
            }
        }
        int status = 0;
        EXPECT_EQ(::waitpid(child_, &status, 0), child_);
        child_ = -1;
        EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "the child did not exit normally";
        read_output(10ms);
        return parse_report(line);
    }

    // Everything the prompt wrote to the terminal so far.
    [[nodiscard]] const std::string& output() const
    {
        return output_;
    }

private:
    void read_output(std::chrono::milliseconds wait)
    {
        if (master_ < 0)
        {
            return;
        }
        pollfd wanted{.fd = master_, .events = POLLIN, .revents = 0};
        while (::poll(&wanted, 1, static_cast<int>(wait.count())) > 0 && (wanted.revents & POLLIN) != 0)
        {
            char buffer[4096];
            const ssize_t count = ::read(master_, buffer, sizeof buffer);
            if (count <= 0)
            {
                return;
            }
            output_.append(buffer, static_cast<std::size_t>(count));
            wait = 0ms;
        }
    }

    pid_t child_ = -1;
    int master_ = -1;
    int report_ = -1;
    std::string output_;
};

TEST(SecretPromptTerminal, ReturnsTheKeyWithoutShowingItAndRestoresTheTerminal)
{
    PromptSession session;
    session.wait_until_hidden();
    // Edits and ignored bytes as in `KeysEditFinishOrCancelTheEntry`, then Enter.
    session.type("sk-ant-x\x7fy z\t\x1b\xc3secret-a7K2\r");
    const Report report = session.finish();

    EXPECT_EQ(report.kind, "entered");
    EXPECT_EQ(report.text, "sk-ant-yzsecret-a7K2");
    EXPECT_TRUE(report.terminal_restored);
    EXPECT_TRUE(report.handlers_restored);
    // Only the prompt and the line break after it: no character of the key was shown.
    EXPECT_EQ(session.output(), kShown);
}

TEST(SecretPromptTerminal, CtrlCAndCtrlDCancelAndRestoreTheTerminal)
{
    for (std::string_view keys : {"sk-ant\x03", "sk-ant\x04"})
    {
        PromptSession session;
        session.wait_until_hidden();
        session.type(keys);
        const Report report = session.finish();

        EXPECT_EQ(report.kind, "cancelled") << hex(keys);
        EXPECT_TRUE(report.terminal_restored);
        EXPECT_TRUE(report.handlers_restored);
        EXPECT_EQ(session.output(), kShown);
    }
}

// A signal can arrive while typed bytes are in either of two states: still waiting in the terminal
// for the prompt to read them, or already read into the entry. Neither may show the entry, and
// neither may leave the terminal changed. The test makes each state certain before it signals,
// by holding the child still while the bytes are typed, instead of hoping the child has caught up.
enum class TypedBytes
{
    NotYetRead,
    AlreadyRead,
};

TEST(SecretPromptTerminal, SignalsFromElsewhereCancelAndRestoreTheTerminal)
{
    constexpr std::string_view kTyped = "sk-ant-partial";
    for (const TypedBytes state : {TypedBytes::NotYetRead, TypedBytes::AlreadyRead})
    {
        for (int signal : {SIGTERM, SIGINT, SIGHUP})
        {
            PromptSession session;
            session.wait_until_hidden();
            session.stop_child();
            session.type(kTyped);
            // Echo is off, so the processed bytes are not shown, and the child cannot read them yet.
            session.wait_for_unread(static_cast<int>(kTyped.size()));
            if (state == TypedBytes::AlreadyRead)
            {
                session.resume_child();
                session.wait_for_unread(0);
                session.send(signal);
            }
            else
            {
                // The signal waits for the stopped child; it handles it as soon as it runs again.
                session.send(signal);
                session.resume_child();
            }
            const Report report = session.finish();

            EXPECT_EQ(report.kind, "signalled") << signal;
            EXPECT_EQ(report.signal, signal);
            EXPECT_TRUE(report.terminal_restored) << signal;
            EXPECT_TRUE(report.handlers_restored) << signal;
            EXPECT_EQ(session.output().find("partial"), std::string::npos) << signal;
            EXPECT_EQ(session.output(), kShown) << signal;
        }
    }
}

TEST(SecretPromptTerminal, PutsBackTheProgramsOwnSignalHandlers)
{
    PromptSession session({.own_handlers = true});
    session.wait_until_hidden();
    session.send(SIGTERM);
    const Report report = session.finish();

    EXPECT_EQ(report.kind, "signalled");
    EXPECT_TRUE(report.handlers_restored);
    EXPECT_TRUE(report.terminal_restored);
}

TEST(SecretPromptTerminal, InterruptedReadsCarryOn)
{
    PromptSession session({.handle_usr1 = true});
    session.wait_until_hidden();
    // Each signal interrupts a waiting `poll` or `read` (EINTR); none of them ends the
    // prompt or loses what was typed.
    for (std::string_view part : {"sk-", "ant-", "inter", "rupted"})
    {
        session.send(SIGUSR1);
        std::this_thread::sleep_for(30ms);
        session.type(part);
        session.send(SIGUSR1);
        std::this_thread::sleep_for(30ms);
    }
    session.type("\r");
    const Report report = session.finish();

    EXPECT_EQ(report.kind, "entered");
    EXPECT_EQ(report.text, "sk-ant-interrupted");
    EXPECT_TRUE(report.terminal_restored);
    EXPECT_EQ(session.output(), kShown);
}

TEST(SecretPromptTerminal, AHangupEndsThePrompt)
{
    PromptSession session;
    session.wait_until_hidden();
    session.type("sk-ant-partial");
    // The end of input: the terminal goes away, which also sends SIGHUP.
    session.close_terminal();
    const Report report = session.finish();

    // The signal is the reason when it is seen; otherwise the input simply ended.
    EXPECT_TRUE((report.kind == "signalled" && report.signal == SIGHUP) || report.kind == "cancelled")
        << report.kind << " " << report.signal;
    EXPECT_TRUE(report.handlers_restored);
}

TEST(SecretPromptTerminal, InputTypedBeforeThePromptIsDiscarded)
{
    PromptSession session({.wait_first = true});
    // Typed while the terminal still echoes and edits lines, before the prompt.
    session.type("typed-ahead");
    session.wait_until_hidden();
    session.type("sk-ant-real\r");
    const Report report = session.finish();

    EXPECT_EQ(report.kind, "entered");
    EXPECT_EQ(report.text, "sk-ant-real");
    EXPECT_EQ(session.output().find("sk-ant-real"), std::string::npos);
}

TEST(SecretPromptTerminal, NeedsATerminal)
{
    int pipe_ends[2] = {-1, -1};
    ASSERT_EQ(::pipe2(pipe_ends, O_CLOEXEC), 0);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0)
    {
        // A new session has no controlling terminal, so /dev/tty cannot be opened.
        ::setsid();
        ::close(pipe_ends[0]);
        run_child(pipe_ends[1], {});
    }
    ::close(pipe_ends[1]);
    std::string line;
    char buffer[4096];
    ssize_t count = 0;
    while ((count = ::read(pipe_ends[0], buffer, sizeof buffer)) > 0)
    {
        line.append(buffer, static_cast<std::size_t>(count));
    }
    ::close(pipe_ends[0]);
    ::waitpid(child, nullptr, 0);

    const Report report = parse_report(line);
    EXPECT_EQ(report.kind, "error");
    EXPECT_EQ(report.text, "a terminal is needed to type the key");
    EXPECT_TRUE(report.handlers_restored);
}

} // namespace
