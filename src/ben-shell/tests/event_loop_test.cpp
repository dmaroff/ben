#include "event_loop.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <chrono>
#include <fstream>
#include <thread>

#include "file_descriptor.hpp"
#include "session_dir.hpp"
#include "shell_test_support.hpp"

namespace
{

using namespace ben::shell;
using namespace std::chrono_literals;
using namespace std::string_literals;
using readline::BashLineMessage;
using readline::FilterOutput;
using readline::PromptState;

// A pipe whose write end is non-blocking, as a PTY's master is.
struct Pipe
{
    FileDescriptor read_end;
    FileDescriptor write_end;
};

Pipe make_pipe()
{
    int ends[2];
    EXPECT_EQ(::pipe2(ends, O_CLOEXEC), 0);
    Pipe pipe{.read_end = FileDescriptor(ends[0]), .write_end = FileDescriptor(ends[1])};
    ::fcntl(pipe.write_end.get(), F_SETFL, O_NONBLOCK);
    ::fcntl(pipe.read_end.get(), F_SETFL, O_NONBLOCK);
    return pipe;
}

// Reads what has arrived in `pipe` within `limit`, until `expected` bytes have.
std::string drain(const Pipe& pipe, std::size_t expected = 0, std::chrono::milliseconds limit = 200ms)
{
    std::string bytes;
    const auto deadline = std::chrono::steady_clock::now() + limit;
    while (std::chrono::steady_clock::now() < deadline && (expected == 0 || bytes.size() < expected))
    {
        pollfd entry{.fd = pipe.read_end.get(), .events = POLLIN, .revents = 0};
        if (::poll(&entry, 1, 20) > 0)
        {
            char buffer[4096];
            const ssize_t count = ::read(pipe.read_end.get(), buffer, sizeof buffer);
            if (count > 0)
            {
                bytes.append(buffer, static_cast<std::size_t>(count));
            }
        }
    }
    return bytes;
}

// The parts of a core under test: bash's input and the screen are pipes, and line commands
// go to a plain file, so tests can read back what was written.
struct Harness
{
    SessionDir dir = SessionDir::create().value();
    std::filesystem::path commands = dir.path() / "commands";
    Pipe bash = make_pipe();
    Pipe screen = make_pipe();
    SessionToken token = SessionToken::generate().value();
    std::string hex{token.as_hex()};

    Harness()
    {
        std::ofstream{commands};
    }

    Core core()
    {
        return Core(PtyWriter::start(bash.write_end.get()).value(), screen.write_end.get(), std::move(token),
                    readline::LineAccess(commands));
    }
};

Event output(std::string display, std::vector<std::string> payloads = {})
{
    return event::Output{.output = FilterOutput{.display = std::move(display), .payloads = std::move(payloads)}};
}

// Runs `core` over `events`, then ends the queue as if every producer had gone.
void run(Core& core, std::vector<Event> events)
{
    EventQueue queue(kEventCapacity);
    for (Event& event : events)
    {
        ASSERT_TRUE(queue.push(std::move(event)));
    }
    queue.close();
    ASSERT_TRUE(core.run(queue).has_value());
}

TEST(Core, ForwardsInputDisplaysOutputAndStopsWhenOutputCloses)
{
    Harness harness;
    Core core = harness.core();
    run(core, {
                  event::Input{.bytes = "ls\r"},
                  output("file\r\n", {"token=x;request=1"}),
                  event::Input{.bytes = "\x1b[A\x03"},
                  event::Input{.bytes = "\x1b[20"},
                  event::Input{.bytes = "0~p\0\x1b[201~"s},
                  output("$ "),
                  event::OutputClosed{},
                  event::Input{.bytes = "after the end"},
                  output("after the end"),
              });
    const std::string expected = "ls\r\x1b[A\x03\x1b[200~p\0\x1b[201~"s;
    EXPECT_EQ(drain(harness.bash, expected.size(), 5s), expected) << "keys reach bash unchanged, in order";
    EXPECT_EQ(drain(harness.screen), "file\r\n$ ") << "only display bytes are shown";
    EXPECT_FALSE(core.at_line_start());
}

TEST(Core, AGenuineReplyCompletesTheRequestWhileOutputIsDisplayed)
{
    Harness harness;
    Core core = harness.core();
    ASSERT_TRUE(core.start_read(60s).has_value());
    const std::string forged = "token=" + std::string(32, '0') + ";request=1;line=6576696c;point=4";
    const std::string genuine = "token=" + harness.hex + ";request=1;line=6c73;point=2";
    run(core, {output("before ", {forged}), output("after", {genuine}), event::OutputClosed{}});

    EXPECT_EQ(core.outcome(),
              (LineOutcome{line_outcome::Line{.message = BashLineMessage{.request = 1, .line = "ls", .cursor = 2}}}));
    EXPECT_EQ(drain(harness.screen), "before after");
    EXPECT_EQ(drain(harness.bash, 2, 5s), readline::kReadTrigger);
    EXPECT_EQ(ben::shell::testing::read_file(harness.commands), harness.hex + " read 1\n");
}

TEST(Core, TheDeadlineIsCheckedWhileOutputKeepsFlowing)
{
    Harness harness;
    Core core = harness.core();
    ASSERT_TRUE(core.start_read(20ms).has_value());

    // Output is already waiting when the deadline passes, so every wait finds an event and
    // never times out by itself, as when bash prints continuously.
    std::vector<Event> events;
    for (int index = 0; index < 10; ++index)
    {
        events.push_back(output("."));
    }
    events.emplace_back(event::OutputClosed{});
    std::this_thread::sleep_for(40ms);
    run(core, std::move(events));

    // Had the deadline been checked only when the wait timed out, the request would still be
    // pending when the output closed, and the outcome would be ShellExited.
    EXPECT_EQ(core.outcome(), LineOutcome{line_outcome::TimedOut{}});
    const auto again = core.start_read(1s);
    ASSERT_FALSE(again.has_value());
    EXPECT_TRUE(std::holds_alternative<readline::line_error::Suspended>(again.error()));
}

TEST(Core, APendingRequestEndsPromptlyWhenBashExits)
{
    Harness harness;
    Core core = harness.core();
    ASSERT_TRUE(core.start_read(60s).has_value());
    const auto started = std::chrono::steady_clock::now();
    run(core, {output("logout\r\n"), event::OutputClosed{}});
    EXPECT_LT(std::chrono::steady_clock::now() - started, 1s) << "the loop waited";
    EXPECT_EQ(core.outcome(), LineOutcome{line_outcome::ShellExited{}});
    EXPECT_TRUE(core.at_line_start());
}

TEST(Core, AClosedWriterIsAKeyNotSentAndSuspendsRequests)
{
    // Bash's input is gone: writing to it fails, and the writer stops taking bytes.
    ::signal(SIGPIPE, SIG_IGN);
    Harness harness;
    harness.bash.read_end.reset();
    PtyWriter writer = PtyWriter::start(harness.bash.write_end.get()).value();
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (writer.send("x") && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(10ms);
    }
    ASSERT_FALSE(writer.send("x"));

    Core core(std::move(writer), harness.screen.write_end.get(), std::move(harness.token),
              readline::LineAccess(harness.commands));
    const auto first = core.start_read(1s);
    ASSERT_FALSE(first.has_value());
    EXPECT_TRUE(std::holds_alternative<readline::line_error::KeyNotSent>(first.error()));
    EXPECT_EQ(readline::to_string(first.error()), "the key could not be sent: bash's input is closed");
    const auto second = core.start_read(1s);
    ASSERT_FALSE(second.has_value());
    EXPECT_TRUE(std::holds_alternative<readline::line_error::Suspended>(second.error()));
    ::signal(SIGPIPE, SIG_DFL);
}

TEST(Core, OnlyAuthenticatedPromptMessagesChangeThePromptState)
{
    Harness harness;
    const std::string hex = harness.hex;
    Core core = harness.core();
    const std::string wrong(32, '0');

    // Each step: the payloads in one chunk of output, and the state afterwards.
    const std::vector<std::pair<std::vector<std::string>, PromptState>> steps = {
        {{"prompt"}, PromptState::Unknown},
        {{"token=" + wrong + ";prompt"}, PromptState::Unknown},
        {{"token=" + hex + ";prompt"}, PromptState::AtPrompt},
        {{"token=" + wrong + ";start"}, PromptState::AtPrompt},
        {{"token=" + hex + ";start"}, PromptState::Executing},
        {{"token=" + hex + ";prompt", "token=" + wrong + ";start"}, PromptState::AtPrompt},
    };
    for (const auto& [payloads, expected] : steps)
    {
        run(core, {output("", payloads)});
        EXPECT_EQ(core.prompt_state(), expected) << payloads.front();
    }
    EXPECT_EQ(core.outcome(), std::nullopt) << "prompt messages are not line replies";
}

TEST(Core, AScreenThatCannotBeWrittenEndsTheLoopWithAnError)
{
    Harness harness;
    const FileDescriptor read_only(::open("/dev/null", O_RDONLY | O_CLOEXEC));
    Core core(PtyWriter::start(harness.bash.write_end.get()).value(), read_only.get(), std::move(harness.token),
              readline::LineAccess(harness.commands));
    EventQueue queue(kEventCapacity);
    queue.push(output("text"));
    queue.close();
    const auto result = core.run(queue);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message, "Bad file descriptor (os error 9)");
}

TEST(EventLoop, OutputReaderSendsBytesHeldByTheFilterBeforeClosing)
{
    // The output ends inside what looked like the start of a Ben message.
    Pipe pipe = make_pipe();
    ASSERT_EQ(::write(pipe.write_end.get(), "done\x1b]7777;token=", 17), 17);
    pipe.write_end.reset();
    const StopSignal stop = StopSignal::create().value();
    EventQueue queue(kEventCapacity);
    std::jthread reader = start_output_reader(pipe.read_end.get(), queue, stop.descriptor());

    std::string displayed;
    bool closed = false;
    Event event;
    while (!closed && queue.pop(event, std::chrono::steady_clock::now() + 5s) == PopStatus::Value)
    {
        if (const auto* chunk = std::get_if<event::Output>(&event))
        {
            displayed += chunk->output.display;
        }
        else
        {
            ASSERT_TRUE(std::holds_alternative<event::OutputClosed>(event));
            closed = true;
        }
    }
    EXPECT_TRUE(closed) << "OutputClosed should be sent last";
    EXPECT_EQ(displayed, "done\x1b]7777;token=");
}

TEST(EventLoop, TheKeyboardReaderSendsKeysAndStopsWhenAsked)
{
    Pipe keyboard = make_pipe();
    const StopSignal stop = StopSignal::create().value();
    EventQueue queue(kEventCapacity);
    std::jthread reader = start_keyboard_reader(keyboard.read_end.get(), queue, stop.descriptor());
    ASSERT_EQ(::write(keyboard.write_end.get(), "ls\r", 3), 3);
    Event event;
    ASSERT_EQ(queue.pop(event, std::chrono::steady_clock::now() + 5s), PopStatus::Value);
    EXPECT_EQ(std::get<event::Input>(event).bytes, "ls\r");

    // No more keys come, yet the reader stops at once.
    const auto started = std::chrono::steady_clock::now();
    stop.raise();
    reader.join();
    EXPECT_LT(std::chrono::steady_clock::now() - started, 1s);
}

TEST(EventLoop, ClosingTheQueueReleasesAReaderWaitingOnAFullQueue)
{
    Pipe output = make_pipe();
    const StopSignal stop = StopSignal::create().value();
    EventQueue queue(1);
    std::jthread reader = start_output_reader(output.read_end.get(), queue, stop.descriptor());
    // Two chunks: the first fills the queue, the second waits for room that never comes.
    ASSERT_EQ(::write(output.write_end.get(), "a", 1), 1);
    std::this_thread::sleep_for(50ms);
    ASSERT_EQ(::write(output.write_end.get(), "b", 1), 1);
    std::this_thread::sleep_for(50ms);

    const auto started = std::chrono::steady_clock::now();
    queue.close();
    reader.join();
    EXPECT_LT(std::chrono::steady_clock::now() - started, 1s);
}

TEST(EventLoop, TheWriterStopsEvenWhileBashReadsNothing)
{
    // Bash's input is full and never read: a blocked write must not hold up shutdown.
    Pipe bash = make_pipe();
    const auto started = std::chrono::steady_clock::now();
    {
        PtyWriter writer = PtyWriter::start(bash.write_end.get()).value();
        writer.send(std::string(1024 * 1024, 'x'));
        std::this_thread::sleep_for(50ms);
    }
    EXPECT_LT(std::chrono::steady_clock::now() - started, 1s);
}

} // namespace
