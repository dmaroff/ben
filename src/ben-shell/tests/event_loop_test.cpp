#include "event_loop.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <stop_token>
#include <thread>

#include "bash_startup.hpp"
#include "ben/ai.hpp"
#include "child_command.hpp"
#include "file_descriptor.hpp"
#include "integration_script.hpp"
#include "session_dir.hpp"
#include "shell_session.hpp"
#include "shell_test_support.hpp"
#include "stop_signal.hpp"

namespace
{

using namespace ben::shell;
using namespace std::chrono_literals;
namespace ai = ben::ai;
namespace support = ben::shell::testing;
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
        return Core(
            PtyWriter::start(bash.write_end.get()).value(), screen.write_end.get(), std::move(token),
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

    EXPECT_EQ(
        core.outcome(),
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

    Core core(
        std::move(writer), harness.screen.write_end.get(), std::move(harness.token),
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
    Core core(
        PtyWriter::start(harness.bash.write_end.get()).value(), read_only.get(), std::move(harness.token),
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

// Answers Chat's questions, recording each request. Each reply waits until the test releases
// it, or until the wait limit passes, so a failing test cannot hang.
class HeldProvider final : public ai::Provider
{
public:
    [[nodiscard]] ai::ReplySource source() const override
    {
        return ai::reply_source::LocalStandIn{};
    }

    [[nodiscard]] ai::ReplyResult reply(ai::ChatRequest request) const override
    {
        std::unique_lock lock(mutex_);
        requests_.push_back(request.message());
        histories_.push_back(request.history());
        changed_.notify_all();
        changed_.wait_for(
            lock, support::kWaitLimit,
            [this]
            {
                return releases_ > 0;
            });
        if (releases_ > 0)
        {
            --releases_;
        }
        return ai::Reply{
            .source = ai::reply_source::LocalStandIn{}, .text = "You asked: " + request.message(), .choices = {}};
    }

    // Chat's tests never ask for commands.
    [[nodiscard]] ai::CommandReplyResult generate_commands(ai::CommandRequest /*request*/, std::stop_token /*stop*/)
        const override
    {
        return std::unexpected(ai::ProviderError{.message = "not used"});
    }

    // Lets one waiting or future reply return.
    void release() const
    {
        const std::scoped_lock lock(mutex_);
        ++releases_;
        changed_.notify_all();
    }

    // Waits until `count` requests have arrived.
    bool wait_for_requests(std::size_t count) const
    {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(
            lock, support::kWaitLimit,
            [&]
            {
                return requests_.size() >= count;
            });
    }

    [[nodiscard]] std::vector<std::string> requests() const
    {
        const std::scoped_lock lock(mutex_);
        return requests_;
    }

    // The earlier turns each request carried, in the order the requests came.
    [[nodiscard]] std::vector<std::vector<ai::Turn>> histories() const
    {
        const std::scoped_lock lock(mutex_);
        return histories_;
    }

private:
    mutable std::mutex mutex_;
    mutable std::condition_variable changed_;
    mutable std::vector<std::string> requests_;
    mutable std::vector<std::vector<ai::Turn>> histories_;
    mutable int releases_ = 0;
};

constexpr std::string_view kKey = "\x1d";

// Reads `screen` into `shown` until `text` appears after position `from`, or the wait limit
// passes.
bool wait_on_screen(const Pipe& screen, std::string& shown, std::string_view text, std::size_t from = 0)
{
    const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
    while (shown.find(text, std::min(from, shown.size())) == std::string::npos)
    {
        if (std::chrono::steady_clock::now() >= deadline)
        {
            return false;
        }
        shown += drain(screen, 0, 20ms);
    }
    return true;
}

// A screen pipe with room for everything a test draws, so the core rarely waits on it.
void enlarge(const Pipe& pipe)
{
    ::fcntl(pipe.write_end.get(), F_SETPIPE_SZ, 1024 * 1024);
}

// A core on its own thread over a live queue, with bash's input and the screen as pipes. The
// test plays bash by queueing its output and messages.
class LiveCore
{
public:
    // With `switched_to`, the core can change the model: the dialog lists two, and choosing
    // `claude-haiku-5-5` gives Chat `switched_to` for its next questions. A non-empty
    // `save_error` makes saving the choice fail with it.
    explicit LiveCore(
        const ai::Provider* provider = nullptr,
        const ai::Provider* switched_to = nullptr,
        std::string save_error = {},
        AiShortcut shortcut = AiShortcut::CtrlSpace)
        : save_error_(std::move(save_error))
    {
        enlarge(harness_.screen);
        thread_ = std::jthread(
            [this, provider, switched_to, shortcut]
            {
                {
                    Core core = harness_.core();
                    if (provider)
                    {
                        core.set_assistant(Assistant{.provider = provider, .replies = events_});
                    }
                    if (switched_to)
                    {
                        core.set_model_session(model_session(switched_to));
                    }
                    core.set_ai_shortcut(shortcut);
                    core.set_screen_size(
                        [this]
                        {
                            return size_.load();
                        });
                    result_ = core.run(events_);
                    ask_outcome_ = core.ask_outcome();
                    ask_conflict_ = core.ask_conflict();
                    placement_outcome_ = core.placement_outcome();
                    restore_window_open_ = core.restore_window_open();
                    // As `run` does before the core is destroyed, so a worker cannot wait on a
                    // full queue.
                    events_.close();
                }
                finished_ = true;
            });
    }

    LiveCore(const LiveCore&) = delete;
    LiveCore& operator=(const LiveCore&) = delete;

    ~LiveCore()
    {
        events_.close();
    }

    void push(Event event)
    {
        ASSERT_TRUE(events_.push(std::move(event)));
    }

    void type(std::string_view keys)
    {
        push(event::Input{.bytes = std::string(keys)});
    }

    // Changes the terminal's size, as the core reads it. 24 rows of 80 columns at first.
    void resize(WindowSize size)
    {
        size_.store(size);
    }

    // A message from bash, with the session token.
    [[nodiscard]] std::string message(std::string_view fields) const
    {
        return "token=" + hex_ + ";" + std::string(fields);
    }

    // Plays bash through a confirmed handoff of Alt+M, activation `id`, with the cursor at the
    // end of the line unless `at_line_end` is false.
    void open_model_dialog(int id, bool at_line_end = true)
    {
        const std::size_t before = shown_.size();
        push(output("$ ", {message("model-activation-available"), message("prompt")}));
        type("\x1bm");
        push(output("", {message(std::format("activate;id={}", id))}));
        push(output("", {message(std::format("focused;id={}{}", id, at_line_end ? ";at-end" : ""))}));
        ASSERT_TRUE(wait_for("E: Edit", before)) << shown_;
    }

    // Opens the model dialog, lists the models and chooses Claude Haiku 5.5 with Enter.
    void choose_haiku(int id, bool at_line_end = true)
    {
        open_model_dialog(id, at_line_end);
        const std::size_t before = shown_.size();
        type("e");
        ASSERT_TRUE(wait_for("Claude Haiku 5.5", before)) << shown_;
        type("\x1b[B");
        ASSERT_TRUE(wait_for("> Claude Haiku 5.5", before)) << shown_;
        type("\r");
    }

    // What the core has sent to bash so far, read within `limit`.
    [[nodiscard]] std::string sent_to_bash(std::chrono::milliseconds limit = 200ms) const
    {
        return drain(harness_.bash, 0, limit);
    }

    // Plays bash through a confirmed handoff of activation `id`.
    void open_chat(int id)
    {
        const std::size_t before = shown_.size();
        push(output("$ ", {message("activation-available"), message("prompt")}));
        type(kKey);
        push(output("", {message(std::format("activate;id={}", id))}));
        push(output("", {message(std::format("focused;id={}", id))}));
        ASSERT_TRUE(wait_for(kEnterScreen, before)) << shown_;
    }

    bool wait_for(std::string_view text, std::size_t from = 0)
    {
        return wait_on_screen(harness_.screen, shown_, text, from);
    }

    // Reads the screen for `duration`.
    void watch(std::chrono::milliseconds duration)
    {
        shown_ += drain(harness_.screen, 0, duration);
    }

    // Waits for the core's thread to end, reading the screen meanwhile.
    void finish()
    {
        const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
        while (!finished_ && std::chrono::steady_clock::now() < deadline)
        {
            shown_ += drain(harness_.screen, 0, 20ms);
        }
        thread_.join();
        shown_ += drain(harness_.screen, 0, 20ms);
    }

    [[nodiscard]] bool finished() const
    {
        return finished_;
    }

    [[nodiscard]] const std::string& shown() const
    {
        return shown_;
    }

    [[nodiscard]] const std::optional<std::expected<void, IoError>>& result() const
    {
        return result_;
    }

    // How the last AI shortcut request ended, and whether bash reported a conflict, once the
    // core has finished.
    [[nodiscard]] const std::optional<AskOutcome>& ask_outcome() const
    {
        return ask_outcome_;
    }
    [[nodiscard]] bool ask_conflict() const
    {
        return ask_conflict_;
    }
    // How the last placement ended, and whether the restore window was still open, once the
    // core has finished.
    [[nodiscard]] const std::optional<PlacementOutcome>& placement_outcome() const
    {
        return placement_outcome_;
    }
    [[nodiscard]] bool restore_window_open() const
    {
        return restore_window_open_;
    }

    // The answers the core wrote to the command pipe, which here is a plain file.
    [[nodiscard]] std::string answers() const
    {
        return support::read_file(harness_.commands);
    }

private:
    ModelSession model_session(const ai::Provider* switched_to)
    {
        ModelEditing editing{
            .list = [](const ai::ApiKey&, std::stop_token) -> std::expected<ModelOptions, std::string>
            {
                return ModelOptions{
                    .options =
                        {{.id = "claude-sonnet-5-5", .label = "Claude Sonnet 5.5"},
                         {.id = "claude-haiku-5-5", .label = "Claude Haiku 5.5"}},
                    .default_index = 0};
            },
            .save = [this](const std::string&) -> std::expected<void, std::string>
            {
                if (!save_error_.empty())
                {
                    return std::unexpected(save_error_);
                }
                return {};
            },
        };
        return ModelSession{
            .settings =
                ChatSettings{
                    .provider = ChatProvider::Anthropic,
                    .model = "claude-sonnet-5-5",
                    .api_key = ai::ApiKey::create("sk-ant-synthetic-test-key").value(),
                },
            .editing = std::move(editing),
            .use_model =
                [switched_to](const std::string&)
            {
                return switched_to;
            },
            .events = events_,
            .charset = Charset::Utf8,
        };
    }

    std::string save_error_;
    Harness harness_;
    std::string hex_ = harness_.hex;
    EventQueue events_{kEventCapacity};
    std::string shown_;
    std::optional<std::expected<void, IoError>> result_;
    std::optional<AskOutcome> ask_outcome_;
    bool ask_conflict_ = false;
    std::optional<PlacementOutcome> placement_outcome_;
    bool restore_window_open_ = false;
    std::atomic<WindowSize> size_ = WindowSize{.rows = 24, .columns = 80};
    std::atomic<bool> finished_ = false;
    // Declared last, so it is joined before the members it uses are destroyed.
    std::jthread thread_;
};

TEST(ChatCore, OutputWhileChatIsShownIsDisplayedWhenItClosesOrWhenThereIsTooMuch)
{
    LiveCore core;
    core.open_chat(1);
    core.push(output("printed while chat was open\r\n"));
    // Without a provider, a question gets an error as its reply.
    core.type("q\r");
    ASSERT_TRUE(core.wait_for("ben: no reply (no provider is configured)")) << core.shown();
    EXPECT_EQ(core.shown().find("printed while chat"), std::string::npos) << "kept while Chat is shown";

    std::size_t before = core.shown().size();
    core.type(kKey);
    ASSERT_TRUE(core.wait_for("printed while chat was open", before));
    EXPECT_LT(core.shown().find(kLeaveScreen, before), core.shown().find("printed while chat", before))
        << "displayed on the shell's screen, after leaving Chat";

    // More than a mebibyte closes Chat, and all of it is displayed.
    core.open_chat(2);
    before = core.shown().size();
    const std::string chunk(600 * 1024, 'o');
    core.push(output(chunk));
    core.push(output(chunk + "end of output"));
    ASSERT_TRUE(core.wait_for("end of output", before));
    const std::size_t left = core.shown().find(kLeaveScreen, before);
    ASSERT_NE(left, std::string::npos);
    EXPECT_EQ(core.shown().size() - left - kLeaveScreen.size(), 2 * chunk.size() + 13);
    core.push(event::OutputClosed{});
    core.finish();
    ASSERT_TRUE(core.result().has_value());
    EXPECT_TRUE(core.result()->has_value());
}

TEST(ChatCore, AReplyForAnyButThePendingQuestionIsIgnored)
{
    const HeldProvider provider;
    LiveCore core(&provider);
    core.open_chat(1);
    core.type("first?\r");
    ASSERT_TRUE(core.wait_for("Waiting for a reply..."));
    ASSERT_TRUE(provider.wait_for_requests(1));

    // Replies to no question, or to one that was never asked.
    for (const std::uint64_t id : {std::uint64_t{0}, std::uint64_t{2}, std::uint64_t{99}})
    {
        core.push(
            event::Reply{
                .id = id,
                .result =
                    ai::Reply{.source = ai::reply_source::LocalStandIn{}, .text = "stale answer", .choices = {}}});
    }
    std::size_t before = core.shown().size();
    core.type("x");
    ASSERT_TRUE(core.wait_for("> x", before));
    EXPECT_EQ(core.shown().find("stale answer"), std::string::npos);

    provider.release();
    ASSERT_TRUE(core.wait_for("You asked: first?")) << core.shown();

    // The next question gets a new worker, once the first has finished.
    before = core.shown().size();
    core.type("\r");
    ASSERT_TRUE(core.wait_for("you: x", before));
    provider.release();
    ASSERT_TRUE(core.wait_for("You asked: x", before)) << core.shown();
    EXPECT_EQ(provider.requests(), (std::vector<std::string>{"first?", "x"}));
    EXPECT_EQ(core.shown().find("stale answer"), std::string::npos);
    core.push(event::OutputClosed{});
    core.finish();
}

TEST(ChatCore, EachQuestionCarriesTheConversationSoFarAcrossClosingAndReopeningChat)
{
    const HeldProvider provider;
    LiveCore core(&provider);
    core.open_chat(1);
    core.type("first?\r");
    ASSERT_TRUE(provider.wait_for_requests(1));
    provider.release();
    ASSERT_TRUE(core.wait_for("You asked: first?")) << core.shown();
    core.type("second?\r");
    ASSERT_TRUE(provider.wait_for_requests(2));
    provider.release();
    ASSERT_TRUE(core.wait_for("You asked: second?")) << core.shown();

    // Back to the shell, then Chat again.
    std::size_t before = core.shown().size();
    core.type(kKey);
    ASSERT_TRUE(core.wait_for(kLeaveScreen, before));
    core.open_chat(2);
    core.type("third?\r");
    ASSERT_TRUE(provider.wait_for_requests(3));
    provider.release();
    ASSERT_TRUE(core.wait_for("You asked: third?")) << core.shown();

    const ai::Turn first{.question = "first?", .explanation = "You asked: first?", .choices = {}};
    const ai::Turn second{.question = "second?", .explanation = "You asked: second?", .choices = {}};
    EXPECT_EQ(provider.requests(), (std::vector<std::string>{"first?", "second?", "third?"}));
    EXPECT_EQ(provider.histories(), (std::vector<std::vector<ai::Turn>>{{}, {first}, {first, second}}));
    core.push(event::OutputClosed{});
    core.finish();
}

TEST(ChatCore, AQuestionAskedBeforeTheModelChangesFinishesWithTheProviderItWasSentTo)
{
    const HeldProvider before_switch;
    const HeldProvider after_switch;
    LiveCore core(&before_switch, &after_switch);
    core.open_chat(1);
    core.type("first?\r");
    ASSERT_TRUE(before_switch.wait_for_requests(1));

    // Chat closes with the question still pending, and the model changes.
    std::size_t before = core.shown().size();
    core.type(kKey);
    ASSERT_TRUE(core.wait_for(kLeaveScreen, before));
    core.open_model_dialog(2);
    core.type("e");
    ASSERT_TRUE(core.wait_for("Claude Haiku 5.5")) << core.shown();
    before = core.shown().size();
    core.type("\x1b[B");
    ASSERT_TRUE(core.wait_for("> Claude Haiku 5.5", before)) << core.shown();
    core.type("\r");
    ASSERT_TRUE(core.wait_for(kLeaveScreen, before));

    // The pending question is answered by the provider it was sent to.
    before_switch.release();
    before = core.shown().size();
    core.open_chat(3);
    ASSERT_TRUE(core.wait_for("You asked: first?")) << core.shown();
    core.type("second?\r");
    ASSERT_TRUE(after_switch.wait_for_requests(1));
    after_switch.release();
    ASSERT_TRUE(core.wait_for("You asked: second?", before)) << core.shown();
    EXPECT_EQ(before_switch.requests(), std::vector<std::string>{"first?"});
    EXPECT_EQ(after_switch.requests(), std::vector<std::string>{"second?"});
    // The conversation goes on with the new model.
    const std::vector<std::vector<ai::Turn>> histories = after_switch.histories();
    ASSERT_EQ(histories.size(), 1U);
    const ai::Turn first{.question = "first?", .explanation = "You asked: first?", .choices = {}};
    EXPECT_EQ(histories[0], std::vector<ai::Turn>{first});
    core.push(event::OutputClosed{});
    core.finish();
}

// How the core draws the toast's first shade below the prompt, and removes it (see
// `toast.hpp`).
constexpr std::string_view kToastDrawn = "\033D\033M\0337\033D\r\033[2K\033[38;5;250m  Now using Anthropic \u00b7 ";
constexpr std::string_view kToastRemoved = "\033D\033M\0337\033D\r\033[J\0338";
constexpr std::string_view kHaikuToast = "Now using Anthropic \u00b7 claude-haiku-5-5";

TEST(ToastCore, ChoosingAModelShowsAToastBelowThePromptThatFadesThenGoesByItself)
{
    const HeldProvider provider;
    LiveCore core(nullptr, &provider);
    core.choose_haiku(1);
    ASSERT_TRUE(core.wait_for(kHaikuToast)) << core.shown();
    const auto shown_at = std::chrono::steady_clock::now();
    const std::size_t left = core.shown().rfind(kLeaveScreen);
    const std::size_t drawn = core.shown().find(kToastDrawn, left);
    ASSERT_NE(left, std::string::npos);
    EXPECT_NE(drawn, std::string::npos) << "drawn after the shell's screen is back";

    // Each shade in turn, then nothing.
    std::size_t from = drawn;
    for (const int shade : {247, 244, 241, 238})
    {
        ASSERT_TRUE(core.wait_for(std::format("\033[38;5;{}m  Now using", shade), from)) << shade;
        from = core.shown().find(std::format("\033[38;5;{}m", shade), from);
    }
    ASSERT_TRUE(core.wait_for(kToastRemoved, from)) << core.shown();
    EXPECT_GE(std::chrono::steady_clock::now() - shown_at, 1700ms) << "shown for about two seconds";
    EXPECT_EQ(core.shown().find(kToastRemoved, drawn), core.shown().rfind(kToastRemoved)) << "removed once";
    core.push(event::OutputClosed{});
    core.finish();
}

TEST(ToastCore, KeysTypedRightAfterTheChoiceReachBashAndTheirEchoRemovesTheToastFirst)
{
    const HeldProvider provider;
    LiveCore core(nullptr, &provider);
    core.choose_haiku(1);
    // Typed at once, before the toast is even drawn.
    core.type("ls");
    ASSERT_TRUE(core.wait_for(kHaikuToast)) << core.shown();
    EXPECT_EQ(core.sent_to_bash(), "\x1bmls") << "neither held, dropped nor changed";

    // The toast stays until bash displays something, then goes before it.
    core.push(output("ls"));
    ASSERT_TRUE(core.wait_for("ls", core.shown().find(kHaikuToast))) << core.shown();
    const std::size_t removed = core.shown().find(kToastRemoved);
    ASSERT_NE(removed, std::string::npos);
    EXPECT_EQ(core.shown().substr(removed), std::string(kToastRemoved) + "ls");

    // Bash's messages alone display nothing, and change nothing.
    core.push(output("", {core.message("start")}));
    core.push(output("\r\nfile\r\n"));
    ASSERT_TRUE(core.wait_for("file"));
    EXPECT_EQ(core.shown().find(kToastRemoved, removed + 1), std::string::npos);
    core.push(event::OutputClosed{});
    core.finish();
}

TEST(ToastCore, NoToastWhenTheChoiceIsCancelledOrCannotBeSaved)
{
    {
        const HeldProvider provider;
        LiveCore core(nullptr, &provider);
        core.open_model_dialog(1);
        core.type("\x1b");
        ASSERT_TRUE(core.wait_for(kLeaveScreen));
        core.push(output("after Esc"));
        ASSERT_TRUE(core.wait_for("after Esc"));
        EXPECT_EQ(core.shown().find("Now using"), std::string::npos) << "cancelled";
        core.push(event::OutputClosed{});
        core.finish();
    }
    {
        const HeldProvider provider;
        LiveCore core(nullptr, &provider, "the disk is full");
        core.choose_haiku(1);
        ASSERT_TRUE(core.wait_for("could not be saved: the disk is full")) << core.shown();
        const std::size_t before = core.shown().size();
        core.type("\x1b");
        ASSERT_TRUE(core.wait_for(kLeaveScreen, before));
        core.push(output("after the failure"));
        ASSERT_TRUE(core.wait_for("after the failure"));
        EXPECT_EQ(core.shown().find("Now using"), std::string::npos) << "the model did not change";
        core.push(event::OutputClosed{});
        core.finish();
    }
}

TEST(ToastCore, NoToastUnlessTheRowBelowTheCursorIsFree)
{
    {
        // Part of the command line may be on the row below the cursor.
        const HeldProvider provider;
        LiveCore core(nullptr, &provider);
        core.choose_haiku(1, false);
        ASSERT_TRUE(core.wait_for(kLeaveScreen)) << core.shown();
        core.push(output("after the choice"));
        ASSERT_TRUE(core.wait_for("after the choice"));
        EXPECT_EQ(core.shown().find("Now using"), std::string::npos) << "the cursor was not at the end";
        core.push(event::OutputClosed{});
        core.finish();
    }
    {
        // Output displayed as the dialog closes left the cursor at the start of a line, so not
        // on the prompt.
        const HeldProvider provider;
        LiveCore core(nullptr, &provider);
        core.open_model_dialog(1);
        core.push(output("[1]+  Done\r\n"));
        core.type("e");
        ASSERT_TRUE(core.wait_for("Claude Haiku 5.5")) << core.shown();
        core.type("\r");
        ASSERT_TRUE(core.wait_for("[1]+  Done")) << core.shown();
        core.push(output("after the choice"));
        ASSERT_TRUE(core.wait_for("after the choice"));
        EXPECT_EQ(core.shown().find("Now using"), std::string::npos) << "the output came first";
        core.push(event::OutputClosed{});
        core.finish();
    }
}

TEST(ToastCore, TheToastGoesBeforeTheAlternateScreenAndWhenTheSessionEnds)
{
    const HeldProvider provider;
    LiveCore core(nullptr, &provider);
    core.choose_haiku(1);
    ASSERT_TRUE(core.wait_for(kHaikuToast)) << core.shown();
    // Chat opens with nothing else displayed first.
    std::size_t before = core.shown().size();
    core.push(output("", {core.message("activation-available")}));
    core.type(kKey);
    core.push(output("", {core.message("activate;id=2")}));
    core.push(output("", {core.message("focused;id=2;at-end")}));
    ASSERT_TRUE(core.wait_for(kEnterScreen, before)) << core.shown();
    EXPECT_EQ(
        core.shown().substr(before, kToastRemoved.size() + kEnterScreen.size()),
        std::string(kToastRemoved) + std::string(kEnterScreen));

    before = core.shown().size();
    core.type(kKey);
    ASSERT_TRUE(core.wait_for(kLeaveScreen, before));
    core.choose_haiku(3);
    ASSERT_TRUE(core.wait_for(kHaikuToast, before)) << core.shown();
    before = core.shown().size();
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(core.shown().substr(before), kToastRemoved) << "removed as the core ends";
}

TEST(ChatCore, EndingWhileAQuestionIsPendingRestoresTheScreenThenWaitsOnlyForTheProvider)
{
    const HeldProvider provider;
    LiveCore core(&provider);
    core.open_chat(1);
    core.type("still pending?\r");
    ASSERT_TRUE(provider.wait_for_requests(1));

    // Bash exits while the provider is still answering. The shell's screen comes back at
    // once, and the core then waits for its worker.
    const std::size_t before = core.shown().size();
    core.push(event::OutputClosed{});
    ASSERT_TRUE(core.wait_for(kLeaveScreen, before)) << "the shell's screen is restored first";
    std::this_thread::sleep_for(200ms);
    EXPECT_FALSE(core.finished()) << "no thread is left behind: the core waits for its worker";

    // When the provider returns, the worker's reply finds the queue closed, and the core ends.
    const auto released = std::chrono::steady_clock::now();
    provider.release();
    core.finish();
    EXPECT_TRUE(core.finished());
    EXPECT_LT(std::chrono::steady_clock::now() - released, 1s);
    EXPECT_EQ(core.shown().find("You asked"), std::string::npos);
    ASSERT_TRUE(core.result().has_value());
    EXPECT_TRUE(core.result()->has_value());
}

// The core running against bash in a PTY, with the activation key bound as `run` binds it
// with `BEN_CHAT_PREVIEW=1`. The test types through the core's queue and reads what the core
// writes to the screen.
class ChatSession
{
public:
    explicit ChatSession(const ai::Provider* provider = nullptr)
        : dir_(SessionDir::create().value()), fifo_(dir_.create_pipe().value()),
          home_(support::make_home(dir_, std::nullopt))
    {
        enlarge(screen_);
        SessionToken token = SessionToken::generate().value();
        const std::filesystem::path script =
            dir_.create_private_file("readline-integration.bash", kIntegrationScript).value();
        ChildCommand command = support::bash_in(home_);
        command.arguments = {"--init-file", script.string()};
        command.environment.insert_or_assign("BEN_COMMAND_FIFO", fifo_.string());
        command.environment.insert_or_assign("BEN_ACTIVATION", "1");
        support::deliver_token(token, dir_, command);
        session_.emplace(ShellSession::spawn(WindowSize{.rows = 24, .columns = 80}, command).value());
        output_ = start_output_reader(session_->master(), events_, stop_.descriptor());
        core_ = std::jthread(
            [this, provider, token = std::move(token), pty = PtyWriter::start(session_->master()).value()]() mutable
            {
                {
                    Core core(std::move(pty), screen_.write_end.get(), std::move(token), readline::LineAccess(fifo_));
                    if (provider)
                    {
                        core.set_assistant(Assistant{.provider = provider, .replies = events_});
                    }
                    result_ = core.run(events_);
                    events_.close();
                }
                finished_ = true;
            });
        EXPECT_TRUE(wait_for("$ ")) << "bash should show its prompt: " << shown_;
    }

    ChatSession(const ChatSession&) = delete;
    ChatSession& operator=(const ChatSession&) = delete;

    ~ChatSession()
    {
        session_->terminate();
        events_.close();
        stop_.raise();
    }

    void type(std::string_view keys)
    {
        ASSERT_TRUE(events_.push(event::Input{.bytes = std::string(keys)}));
    }

    // Waits until `text` appears on the screen after everything shown before `from`.
    bool wait_for(std::string_view text, std::size_t from = 0)
    {
        return wait_on_screen(screen_, shown_, text, from);
    }

    // Stops bash, then waits for the core to end, as `run` does on exit.
    std::expected<void, IoError> finish()
    {
        session_->terminate();
        const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
        while (!finished_ && std::chrono::steady_clock::now() < deadline)
        {
            shown_ += drain(screen_, 0, 20ms);
        }
        core_.join();
        shown_ += drain(screen_, 0, 20ms);
        return result_.value_or(std::unexpected(IoError{.code = {}, .message = "the core did not end"}));
    }

    [[nodiscard]] const std::string& shown() const
    {
        return shown_;
    }

    [[nodiscard]] pid_t pid() const
    {
        return session_->pid();
    }

private:
    SessionDir dir_;
    std::filesystem::path fifo_;
    std::filesystem::path home_;
    // Declared after the directory, so bash is stopped before the directory is removed.
    std::optional<ShellSession> session_;
    Pipe screen_ = make_pipe();
    EventQueue events_{kEventCapacity};
    StopSignal stop_ = StopSignal::create().value();
    std::string shown_;
    std::optional<std::expected<void, IoError>> result_;
    std::atomic<bool> finished_ = false;
    // Declared last, so both threads are joined before the members they use are destroyed.
    std::jthread output_;
    std::jthread core_;
};

// Typed right after the activation key. The quotes keep the typed text from matching
// `kHeldKeysRan`, which only running it would display.
constexpr std::string_view kHeldKeys = "echo he\"\"ld-keys\r";
constexpr std::string_view kHeldKeysRan = "held-keys";

bool contains(std::string_view text, std::string_view part)
{
    return text.find(part) != std::string_view::npos;
}

TEST(ChatWithBash, TextAndEnterTypedRightAfterTheKeyBecomeAChatMessageAndNeverRunInBash)
{
    ChatSession preview;
    // A line with the cursor moved back one character, between `a""` and `b`.
    preview.type("echo a\"\"b\x1b[D");
    ASSERT_TRUE(preview.wait_for("echo a\"\"b"));

    // The key, the text and Enter, all in one read.
    std::size_t before = preview.shown().size();
    preview.type(std::string(kKey) + std::string(kHeldKeys));
    ASSERT_TRUE(preview.wait_for("you: echo he\"\"ld-keys", before))
        << "Chat shows the held keys as a message: " << preview.shown();
    EXPECT_NE(preview.shown().find(kEnterScreen, before), std::string::npos);
    // Keys typed while Chat has focus are Chat's too.
    preview.type("echo ty\"\"ped-in-chat\r");
    ASSERT_TRUE(preview.wait_for("you: echo ty\"\"ped-in-chat"));

    // Ctrl+] returns to the shell, with its line and cursor as they were.
    before = preview.shown().size();
    preview.type(kKey);
    ASSERT_TRUE(preview.wait_for(kLeaveScreen, before));
    preview.type("X\r");
    ASSERT_TRUE(preview.wait_for("aXb")) << preview.shown();
    EXPECT_FALSE(contains(preview.shown(), kHeldKeysRan));

    // Chat keeps its messages. Ending while it is shown restores the shell's screen. The key
    // opens Chat only once bash is back at its prompt.
    const std::size_t ran = preview.shown().rfind("aXb");
    ASSERT_TRUE(preview.wait_for("$ ", ran));
    before = preview.shown().size();
    preview.type(kKey);
    ASSERT_TRUE(preview.wait_for("you: echo he\"\"ld-keys", before));
    ASSERT_TRUE(preview.finish().has_value());
    const std::size_t entered = preview.shown().rfind(kEnterScreen);
    const std::size_t left = preview.shown().rfind(kLeaveScreen);
    ASSERT_NE(entered, std::string::npos);
    ASSERT_NE(left, std::string::npos);
    EXPECT_GT(left, entered) << "the shell's screen is restored at the end";
    EXPECT_FALSE(contains(preview.shown(), kHeldKeysRan));
    EXPECT_FALSE(contains(preview.shown(), "typed-in-chat"));
}

TEST(ChatWithBash, AQuestionIsAnsweredWhileChatStaysOpenAndOnlyItsTextIsSent)
{
    const HeldProvider provider;
    ChatSession preview(&provider);
    // A command line, with the cursor between `a""` and `b`. It is shell context, never part
    // of a question.
    preview.type("echo a\"\"b\x1b[D");
    ASSERT_TRUE(preview.wait_for("echo a\"\"b"));
    std::size_t before = preview.shown().size();
    preview.type(kKey);
    ASSERT_TRUE(preview.wait_for("Ben Chat (preview)", before));

    preview.type("what is ls?\r");
    ASSERT_TRUE(preview.wait_for("you: what is ls?"));
    ASSERT_TRUE(preview.wait_for("Waiting for a reply..."));
    // The provider holds its reply. Chat still takes typing, and Enter sends nothing more.
    preview.type("next\r");
    ASSERT_TRUE(preview.wait_for("> next")) << preview.shown();

    provider.release();
    ASSERT_TRUE(preview.wait_for("ben (local stand-in, nothing was sent): You asked: what is ls?")) << preview.shown();
    EXPECT_EQ(provider.requests(), std::vector<std::string>{"what is ls?"})
        << "exactly one request, holding only the submitted text";

    // Back in the shell, the line and cursor are as they were.
    before = preview.shown().size();
    preview.type(kKey);
    ASSERT_TRUE(preview.wait_for(kLeaveScreen, before));
    preview.type("X\r");
    ASSERT_TRUE(preview.wait_for("aXb")) << preview.shown();
    ASSERT_TRUE(preview.finish().has_value());
}

TEST(ChatWithBash, TheCursorKeysEditTheQuestionAndNeverReachBash)
{
    const HeldProvider provider;
    provider.release();
    ChatSession preview(&provider);
    preview.type("echo a\"\"b\x1b[D");
    ASSERT_TRUE(preview.wait_for("echo a\"\"b"));
    std::size_t before = preview.shown().size();
    preview.type(kKey);
    ASSERT_TRUE(preview.wait_for("Ben Chat (preview)", before));

    // Left four times, past the two-byte `é`, and Backspace remove the `x`; End and `a` add to
    // the end; Home, Delete, then `l` replace the first character; Right five times, past `é`
    // again, puts `!` after it.
    preview.type("Lsx -l\xC3\xA9");
    preview.type("\x1b[D\x1b[D\x1b[D\x1b[D\x7f");
    preview.type("\x1b[Fa\x1b[H\x1b[3~l");
    preview.type("\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C!");
    ASSERT_TRUE(preview.wait_for("> ls -l\xC3\xA9!a")) << preview.shown();
    preview.type("\r");
    ASSERT_TRUE(provider.wait_for_requests(1));
    EXPECT_EQ(provider.requests(), std::vector<std::string>{"ls -l\xC3\xA9!a"});

    // Back in the shell, bash's line and cursor are as they were.
    before = preview.shown().size();
    preview.type(kKey);
    ASSERT_TRUE(preview.wait_for(kLeaveScreen, before));
    preview.type("X\r");
    ASSERT_TRUE(preview.wait_for("aXb")) << preview.shown();
    ASSERT_TRUE(preview.finish().has_value());
}

TEST(ChatWithBash, EscapeReturnsToTheSameLineAndChatKeepsItsConversationAndDraft)
{
    ChatSession preview;
    // A line with the cursor moved back one character, between `a""` and `b`.
    preview.type("echo a\"\"b\x1b[D");
    ASSERT_TRUE(preview.wait_for("echo a\"\"b"));
    std::size_t before = preview.shown().size();
    preview.type(kKey);
    ASSERT_TRUE(preview.wait_for("Ben Chat (preview)", before));
    preview.type("first question\r");
    ASSERT_TRUE(preview.wait_for("you: first question"));

    // An arrow key whose bytes arrive in two reads leaves Chat open. Up does nothing in the
    // input.
    before = preview.shown().size();
    preview.type("my dra\x1b");
    preview.type("[A");
    preview.type("ft");
    ASSERT_TRUE(preview.wait_for("> my draft", before)) << preview.shown();
    EXPECT_EQ(preview.shown().find(kLeaveScreen, before), std::string::npos);

    // Escape alone returns to the shell, with its line and cursor as they were.
    before = preview.shown().size();
    preview.type("\x1b");
    ASSERT_TRUE(preview.wait_for(kLeaveScreen, before));
    preview.type("X\r");
    ASSERT_TRUE(preview.wait_for("aXb")) << preview.shown();

    // Reopened, Chat still has the conversation and the unsent draft.
    const std::size_t ran = preview.shown().rfind("aXb");
    ASSERT_TRUE(preview.wait_for("$ ", ran));
    before = preview.shown().size();
    preview.type(kKey);
    ASSERT_TRUE(preview.wait_for("> my draft", before));
    EXPECT_TRUE(contains(std::string_view(preview.shown()).substr(before), "you: first question"));
    ASSERT_TRUE(preview.finish().has_value());
}

TEST(ChatWithBash, HeldInputStaysOutOfBashWhenBashDoesNotConfirm)
{
    ChatSession preview;
    preview.type("echo ke\"\"pt-line");
    ASSERT_TRUE(preview.wait_for("echo ke\"\"pt-line"));

    // Bash cannot read the key, so no activation comes. The hold times out, and the bell says
    // the held keys were discarded.
    ASSERT_EQ(::kill(preview.pid(), SIGSTOP), 0);
    const std::size_t before = preview.shown().size();
    preview.type(std::string(kKey) + std::string(kHeldKeys));
    const bool rang = preview.wait_for("\x07", before);
    ASSERT_EQ(::kill(preview.pid(), SIGCONT), 0);
    ASSERT_TRUE(rang) << "the bell rings";

    // Bash then reads the key and activates, but Ben is no longer holding: it declines. Enter
    // runs the line bash had, and nothing that was held.
    preview.type("\r");
    ASSERT_TRUE(preview.wait_for("kept-line")) << preview.shown();
    ASSERT_TRUE(preview.finish().has_value());
    EXPECT_FALSE(contains(preview.shown(), kHeldKeysRan));
    EXPECT_EQ(preview.shown().find(kEnterScreen), std::string::npos) << "Chat never opened";
}

} // namespace

namespace
{

// The machine fingerprint and Bash's version report (FP-1, FP-4).

std::string version_report(const std::string& hex, std::string_view version)
{
    return std::format("token={};version={}", hex, version);
}

ai::MachineFingerprint platform_fingerprint()
{
    return ai::MachineFingerprint(
        ai::MachineFacts{
            .operating_system = "Linux",
            .distribution = "Ubuntu 24.04",
            .kernel = "6.8.0",
            .architecture = "x86_64",
        });
}

TEST(CoreFingerprint, TheBashVersionIsUnknownUntilBashReportsIt)
{
    Harness harness;
    Core core = harness.core();
    core.set_machine_fingerprint(platform_fingerprint());
    EXPECT_EQ(core.machine_fingerprint(), platform_fingerprint());
    EXPECT_EQ(core.machine_fingerprint().bash_version(), "unknown");

    const std::string hex = harness.hex;
    run(core, {output("$ ", {version_report(hex, "5.2.21(1)-release")}), event::OutputClosed{}});
    EXPECT_EQ(core.machine_fingerprint().bash_version(), "5.2.21(1)-release");
    // The platform facts are kept.
    EXPECT_EQ(core.machine_fingerprint().distribution(), "Ubuntu 24.04");
    // The report is a message, never shown.
    EXPECT_EQ(drain(harness.screen), "$ ");
}

TEST(CoreFingerprint, AReportWithoutTheSessionTokenIsIgnored)
{
    Harness harness;
    Core core = harness.core();
    core.set_machine_fingerprint(platform_fingerprint());
    const std::string forged(harness.hex.size(), '0');
    run(core, {
                  output("", {version_report(forged, "9.9-forged")}),
                  output("", {"version=9.9-no-token"}),
                  event::OutputClosed{},
              });
    EXPECT_EQ(core.machine_fingerprint().bash_version(), "unknown");
}

TEST(CoreFingerprint, OnlyTheFirstReportCounts)
{
    Harness harness;
    Core core = harness.core();
    const std::string hex = harness.hex;
    run(core, {
                  output("", {version_report(hex, "5.2.21(1)-release")}),
                  // Later reports, even with the token, as a user's command could print one.
                  output("", {version_report(hex, "9.9-second")}),
                  output("", {version_report(hex, "bad value")}),
                  event::OutputClosed{},
              });
    EXPECT_EQ(core.machine_fingerprint().bash_version(), "5.2.21(1)-release");
}

TEST(CoreFingerprint, AnInvalidFirstReportLeavesTheVersionUnknownForGood)
{
    Harness harness;
    Core core = harness.core();
    const std::string hex = harness.hex;
    run(core, {
                  output("", {version_report(hex, std::string(70, '5'))}),
                  output("", {version_report(hex, "5.2.21(1)-release")}),
                  event::OutputClosed{},
              });
    // Too long: cut to the limit by the fingerprint's own check.
    EXPECT_EQ(core.machine_fingerprint().bash_version(), std::string(ai::kMaxFactLength, '5'));

    Harness second;
    Core other = second.core();
    const std::string second_hex = second.hex;
    run(other, {
                   output("", {version_report(second_hex, "5.2\x7f")}),
                   output("", {version_report(second_hex, "5.2.21(1)-release")}),
                   event::OutputClosed{},
               });
    EXPECT_EQ(other.machine_fingerprint().bash_version(), "unknown");
}

TEST(CoreFingerprint, AnEmptyReportIsNotAReport)
{
    // `version=` with no value is not a version message, so a real one can still follow.
    Harness harness;
    Core core = harness.core();
    const std::string hex = harness.hex;
    run(core, {
                  output("", {version_report(hex, "")}),
                  output("", {version_report(hex, "5.3.0(1)-release")}),
                  event::OutputClosed{},
              });
    EXPECT_EQ(core.machine_fingerprint().bash_version(), "5.3.0(1)-release");
}

// The terminal bell, which the core rings when an AI shortcut request offers nothing.
constexpr std::string_view kBell = "\x07";

// The AI shortcut (D-37). The provider records each command request and answers it with a
// fixed result. While held, each request waits for `release`, or for its own stop, unless
// `Stops::Ignored` makes it wait regardless, as a provider that cannot be interrupted would.
// A request whose stop has been requested returns an error.
enum class Stops
{
    Honoured,
    Ignored,
};

class CommandProvider final : public ai::Provider
{
public:
    explicit CommandProvider(ai::CommandReplyResult result, bool held = false, Stops stops = Stops::Honoured)
        : result_(std::move(result)), held_(held), stops_(stops)
    {
    }

    [[nodiscard]] ai::ReplySource source() const override
    {
        return ai::reply_source::LocalStandIn{};
    }

    // The AI shortcut's tests never ask Chat anything.
    [[nodiscard]] ai::ReplyResult reply(ai::ChatRequest /*request*/) const override
    {
        return std::unexpected(ai::ProviderError{.message = "not used"});
    }

    [[nodiscard]] ai::CommandReplyResult generate_commands(ai::CommandRequest request, std::stop_token stop)
        const override
    {
        std::unique_lock lock(mutex_);
        requests_.push_back(std::move(request));
        changed_.notify_all();
        if (held_)
        {
            const auto released = [this]
            {
                return releases_ > 0;
            };
            if (stops_ == Stops::Honoured)
            {
                changed_.wait_for(lock, stop, support::kWaitLimit, released);
            }
            else
            {
                changed_.wait_for(lock, support::kWaitLimit, released);
            }
            if (releases_ > 0)
            {
                --releases_;
            }
        }
        ++returned_;
        if (stop.stop_requested())
        {
            ++stopped_;
        }
        changed_.notify_all();
        if (stop.stop_requested())
        {
            return std::unexpected(ai::ProviderError{.message = "the request was stopped"});
        }
        return result_;
    }

    // Waits until `count` requests have returned, and returns how many of them had been asked to
    // stop.
    std::optional<int> wait_for_returns(int count) const
    {
        std::unique_lock lock(mutex_);
        if (!changed_.wait_for(
                lock, support::kWaitLimit,
                [&]
                {
                    return returned_ >= count;
                }))
        {
            return std::nullopt;
        }
        return stopped_;
    }

    // Lets one waiting or future request return.
    void release() const
    {
        const std::scoped_lock lock(mutex_);
        ++releases_;
        changed_.notify_all();
    }

    // Waits until `count` requests have arrived.
    bool wait_for_requests(std::size_t count) const
    {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(
            lock, support::kWaitLimit,
            [&]
            {
                return requests_.size() >= count;
            });
    }

    [[nodiscard]] std::vector<ai::CommandRequest> requests() const
    {
        const std::scoped_lock lock(mutex_);
        return requests_;
    }

private:
    ai::CommandReplyResult result_;
    bool held_;
    Stops stops_;
    mutable std::mutex mutex_;
    // `_any`, to wait for a stop as well.
    mutable std::condition_variable_any changed_;
    mutable std::vector<ai::CommandRequest> requests_;
    mutable int releases_ = 0;
    mutable int returned_ = 0;
    mutable int stopped_ = 0;
};

// A successful reply with `commands`, each a command and its description.
ai::CommandReplyResult commands_reply(std::vector<ai::CommandSuggestion> commands)
{
    return ai::CommandReply{
        .source = ai::reply_source::LocalStandIn{},
        .outcome = ai::command_reply::Success{.commands = std::move(commands)},
    };
}

// `bytes`, two lower-case hexadecimal digits a byte, as the integration script encodes a line.
std::string to_hex(std::string_view bytes)
{
    std::string hex;
    for (const char byte : bytes)
    {
        hex += std::format("{:02x}", static_cast<unsigned char>(byte));
    }
    return hex;
}

// Suggestion `command` with `description`, which must pass `CommandLine`.
Suggestion suggestion(std::string_view command, std::string description)
{
    return Suggestion{.command = CommandLine::create(command).value(), .description = std::move(description)};
}

// Plays bash through an AI shortcut at the prompt that bash confirms with `line`, as activation
// `id`. `typed` is what the user typed, the shortcut included.
void ask(LiveCore& core, int id, std::string_view typed, std::string_view line)
{
    core.push(output("$ ", {core.message("ask-available"), core.message("prompt")}));
    core.type(typed);
    core.push(output("", {core.message(std::format("activate;id={}", id))}));
    core.push(output("", {core.message(std::format("focused;id={};line={};point={}", id, to_hex(line), line.size()))}));
}

// Types `probe` until it reaches bash, which shows that keys are forwarded again, and returns
// everything sent to bash meanwhile.
std::string sent_until_forwarded(LiveCore& core, char probe = 'z')
{
    std::string sent;
    const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
    while (sent.find(probe) == std::string::npos && std::chrono::steady_clock::now() < deadline)
    {
        core.type(std::string(1, probe));
        sent += core.sent_to_bash(50ms);
    }
    return sent;
}

// A `place` command the core wrote to the command pipe: `<token> place <request> <expiry>
// <expected hex> <command hex>`.
struct PlaceCommand
{
    std::string request;
    std::uint64_t expiry = 0;
    std::string expected;
    std::string command;
};

// Waits until the core has written `count` place commands, and returns the last.
std::optional<PlaceCommand> wait_for_place(const LiveCore& core, std::size_t count = 1)
{
    const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
    while (std::chrono::steady_clock::now() < deadline)
    {
        const std::string answers = core.answers();
        std::size_t found = 0;
        std::size_t last = std::string::npos;
        for (std::size_t at = answers.find(" place "); at != std::string::npos; at = answers.find(" place ", at + 1))
        {
            ++found;
            last = at;
        }
        if (found >= count)
        {
            std::istringstream fields(answers.substr(last, answers.find('\n', last) - last));
            std::string kind;
            PlaceCommand place;
            fields >> kind >> place.request >> place.expiry >> place.expected >> place.command;
            return place;
        }
        std::this_thread::sleep_for(10ms);
    }
    return std::nullopt;
}

// Plays bash's reply to `place`: `outcome`, in editing mode `mode`, leaving `line`.
void reply_to_place(
    LiveCore& core,
    const PlaceCommand& place,
    std::string_view outcome,
    std::string_view line,
    std::string_view mode = "emacs")
{
    core.push(output(
        "", {core.message(
                std::format(
                    "placement;request={};outcome={};mode={};line={};point={}", place.request, outcome, mode,
                    to_hex(line), line.size()))}));
}

// Waits for the core's `count`th placement, checks that it places `command` over `line`, and
// plays bash's acknowledgement.
void acknowledge_placement(LiveCore& core, std::string_view line, std::string_view command, std::size_t count = 1)
{
    const std::optional<PlaceCommand> place = wait_for_place(core, count);
    ASSERT_TRUE(place) << core.answers();
    EXPECT_EQ(place->expected, to_hex(line));
    EXPECT_EQ(place->command, to_hex(command));
    reply_to_place(core, *place, "placed", command);
}

TEST(AskCore, TheConfirmedLineIsSentUnchangedWithTheFingerprintAndTheShortcutNeverReachesBash)
{
    const CommandProvider provider(commands_reply(
        {{.command = "ls -lt", .description = "Newest first"},
         {.command = "printf '\x1b[2J'", .description = "Not placeable: an escape character"}}));
    LiveCore core(&provider);
    // Text, the shortcut, and keys after it, in one read.
    ask(core, 1, "list files\0held\r"s, "list files");
    ASSERT_TRUE(provider.wait_for_requests(1));
    acknowledge_placement(core, "list files", "ls -lt");
    const std::string sent = sent_until_forwarded(core);
    core.push(event::OutputClosed{});
    core.finish();

    const std::vector<ai::CommandRequest> requests = provider.requests();
    ASSERT_EQ(requests.size(), 1U);
    EXPECT_EQ(requests[0].line(), "list files");
    EXPECT_EQ(requests[0].fingerprint(), ai::MachineFingerprint()) << "the session's fingerprint, here unknown";
    // The shortcut's sequence, then the replace key that makes bash take the placement.
    EXPECT_EQ(sent, "list files\x18\x06\x18\x02z") << ::testing::PrintToString(sent);
    EXPECT_NE(core.answers().find(" focus 1\n"), std::string::npos);
    // Only the placeable command is kept, and the first is placed, never executed.
    EXPECT_EQ(
        core.ask_outcome(),
        std::optional<AskOutcome>(ask_outcome::Suggested{.suggestions = {suggestion("ls -lt", "Newest first")}}));
    EXPECT_EQ(
        core.placement_outcome(), std::optional<PlacementOutcome>(placement_outcome::Placed{.command = "ls -lt"}));
    EXPECT_EQ(core.answers().find(" replace "), std::string::npos) << "never an unconditional replace";
    EXPECT_EQ(core.shown().find(kBell), std::string::npos) << "a placeable command rings no bell";
}

TEST(AskCore, KeysTypedWhileTheRequestIsPendingAreDiscardedEnterIncluded)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}), true);
    LiveCore core(&provider);
    ask(core, 1, "ls\0"s, "ls");
    ASSERT_TRUE(provider.wait_for_requests(1));
    // Typed, pasted and Enter: none of it reaches bash, then or later.
    core.type("rm -rf /tmp/x\r");
    core.type("\x1b[200~pasted\r\x1b[201~");
    core.type("\x03\x04\0"s);
    EXPECT_EQ(core.sent_to_bash(300ms), "ls\x18\x06");
    provider.release();
    // Discarded until bash has acknowledged the placement, too.
    ASSERT_TRUE(wait_for_place(core));
    core.type("echo typed while placing\r");
    acknowledge_placement(core, "ls", "ls");
    const std::string after = sent_until_forwarded(core);
    EXPECT_EQ(after.find("typed"), std::string::npos) << ::testing::PrintToString(after);
    EXPECT_EQ(after.find("rm"), std::string::npos) << ::testing::PrintToString(after);
    EXPECT_EQ(after.find("pasted"), std::string::npos);
    EXPECT_EQ(after.find('\r'), std::string::npos);
    EXPECT_EQ(after.find('\x03'), std::string::npos);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

TEST(AskCore, ALineThatCannotBeSentRingsTheBellAndSendsNothing)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    const std::pair<std::string, RequestLineError> lines[] = {
        {"", RequestLineError::Blank},
        {"   ", RequestLineError::Blank},
        {std::string(kMaxRequestCharacters + 1, 'a'), RequestLineError::TooLong},
        {"ls \xff", RequestLineError::InvalidUtf8},
        {"ls\tx", RequestLineError::ProhibitedCharacter},
        {"ls \x1b[2J", RequestLineError::ProhibitedCharacter},
    };
    for (const auto& [line, error] : lines)
    {
        LiveCore core(&provider);
        ask(core, 1, "\0"s, line);
        ASSERT_TRUE(core.wait_for(kBell)) << ::testing::PrintToString(line);
        core.push(event::OutputClosed{});
        core.finish();
        EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Refused{.error = error}));
    }
    EXPECT_TRUE(provider.requests().empty()) << "nothing was sent";
}

TEST(AskCore, NothingToPlaceRingsTheBellAndTheLineStays)
{
    struct Case
    {
        ai::CommandReplyResult reply;
        AskOutcome outcome;
        // The status below the prompt (SUG-7).
        std::string_view status;
    };
    const Case cases[] = {
        {std::unexpected(ai::ProviderError{.message = "could not reach Anthropic"}),
         ask_outcome::Failed{.message = "could not reach Anthropic"}, "The request failed: could not reach Anthropic"},
        // The reason is the AI's, untrusted: what could move the cursor is dropped.
        {ai::CommandReply{
             .source = ai::reply_source::LocalStandIn{},
             .outcome = ai::command_reply::Unable{.reason = "Which \x1b[2Jdirectory?\r\n"}},
         ask_outcome::Unable{.reason = "Which \x1b[2Jdirectory?\r\n"},
         "No command suggested: Which [2Jdirectory?\033[39m"},
        // Every command fails `CommandLine`: the request is kept as it was (AIR-6).
        {commands_reply(
             {{.command = "ls\nrm -rf ~", .description = "Two lines"},
              {.command = std::string(5000, 'x'), .description = "Too long"}}),
         ask_outcome::Suggested{.suggestions = {}}, "No suggested command could be placed."},
    };
    for (const Case& test : cases)
    {
        const CommandProvider provider(test.reply);
        LiveCore core(&provider);
        ask(core, 1, "list files\0"s, "list files");
        ASSERT_TRUE(core.wait_for(kBell));
        ASSERT_TRUE(core.wait_for(test.status)) << ::testing::PrintToString(core.shown());
        core.push(event::OutputClosed{});
        core.finish();
        EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(test.outcome));
        EXPECT_EQ(core.answers().find(" place "), std::string::npos) << "the line is never touched";
        EXPECT_EQ(core.placement_outcome(), std::nullopt);
    }
}

TEST(AskCore, AConflictIsRecordedAndTheShortcutThenReachesBashUnchanged)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    LiveCore core(&provider);
    core.push(output("$ ", {core.message("ask-conflict"), core.message("prompt")}));
    core.type("a\0b"s);
    EXPECT_EQ(core.sent_to_bash(300ms), "a\0b"s);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_TRUE(core.ask_conflict());
    EXPECT_EQ(core.ask_outcome(), std::nullopt);
    EXPECT_TRUE(provider.requests().empty());
}

TEST(AskCore, AltEnterIsTheShortcutOnlyWhenConfigured)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    LiveCore core(&provider, nullptr, {}, AiShortcut::AltEnter);
    ask(core, 1, "list files\x1b\r", "list files");
    ASSERT_TRUE(provider.wait_for_requests(1));
    acknowledge_placement(core, "list files", "ls");
    const std::string sent = sent_until_forwarded(core);
    EXPECT_TRUE(sent.starts_with("list files\x18\x06")) << ::testing::PrintToString(sent);
    EXPECT_EQ(sent.find('\r'), std::string::npos) << "Enter never reaches bash";
    // Ctrl+Space is then an ordinary key.
    core.type("\0"s);
    EXPECT_EQ(core.sent_to_bash(), "\0"s);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

// What removing the thinking line writes (`ThinkingLine::hide`).
constexpr std::string_view kThinkingRemoved = "\033D\033M\0337\033D\r\033[J\0338";

// Plays bash through a confirmed AI shortcut for `line`, as activation `id`, and waits until
// the provider has the request and the thinking line is shown.
void ask_and_wait(LiveCore& core, const CommandProvider& provider, int id, std::string_view line)
{
    const std::size_t before = core.shown().size();
    ask(core, id, std::string(line) + "\0"s, line);
    ASSERT_TRUE(provider.wait_for_requests(static_cast<std::size_t>(id)));
    ASSERT_TRUE(core.wait_for(kThinkingText, before)) << core.shown();
}

TEST(AskCore, TheThinkingLineIsShownWhilePendingAndRemovedWhenTheReplyComes)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lS", .description = "Largest first"}}), true);
    LiveCore core(&provider);
    ask_and_wait(core, provider, 1, "show me the largest files");
    const std::size_t shown_at = core.shown().rfind(kThinkingText);
    provider.release();
    // Still shown while bash places the command.
    const std::optional<PlaceCommand> place = wait_for_place(core);
    ASSERT_TRUE(place);
    core.watch(100ms);
    EXPECT_EQ(core.shown().find(kThinkingRemoved, shown_at), std::string::npos) << "kept until acknowledged";
    reply_to_place(core, *place, "placed", "ls -lS");
    ASSERT_TRUE(core.wait_for(kThinkingRemoved, shown_at)) << core.shown();
    const std::string sent = sent_until_forwarded(core);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(core.shown().find(kThinkingText, shown_at + 1), std::string::npos) << "not drawn again";
    EXPECT_EQ(core.shown().find(kBell), std::string::npos);
    EXPECT_TRUE(std::holds_alternative<ask_outcome::Suggested>(core.ask_outcome().value()));
    EXPECT_EQ(
        core.placement_outcome(), std::optional<PlacementOutcome>(placement_outcome::Placed{.command = "ls -lS"}));
}

TEST(AskCore, AnErrorOrATimeoutRemovesTheThinkingLineAndRingsTheBell)
{
    for (const char* message :
         {"could not reach Anthropic: Could not resolve host", "no reply from Anthropic within 60 seconds"})
    {
        const CommandProvider provider(std::unexpected(ai::ProviderError{.message = message}), true);
        LiveCore core(&provider);
        ask_and_wait(core, provider, 1, "list files");
        const std::size_t shown_at = core.shown().size();
        provider.release();
        ASSERT_TRUE(core.wait_for(kBell, shown_at)) << message;
        core.push(event::OutputClosed{});
        core.finish();
        const std::size_t removed = core.shown().find(kThinkingRemoved, shown_at);
        ASSERT_NE(removed, std::string::npos) << message;
        EXPECT_LT(removed, core.shown().find(kBell, shown_at)) << "removed before the bell";
        EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Failed{.message = message}));
    }
}

TEST(AskCore, EscapeCancelsAtOnceStopsTheRequestAndKeysReachBashAgain)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lS", .description = "Largest first"}}), true);
    LiveCore core(&provider);
    ask_and_wait(core, provider, 1, "show me the largest files");
    const std::size_t shown_at = core.shown().size();
    core.type("\x1b");
    ASSERT_TRUE(core.wait_for(kThinkingRemoved, shown_at)) << core.shown();
    EXPECT_EQ(provider.wait_for_returns(1), 1) << "the provider was asked to stop";
    const std::string sent = core.sent_to_bash(50ms) + sent_until_forwarded(core);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(sent, "show me the largest files\x18\x06z") << ::testing::PrintToString(sent);
    EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Cancelled{}));
    EXPECT_EQ(core.shown().find(kBell), std::string::npos) << "a cancel rings no bell";
    EXPECT_EQ(core.answers().find(" replace "), std::string::npos);
}

TEST(AskCore, ALateReplyAfterCancellingIsIgnored)
{
    // The provider cannot be interrupted: its reply comes after the cancel.
    const CommandProvider provider(
        commands_reply({{.command = "ls -lS", .description = "Largest first"}}), true, Stops::Ignored);
    LiveCore core(&provider);
    ask_and_wait(core, provider, 1, "show me the largest files");
    core.type("\x1b");
    ASSERT_TRUE(core.wait_for(kThinkingRemoved));
    const std::size_t cancelled_at = core.shown().size();
    provider.release();
    ASSERT_EQ(provider.wait_for_returns(1), 1);
    // Typed after the late reply: forwarded as usual.
    const std::string sent = sent_until_forwarded(core);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(sent.find('\x1b'), std::string::npos) << "Escape never reaches bash";
    EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Cancelled{}));
    EXPECT_EQ(core.shown().find(kThinkingText, cancelled_at), std::string::npos);
    EXPECT_EQ(core.shown().find(kBell), std::string::npos);
}

TEST(AskCore, ANewRequestStartsAtOnceWhileACancelledOneIsStillEnding)
{
    const CommandProvider provider(
        commands_reply({{.command = "ls -lS", .description = "Largest first"}}), true, Stops::Ignored);
    LiveCore core(&provider);
    ask_and_wait(core, provider, 1, "show me the largest files");
    core.type("\x1b");
    ASSERT_TRUE(core.wait_for(kThinkingRemoved));
    // The first request still waits in the provider. The second must not wait for it.
    const auto started = std::chrono::steady_clock::now();
    ask_and_wait(core, provider, 2, "show me the largest files");
    EXPECT_LT(std::chrono::steady_clock::now() - started, 2s) << "the core never waits for a cancelled request";
    provider.release();
    provider.release();
    ASSERT_EQ(provider.wait_for_returns(2), 1) << "only the first was asked to stop";
    acknowledge_placement(core, "show me the largest files", "ls -lS");
    const std::string sent = sent_until_forwarded(core);
    EXPECT_EQ(core.answers().find(" place ", core.answers().find(" place ") + 1), std::string::npos)
        << "placed once, for the second request";
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 2U);
    // The second request's reply counts; the first's does not.
    EXPECT_EQ(
        core.ask_outcome(),
        std::optional<AskOutcome>(ask_outcome::Suggested{.suggestions = {suggestion("ls -lS", "Largest first")}}));
}

TEST(AskCore, RepeatedCancellingLeavesTheShortcutWorkingAndRingsNoBell)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lS", .description = "Largest first"}}), true);
    LiveCore core(&provider);
    for (int id = 1; id <= 3; ++id)
    {
        ask_and_wait(core, provider, id, "show me the largest files");
        const std::size_t shown_at = core.shown().size();
        core.type("\x1b");
        ASSERT_TRUE(core.wait_for(kThinkingRemoved, shown_at)) << id;
        ASSERT_EQ(provider.wait_for_returns(id), id);
        // Escape again, with nothing pending: an ordinary key for bash.
        core.type("\x1b");
        EXPECT_EQ(core.sent_to_bash(), "show me the largest files\x18\x06\x1b") << id;
    }
    provider.release();
    ask_and_wait(core, provider, 4, "show me the largest files");
    ASSERT_EQ(provider.wait_for_returns(4), 3);
    acknowledge_placement(core, "show me the largest files", "ls -lS");
    const std::string sent = sent_until_forwarded(core);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 4U);
    EXPECT_TRUE(std::holds_alternative<ask_outcome::Suggested>(core.ask_outcome().value()));
    EXPECT_EQ(core.shown().find(kBell), std::string::npos);
}

TEST(AskCore, WhicheverOfEscapeAndTheReplyComesFirstDecides)
{
    const ai::CommandReplyResult reply = commands_reply({{.command = "ls -lS", .description = "Largest first"}});
    for (const bool reply_first : {true, false})
    {
        // The provider's own reply is held back; the test queues one for the request instead.
        const CommandProvider provider(reply, true);
        LiveCore core(&provider);
        ask_and_wait(core, provider, 1, "list files");
        if (reply_first)
        {
            core.push(event::CommandReply{.id = 1, .result = reply});
            core.type("\x1b");
            // The placement has been sent and cannot be taken back: Escape is discarded.
            acknowledge_placement(core, "list files", "ls -lS");
        }
        else
        {
            core.type("\x1b");
            core.push(event::CommandReply{.id = 1, .result = reply});
        }
        const std::string sent = core.sent_to_bash(50ms) + sent_until_forwarded(core);
        provider.release();
        core.push(event::OutputClosed{});
        core.finish();
        if (reply_first)
        {
            EXPECT_TRUE(std::holds_alternative<ask_outcome::Suggested>(core.ask_outcome().value()));
            EXPECT_EQ(sent, "list files\x18\x06\x18\x02z") << ::testing::PrintToString(sent);
            EXPECT_TRUE(std::holds_alternative<placement_outcome::Placed>(core.placement_outcome().value()));
        }
        else
        {
            EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Cancelled{}));
            EXPECT_EQ(sent, "list files\x18\x06z") << ::testing::PrintToString(sent);
            EXPECT_EQ(core.answers().find(" place "), std::string::npos);
        }
    }
}

TEST(AskCore, EscapeRacingARealReplyHasOneConsistentOutcome)
{
    // The reply comes at once, on the worker thread, while Escape follows the confirmation.
    for (int round = 0; round < 25; ++round)
    {
        const CommandProvider provider(commands_reply({{.command = "ls -lS", .description = "Largest first"}}));
        LiveCore core(&provider);
        ask(core, 1, "list files\0"s, "list files");
        core.type("\x1b");
        // Types until a key reaches bash, acknowledging the placement if one is sent.
        std::string sent;
        bool acknowledged = false;
        const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
        while (sent.find('z') == std::string::npos && std::chrono::steady_clock::now() < deadline)
        {
            if (!acknowledged && sent.find("\x18\x02") != std::string::npos)
            {
                acknowledge_placement(core, "list files", "ls -lS");
                acknowledged = true;
            }
            core.type("z");
            sent += core.sent_to_bash(50ms);
        }
        core.push(event::OutputClosed{});
        core.finish();
        const AskOutcome outcome = core.ask_outcome().value();
        // Either the reply came first and Escape was discarded while the command was placed, or
        // Escape cancelled and the reply was ignored. Nothing else; Escape never reaches bash.
        if (std::holds_alternative<ask_outcome::Cancelled>(outcome))
        {
            EXPECT_EQ(sent, "list files\x18\x06z") << round;
            EXPECT_EQ(core.answers().find(" place "), std::string::npos) << round;
        }
        else
        {
            EXPECT_TRUE(std::holds_alternative<ask_outcome::Suggested>(outcome)) << round;
            EXPECT_EQ(sent, "list files\x18\x06\x18\x02z") << round;
            EXPECT_TRUE(acknowledged) << round;
        }
        EXPECT_EQ(core.shown().find(kBell), std::string::npos) << round;
    }
}

TEST(AskCore, EscapeWhileBashConfirmsCancelsBeforeAnythingIsSent)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    LiveCore core(&provider);
    // Escape is held with the keys after the shortcut, until bash confirms.
    ask(core, 1, "list files\0\x1b"s, "list files");
    const std::string sent = sent_until_forwarded(core);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(sent, "list files\x18\x06z") << ::testing::PrintToString(sent);
    EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Cancelled{}));
    EXPECT_TRUE(provider.requests().empty());
    EXPECT_EQ(core.shown().find(kThinkingText), std::string::npos);
}

TEST(AskCore, KeySequencesAndPastesWhilePendingAreDiscardedWithoutCancelling)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}), true);
    LiveCore core(&provider);
    ask_and_wait(core, provider, 1, "list files");
    // An arrow, Alt+F, and Escape inside a paste: none of them is a lone Escape.
    core.type("\x1b[A");
    core.type(
        "\x1b"
        "f");
    core.type("\x1b[200~text\x1b");
    core.type("more\x1b[201~");
    EXPECT_EQ(core.sent_to_bash(300ms), "list files\x18\x06");
    provider.release();
    ASSERT_EQ(provider.wait_for_returns(1), 0) << "not cancelled";
    acknowledge_placement(core, "list files", "ls");
    const std::string sent = sent_until_forwarded(core);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(sent.find('\x1b'), std::string::npos) << ::testing::PrintToString(sent);
    EXPECT_TRUE(std::holds_alternative<ask_outcome::Suggested>(core.ask_outcome().value()));
}

TEST(AskCore, BashOutputWhilePendingIsShownWithTheThinkingLineBelowIt)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}), true);
    LiveCore core(&provider);
    ask_and_wait(core, provider, 1, "list files");
    const std::size_t before = core.shown().size();
    core.push(output("\r\n[1]+  Done   sleep 1\r\n$ list files"));
    ASSERT_TRUE(core.wait_for("Done   sleep 1", before));
    ASSERT_TRUE(core.wait_for(kThinkingText, before)) << "drawn again after the output";
    provider.release();
    ASSERT_EQ(provider.wait_for_returns(1), 0);
    core.push(event::OutputClosed{});
    core.finish();
    const std::string& shown = core.shown();
    const std::size_t removed = shown.find(kThinkingRemoved, before);
    const std::size_t output_at = shown.find("Done   sleep 1", before);
    const std::size_t drawn_again = shown.find(kThinkingText, before);
    EXPECT_LT(removed, output_at) << "removed before the output";
    EXPECT_LT(output_at, drawn_again) << "drawn again after it";
}

TEST(AskCore, AResizeDrawsTheThinkingLineAgainAtTheNewWidth)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}), true);
    LiveCore core(&provider);
    ask_and_wait(core, provider, 1, "list files");
    std::size_t before = core.shown().size();
    core.resize(WindowSize{.rows = 24, .columns = 12});
    // Removed, then drawn cut before the last column.
    ASSERT_TRUE(core.wait_for(std::string(kThinkingRemoved) + "\033D\033M\0337\033D\r\033[2K", before)) << core.shown();
    ASSERT_TRUE(core.wait_for("  Thinking,\033[39m", before)) << core.shown();
    // A single row has no room for it: removed, and drawn again once there is room.
    before = core.shown().size();
    core.resize(WindowSize{.rows = 1, .columns = 80});
    ASSERT_TRUE(core.wait_for(kThinkingRemoved, before));
    before = core.shown().size();
    core.resize(WindowSize{.rows = 24, .columns = 80});
    ASSERT_TRUE(core.wait_for(std::string("  ") + std::string(kThinkingText), before));
    provider.release();
    ASSERT_EQ(provider.wait_for_returns(1), 0);
    const std::size_t replied = core.shown().size();
    acknowledge_placement(core, "list files", "ls");
    ASSERT_TRUE(core.wait_for(kThinkingRemoved, replied));
    // Once the request is over, a resize draws nothing.
    core.resize(WindowSize{.rows = 24, .columns = 60});
    const std::string sent = sent_until_forwarded(core);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(core.shown().find(kThinkingText, replied), std::string::npos);
}

// Plays bash through an AI shortcut for "list files" whose reply is placed as "ls -lt", and
// acknowledged, so the restore window is open.
void ask_and_place(LiveCore& core, const CommandProvider& provider, int id = 1)
{
    ask(core, id, "list files\0"s, "list files");
    ASSERT_TRUE(provider.wait_for_requests(static_cast<std::size_t>(id)));
    acknowledge_placement(core, "list files", "ls -lt", static_cast<std::size_t>(id));
    // The probe that shows keys reach bash again, sent on: the window stays open.
    ASSERT_EQ(sent_until_forwarded(core), "list files\x18\x06\x18\x02z");
}

TEST(AskCore, TheFirstUpOrDownAfterAPlacementPutsTheQuestionBackFirst)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    // Up and Down, in normal and application-cursor form.
    for (const std::string_view arrow : {"\x1b[A", "\x1bOA", "\x1b[B", "\x1bOB"})
    {
        LiveCore core(&provider);
        ask_and_place(core, provider);
        core.type(arrow);
        EXPECT_EQ(core.sent_to_bash(), std::string(readline::kRestoreSequence) + std::string(arrow))
            << "in one write, before the arrow";
        // Only the first: bash has forgotten the question by now.
        core.type(arrow);
        core.type("\x1b[A");
        EXPECT_EQ(core.sent_to_bash(), std::string(arrow) + "\x1b[A");
        core.push(event::OutputClosed{});
        core.finish();
        EXPECT_FALSE(core.restore_window_open());
        EXPECT_EQ(core.shown().find(kBell), std::string::npos);
    }
}

TEST(AskCore, MovingTheCursorOrEditingKeepsTheRestoreWindowBashDecidesWhatWasEdited)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    LiveCore core(&provider);
    ask_and_place(core, provider);
    // Left, a typed character, and an arrow inside a paste: forwarded as they are.
    core.type("\x1b[D");
    core.type("x");
    core.type("\x1b[200~");
    core.type("\x1b[A");
    core.type("\x1b[201~");
    // Two arrows in one read are not Up: forwarded as they are.
    core.type("\x1b[A\x1b[A");
    EXPECT_EQ(core.sent_to_bash(), "\x1b[Dx\x1b[200~\x1b[A\x1b[201~\x1b[A\x1b[A");
    core.type("\x1b[B");
    EXPECT_EQ(core.sent_to_bash(), std::string(readline::kRestoreSequence) + "\x1b[B");
    core.push(event::OutputClosed{});
    core.finish();
}

TEST(AskCore, EnterAPromptACommandStartOrTheShortcutCloseTheRestoreWindow)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    const std::function<void(LiveCore&)> closers[] = {
        [](LiveCore& core)
        {
            core.type("\r");
        },
        [](LiveCore& core)
        {
            core.push(output("", {core.message("start")}));
        },
        [](LiveCore& core)
        {
            core.push(output("$ ", {core.message("prompt")}));
        },
    };
    for (const auto& close : closers)
    {
        LiveCore core(&provider);
        ask_and_place(core, provider);
        close(core);
        core.push(output("$ ", {core.message("prompt")}));
        core.type("\x1b[A");
        const std::string sent = core.sent_to_bash();
        EXPECT_TRUE(sent.ends_with("\x1b[A")) << ::testing::PrintToString(sent);
        EXPECT_EQ(sent.find(readline::kRestoreSequence), std::string::npos) << ::testing::PrintToString(sent);
        core.push(event::OutputClosed{});
        core.finish();
    }
    {
        // A new request: bash forgets the question when the shortcut reaches it.
        const CommandProvider unable(
            ai::CommandReply{
                .source = ai::reply_source::LocalStandIn{}, .outcome = ai::command_reply::Unable{.reason = "No."}});
        LiveCore core(&unable);
        core.push(output("$ ", {core.message("ask-available"), core.message("prompt")}));
        ask(core, 1, "list files\0"s, "list files");
        ASSERT_TRUE(core.wait_for("No command suggested"));
        core.type("\x1b[A");
        EXPECT_EQ(core.sent_to_bash(), "list files\x18\x06\x1b[A");
        core.push(event::OutputClosed{});
        core.finish();
        EXPECT_FALSE(core.restore_window_open());
    }
}

TEST(AskCore, ARefusedPlacementRingsTheBellShowsWhyAndKeepsTheLine)
{
    const std::pair<std::string_view, std::string_view> refusals[] = {
        {"changed", "The line changed, so the suggestion was not placed."},
        {"typing", "Keys were typed, so the suggestion was not placed."},
        {"expired", "The suggestion was not placed."},
    };
    for (const auto& [outcome, status] : refusals)
    {
        const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
        LiveCore core(&provider);
        ask(core, 1, "list files\0"s, "list files");
        const std::optional<PlaceCommand> place = wait_for_place(core);
        ASSERT_TRUE(place);
        reply_to_place(core, *place, outcome, "list files edited");
        ASSERT_TRUE(core.wait_for(kBell)) << outcome;
        ASSERT_TRUE(core.wait_for(status)) << outcome;
        // No restore: there is no suggestion to replace.
        core.type("\x1b[A");
        EXPECT_EQ(core.sent_to_bash(), "list files\x18\x06\x18\x02\x1b[A");
        core.push(event::OutputClosed{});
        core.finish();
        EXPECT_TRUE(std::holds_alternative<placement_outcome::Refused>(core.placement_outcome().value())) << outcome;
    }
}

TEST(AskCore, AnUnconfirmedPlacementIsReportedNotRetriedAndSuspendsPlacements)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    LiveCore core(&provider);
    ask(core, 1, "list files\0"s, "list files");
    ASSERT_TRUE(wait_for_place(core));
    // Bash never replies.
    ASSERT_TRUE(core.wait_for("Placement not confirmed.")) << core.shown();
    EXPECT_NE(core.shown().find(kBell), std::string::npos);
    EXPECT_EQ(sent_until_forwarded(core), "list files\x18\x06\x18\x02z") << "keys reach bash again";
    // A late acknowledgement changes nothing.
    reply_to_place(core, *wait_for_place(core), "placed", "ls -lt");
    // The next request is answered, but nothing more is sent to bash's line.
    const std::size_t before = core.shown().size();
    ask(core, 2, "list files\0"s, "list files");
    ASSERT_TRUE(core.wait_for("line requests are suspended", before)) << core.shown().substr(before);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 2U);
    EXPECT_TRUE(std::holds_alternative<placement_outcome::NotSent>(core.placement_outcome().value()));
    EXPECT_EQ(core.answers().find(" place ", core.answers().find(" place ") + 1), std::string::npos) << "never retried";
    EXPECT_FALSE(core.restore_window_open());
}

TEST(AskCore, NothingIsPlacedOnceBashHasLeftThePromptTheRequestCameFrom)
{
    for (const std::string_view message : {"start", "prompt"})
    {
        const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}), true);
        LiveCore core(&provider);
        ask_and_wait(core, provider, 1, "list files");
        core.push(output("", {core.message(message)}));
        if (message == "start")
        {
            core.push(output("$ ", {core.message("prompt")}));
        }
        provider.release();
        ASSERT_TRUE(core.wait_for("The suggestion was not placed")) << message;
        core.push(event::OutputClosed{});
        core.finish();
        EXPECT_EQ(core.answers().find(" place "), std::string::npos) << message;
        EXPECT_TRUE(std::holds_alternative<placement_outcome::NotSent>(core.placement_outcome().value()));
    }
}

TEST(AskCore, AStatusFollowsBashsOutputAtThePromptUntilAKeyIsTyped)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    LiveCore core(&provider);
    ask(core, 1, "list files\0"s, "list files");
    reply_to_place(core, *wait_for_place(core), "changed", "list files");
    constexpr std::string_view kStatus = "The line changed, so the suggestion was not placed.";
    ASSERT_TRUE(core.wait_for(kStatus));
    // Readline's redraw after bash's handler: the status is drawn again below it.
    std::size_t before = core.shown().size();
    core.push(output("\r$ list files"));
    ASSERT_TRUE(core.wait_for("$ list files", before));
    ASSERT_TRUE(core.wait_for(kStatus, before)) << "drawn again";
    EXPECT_LT(core.shown().find("$ list files", before), core.shown().find(kStatus, before));
    // A key: its echo removes the status, for good.
    core.type("a");
    before = core.shown().size();
    core.push(output("a"));
    ASSERT_TRUE(core.wait_for("a", before));
    core.watch(200ms);
    EXPECT_EQ(core.shown().find(kStatus, before), std::string::npos);
    core.push(event::OutputClosed{});
    core.finish();
}

// A core with bash, as `run` sets it up, with the AI shortcut configured and requests
// answered by `provider`.
class AskSession
{
public:
    explicit AskSession(
        const ai::Provider& provider,
        const std::optional<std::string>& bashrc = std::nullopt,
        AiShortcut shortcut = AiShortcut::CtrlSpace)
        : dir_(SessionDir::create().value()), fifo_(dir_.create_pipe().value()), home_(support::make_home(dir_, bashrc))
    {
        enlarge(screen_);
        SessionToken token = SessionToken::generate().value();
        const std::filesystem::path script =
            dir_.create_private_file("readline-integration.bash", kIntegrationScript).value();
        ChildCommand command = support::bash_in(home_);
        command.arguments = {"--init-file", script.string()};
        command.environment.insert_or_assign("BEN_COMMAND_FIFO", fifo_.string());
        command.environment.erase("BEN_ACTIVATION");
        command.environment.insert_or_assign("BEN_AI_SHORTCUT", std::string(ai_shortcut_name(shortcut)));
        support::deliver_token(token, dir_, command);
        session_.emplace(ShellSession::spawn(WindowSize{.rows = 24, .columns = 80}, command).value());
        output_ = start_output_reader(session_->master(), events_, stop_.descriptor());
        core_ = std::jthread(
            [this, &provider, shortcut, token = std::move(token),
             pty = PtyWriter::start(session_->master()).value()]() mutable
            {
                {
                    Core core(std::move(pty), screen_.write_end.get(), std::move(token), readline::LineAccess(fifo_));
                    core.set_assistant(Assistant{.provider = &provider, .replies = events_});
                    core.set_ai_shortcut(shortcut);
                    core.set_screen_size(
                        [this]
                        {
                            return size_.load();
                        });
                    result_ = core.run(events_);
                    ask_outcome_ = core.ask_outcome();
                    ask_conflict_ = core.ask_conflict();
                    placement_outcome_ = core.placement_outcome();
                    restore_window_open_ = core.restore_window_open();
                    events_.close();
                }
                finished_ = true;
            });
        EXPECT_TRUE(wait_for("$ ")) << "bash should show its prompt: " << shown_;
    }

    AskSession(const AskSession&) = delete;
    AskSession& operator=(const AskSession&) = delete;

    ~AskSession()
    {
        session_->terminate();
        events_.close();
        stop_.raise();
    }

    void type(std::string_view keys)
    {
        ASSERT_TRUE(events_.push(event::Input{.bytes = std::string(keys)}));
    }

    // Waits until `text` appears on the screen after everything shown before `from`.
    bool wait_for(std::string_view text, std::size_t from = 0)
    {
        return wait_on_screen(screen_, shown_, text, from);
    }

    // Resizes bash's terminal, which signals bash, and the size the core reads, as Ben's
    // signal watcher and the terminal would.
    void resize(WindowSize size)
    {
        size_.store(size);
        session_->resize(size);
    }

    // Reads the screen for `duration`.
    void watch(std::chrono::milliseconds duration)
    {
        shown_ += drain(screen_, 0, duration);
    }

    // Presses Enter until `text` appears: Enter is discarded while a request is pending, and
    // runs the line once the reply has come.
    bool enter_until(std::string_view text)
    {
        const std::size_t from = shown_.size();
        const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
        while (shown_.find(text, from) == std::string::npos && std::chrono::steady_clock::now() < deadline)
        {
            type("\r");
            watch(100ms);
        }
        return shown_.find(text, from) != std::string::npos;
    }

    // Stops bash, then waits for the core to end, as `run` does on exit.
    void finish()
    {
        session_->terminate();
        const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
        while (!finished_ && std::chrono::steady_clock::now() < deadline)
        {
            shown_ += drain(screen_, 0, 20ms);
        }
        core_.join();
        shown_ += drain(screen_, 0, 20ms);
    }

    [[nodiscard]] const std::string& shown() const
    {
        return shown_;
    }
    [[nodiscard]] const std::optional<AskOutcome>& ask_outcome() const
    {
        return ask_outcome_;
    }
    [[nodiscard]] bool ask_conflict() const
    {
        return ask_conflict_;
    }
    // How the last placement ended, and whether the restore window was still open, once the
    // core has finished.
    [[nodiscard]] const std::optional<PlacementOutcome>& placement_outcome() const
    {
        return placement_outcome_;
    }
    [[nodiscard]] bool restore_window_open() const
    {
        return restore_window_open_;
    }

private:
    SessionDir dir_;
    std::filesystem::path fifo_;
    std::filesystem::path home_;
    // Declared after the directory, so bash is stopped before the directory is removed.
    std::optional<ShellSession> session_;
    Pipe screen_ = make_pipe();
    EventQueue events_{kEventCapacity};
    StopSignal stop_ = StopSignal::create().value();
    std::string shown_;
    std::optional<std::expected<void, IoError>> result_;
    std::optional<AskOutcome> ask_outcome_;
    bool ask_conflict_ = false;
    std::optional<PlacementOutcome> placement_outcome_;
    bool restore_window_open_ = false;
    std::atomic<WindowSize> size_ = WindowSize{.rows = 24, .columns = 80};
    std::atomic<bool> finished_ = false;
    // Declared last, so both threads are joined before the members they use are destroyed.
    std::jthread output_;
    std::jthread core_;
};

// The request typed at the prompt. The quotes keep the typed text from matching
// `kAskedLineRan`, which only running it would display.
constexpr std::string_view kAskedLine = "echo as\"\"ked-line";
constexpr std::string_view kAskedLineRan = "asked-line";
// The command the provider suggests, and what running it displays, likewise.
constexpr std::string_view kSuggested = "echo sug\"\"gested-command";
constexpr std::string_view kSuggestedRan = "suggested-command\r\n";

// A reply whose first command is `kSuggested`.
ai::CommandReplyResult suggested_reply()
{
    return commands_reply(
        {{.command = std::string(kSuggested), .description = "Shows a marker"},
         {.command = "ls", .description = "Second"}});
}

// Long enough for bash to have run a line it was given.
constexpr std::chrono::milliseconds kRunWait = 500ms;

TEST(AskWithBash, CtrlSpaceSendsTheLineAndPlacesTheFirstSuggestionInEveryKeymapAndNeverRunsIt)
{
    struct Case
    {
        const char* name;
        const char* bashrc;
        // Typed between the line and the shortcut, in a read of its own.
        std::string_view before_key;
    };
    const Case cases[] = {
        {"emacs", "set -o emacs\n", ""},
        {"vi-insert", "set -o vi\n", ""},
        // Escape, then the key once readline has left insert mode.
        {"vi-command", "set -o vi\n", "\x1b"},
    };
    for (const Case& test : cases)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, test.bashrc);
        if (test.before_key.empty())
        {
            // The text and the key in one read, as fast typing delivers them.
            session.type(std::string(kAskedLine) + "\0"s);
        }
        else
        {
            session.type(kAskedLine);
            ASSERT_TRUE(session.wait_for(kAskedLine));
            session.type(test.before_key);
            session.watch(800ms);
            session.type("\0"s);
        }
        ASSERT_TRUE(provider.wait_for_requests(1)) << test.name << ": " << session.shown();
        const ai::CommandRequest request = provider.requests().at(0);
        EXPECT_EQ(request.line(), kAskedLine) << test.name;
        // The session's fingerprint, completed by bash's own version report.
        EXPECT_EQ(request.fingerprint().bash_version().find("5."), 0U) << request.fingerprint().bash_version();

        // The first suggestion replaces the request on the line (SUG-1), and nothing runs.
        ASSERT_TRUE(session.wait_for(kSuggested)) << test.name << ": " << session.shown();
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << test.name << ": the line never ran";
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << test.name << ": not executed";
        // Enter runs it as the user's own command.
        EXPECT_TRUE(session.enter_until(kSuggestedRan)) << test.name << ": " << session.shown();
        session.finish();
        EXPECT_EQ(provider.requests().size(), 1U) << test.name;
        EXPECT_TRUE(std::holds_alternative<ask_outcome::Suggested>(session.ask_outcome().value())) << test.name;
        EXPECT_EQ(
            session.placement_outcome(),
            std::optional<PlacementOutcome>(placement_outcome::Placed{.command = std::string(kSuggested)}))
            << test.name;
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << test.name;
    }
}

TEST(AskWithBash, EnterRightAfterTheShortcutIsDiscardedAndRunsNothing)
{
    const CommandProvider provider(suggested_reply(), true);
    AskSession session(provider);
    session.type(std::string(kAskedLine) + "\0\r"s);
    ASSERT_TRUE(provider.wait_for_requests(1));
    // Typed while processing: discarded, never replayed into the placed command (SUG-8).
    session.type("\r");
    session.type(" garbage\r");
    session.watch(kRunWait);
    provider.release();
    ASSERT_TRUE(session.wait_for(kSuggested)) << session.shown();
    session.watch(kRunWait);
    EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << session.shown();
    EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << session.shown();
    EXPECT_TRUE(session.enter_until(kSuggestedRan));
    EXPECT_EQ(session.shown().find("garbage"), std::string::npos) << session.shown();
}

TEST(AskWithBash, RepeatedShortcutsSendTheLineOnceForEachRequest)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider);
    // Twice in one read: the second is held with the keys after the first, and dropped.
    session.type(std::string(kAskedLine) + "\0\0"s);
    ASSERT_TRUE(provider.wait_for_requests(1));
    session.watch(kRunWait);
    EXPECT_EQ(provider.requests().size(), 1U);
    // Again once the reply has come: a new request for the same line.
    const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
    while (provider.requests().size() < 2 && std::chrono::steady_clock::now() < deadline)
    {
        session.type("\0"s);
        session.watch(100ms);
    }
    ASSERT_GE(provider.requests().size(), 2U);
    // The line on bash's prompt by then: the placed suggestion.
    EXPECT_EQ(provider.requests().at(1).line(), kSuggested);
    EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos);
    EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos);
    EXPECT_TRUE(session.enter_until(kSuggestedRan));
}

TEST(AskWithBash, ALineThatCannotBeSentIsKeptAndNothingIsSent)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    {
        // More than 2,000 characters.
        AskSession session(provider);
        const std::string line = "echo lo\"\"ng-line" + std::string(kMaxRequestCharacters, 'x');
        session.type(line);
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kBell)) << "refused with the bell";
        session.finish();
        EXPECT_EQ(
            session.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Refused{.error = RequestLineError::TooLong}));
        EXPECT_EQ(session.shown().find("long-linexxx"), std::string::npos) << "never ran";
    }
    {
        // A tab, typed literally with Ctrl+V.
        AskSession session(provider);
        session.type("echo a\x16\tb");
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kBell));
        session.finish();
        EXPECT_EQ(
            session.ask_outcome(),
            std::optional<AskOutcome>(ask_outcome::Refused{.error = RequestLineError::ProhibitedCharacter}));
    }
    {
        // Nothing typed.
        AskSession session(provider);
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kBell));
        session.finish();
        EXPECT_EQ(
            session.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Refused{.error = RequestLineError::Blank}));
    }
    EXPECT_TRUE(provider.requests().empty());
}

TEST(AskWithBash, ARunningProgramAndAPasteReceiveTheKeyAsItIs)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    AskSession session(provider);
    // A foreground program reads the key itself.
    session.type("cat -v\r");
    ASSERT_TRUE(session.wait_for("cat -v"));
    session.watch(kRunWait);
    session.type("x\0y\r"s);
    EXPECT_TRUE(session.wait_for("x^@y")) << "cat should receive the key: " << session.shown();
    session.type("\x04");
    ASSERT_TRUE(session.wait_for("$ ", session.shown().rfind("x^@y")));
    // Enter and the key in one read: the command that starts receives the key unchanged.
    session.type("cat -v\r\0z\r"s);
    EXPECT_TRUE(session.wait_for("^@z")) << session.shown();
    session.type("\x04");
    // Readline takes a bracketed paste as text.
    session.watch(kRunWait);
    session.type("\x1b[200~echo pa\"\"sted\0x\x1b[201~"s);
    session.watch(kRunWait);
    EXPECT_TRUE(provider.requests().empty()) << "no request from a program or a paste";
}

TEST(AskWithBash, AUserBindingOfTheKeyOrTheSequenceIsKeptAndReported)
{
    const char* bashrcs[] = {
        "bind '\"\\C-@\": \"[user-binding]\"'\n",
        "bind -m vi-insert '\"\\C-@\": \"[user-binding]\"'\nset -o vi\n",
        "bind -m vi-command '\"\\C-x\\C-f\": \"[user-sequence]\"'\n",
        // The restore sequence is Ben's too.
        "bind -m vi-insert '\"\\C-x\\C-n\": \"[user-restore]\"'\n",
    };
    for (const char* bashrc : bashrcs)
    {
        const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
        AskSession session(provider, std::string(bashrc));
        EXPECT_TRUE(session.wait_for("ben: the AI shortcut Ctrl+Space is unavailable")) << session.shown();
        session.type("\0"s);
        if (std::string_view(bashrc).find("[user-binding]") != std::string_view::npos)
        {
            EXPECT_TRUE(session.wait_for("[user-binding]")) << "the user's binding still works";
        }
        session.watch(kRunWait);
        session.finish();
        EXPECT_TRUE(session.ask_conflict()) << bashrc;
        EXPECT_TRUE(provider.requests().empty()) << bashrc;
    }
}

TEST(AskWithBash, TheHandlerIsBoundInEveryKeymapAndTheSettingIsNotPassedOn)
{
    const struct
    {
        AiShortcut shortcut;
        std::string_view key;
    } cases[] = {
        {AiShortcut::CtrlSpace, "\"\\C-@\" \"__ben_ask\""}, {AiShortcut::AltEnter, "\"\\e\\C-m\" \"__ben_ask\""}};
    for (const auto& test : cases)
    {
        const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
        AskSession session(provider, std::nullopt, test.shortcut);
        session.type(
            "bind -m emacs -X; bind -m vi-insert -X; bind -m vi-command -X; echo \"[${BEN_AI_SHORTCUT-unset}]\"\r");
        ASSERT_TRUE(session.wait_for("[unset]")) << session.shown();
        const auto count = [&session](std::string_view text)
        {
            std::size_t found = 0;
            for (std::size_t at = session.shown().find(text); at != std::string::npos;
                 at = session.shown().find(text, at + 1))
            {
                ++found;
            }
            return found;
        };
        EXPECT_EQ(count("\"\\C-x\\C-f\" \"__ben_ask\""), 3U) << session.shown();
        EXPECT_EQ(count("\"\\C-x\\C-n\" \"__ben_restore\""), 3U) << session.shown();
        EXPECT_EQ(count(test.key), 3U) << session.shown();
        session.finish();
    }
}

TEST(AskWithBash, AltEnterSendsTheLineWhenConfiguredAndItsSafetyNetRunsNothing)
{
    for (const char* bashrc : {"set -o emacs\n", "set -o vi\n"})
    {
        const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
        AskSession session(provider, std::string(bashrc), AiShortcut::AltEnter);
        session.type(std::string(kAskedLine) + "\x1b\r");
        ASSERT_TRUE(provider.wait_for_requests(1)) << bashrc;
        EXPECT_EQ(provider.requests().at(0).line(), kAskedLine);
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << bashrc;

        // Escape and Enter in two reads, within readline's key sequence timeout: bash's own
        // binding calls the handler, which Ben declines. The line stays and is not run.
        const std::size_t before = session.shown().size();
        session.type("\x1b");
        session.watch(100ms);
        session.type("\r");
        session.watch(1500ms);
        EXPECT_EQ(session.shown().find(kAskedLineRan, before), std::string::npos) << bashrc << session.shown();
        EXPECT_EQ(provider.requests().size(), 1U);
        session.finish();
    }
}

TEST(AskWithBash, EscapeCancelsInEveryKeymapKeepsTheLineAndTheShortcutWorksAgain)
{
    struct Case
    {
        const char* name;
        const char* bashrc;
        std::string_view before_key;
    };
    const Case cases[] = {
        {"emacs", "set -o emacs\n", ""},
        {"vi-insert", "set -o vi\n", ""},
        {"vi-command", "set -o vi\n", "\x1b"},
    };
    for (const Case& test : cases)
    {
        const CommandProvider provider(suggested_reply(), true);
        AskSession session(provider, test.bashrc);
        session.type(kAskedLine);
        ASSERT_TRUE(session.wait_for(kAskedLine)) << test.name;
        if (!test.before_key.empty())
        {
            session.type(test.before_key);
            session.watch(800ms);
        }
        session.type("\0"s);
        ASSERT_TRUE(provider.wait_for_requests(1)) << test.name << ": " << session.shown();
        ASSERT_TRUE(session.wait_for(kThinkingText)) << test.name;
        const std::size_t cancelled_at = session.shown().size();
        session.type("\x1b");
        ASSERT_TRUE(session.wait_for(kThinkingRemoved, cancelled_at)) << test.name;
        EXPECT_EQ(provider.wait_for_returns(1), 1) << test.name;
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << test.name << ": nothing ran";

        // The shortcut works again at once, on the same line.
        session.type("\0"s);
        ASSERT_TRUE(provider.wait_for_requests(2)) << test.name;
        EXPECT_EQ(provider.requests().at(1).line(), kAskedLine) << test.name << ": the line is unchanged";
        provider.release();
        ASSERT_EQ(provider.wait_for_returns(2), 1) << test.name;
        ASSERT_TRUE(session.wait_for(kSuggested)) << test.name << ": placed for the second request";
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << test.name;
        EXPECT_TRUE(session.enter_until(kSuggestedRan)) << test.name << ": " << session.shown();
        session.finish();
        EXPECT_TRUE(std::holds_alternative<ask_outcome::Suggested>(session.ask_outcome().value())) << test.name;
    }
}

TEST(AskWithBash, TheThinkingLineFollowsReadlinesRedrawAfterAResize)
{
    const CommandProvider provider(suggested_reply(), true);
    AskSession session(provider);
    session.type(std::string(kAskedLine) + "\0"s);
    ASSERT_TRUE(provider.wait_for_requests(1));
    ASSERT_TRUE(session.wait_for(kThinkingText));
    const std::size_t before = session.shown().size();
    session.resize(WindowSize{.rows = 24, .columns = 40});
    // Readline redraws the line for the new width; the thinking line is drawn after it.
    ASSERT_TRUE(session.wait_for(kAskedLine, before)) << session.shown().substr(before);
    session.watch(300ms);
    const std::string after = session.shown().substr(before);
    EXPECT_GT(after.rfind(kThinkingText), after.rfind(kAskedLine)) << ::testing::PrintToString(after);
    EXPECT_LT(after.rfind(kThinkingRemoved), after.rfind(kThinkingText));
    provider.release();
    ASSERT_EQ(provider.wait_for_returns(1), 0);
    ASSERT_TRUE(session.wait_for(kSuggested, before));
    session.watch(kRunWait);
    EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos);
    EXPECT_TRUE(session.enter_until(kSuggestedRan)) << session.shown();
}

// The return to the question (SUG-10, TEST-44), with real bash in every keymap.

// History entries for Up to move to: an older and a newer command, run before the request.
// Readline redraws only the part of a line that changed, so each starts differently from the
// next line shown: each is then drawn whole, and its marker can be waited for.
constexpr std::string_view kHistory = "echo hist\"\"ory-one\rprintf '%s\\n' hist\"\"ory-two\r";

// An editing mode, and what is typed after the placement to be in it.
struct Keymap
{
    const char* name;
    const char* bashrc;
    // Typed once the command is placed: Escape enters vi command mode.
    std::string_view after_placement;
};

constexpr Keymap kKeymaps[] = {
    {"emacs", "set -o emacs\n", ""},
    {"vi-insert", "set -o vi\n", ""},
    {"vi-command", "set -o vi\n", "\x1b"},
};

// Runs the history commands, asks with `kAskedLine`, and waits until `kSuggested` is placed,
// then types `keymap.after_placement`.
void ask_and_place_in(AskSession& session, const CommandProvider& provider, const Keymap& keymap)
{
    session.type(kHistory);
    ASSERT_TRUE(session.wait_for("history-two\r\n")) << keymap.name;
    const std::size_t before = session.shown().size();
    session.type(std::string(kAskedLine) + "\0"s);
    ASSERT_TRUE(provider.wait_for_requests(1)) << keymap.name;
    ASSERT_TRUE(session.wait_for(kSuggested, before)) << keymap.name << ": " << session.shown();
    session.watch(200ms);
    if (!keymap.after_placement.empty())
    {
        session.type(keymap.after_placement);
        // Past readline's key sequence timeout, so Escape is not taken as Meta.
        session.watch(800ms);
    }
}

TEST(AskWithBash, UpAndDownLeadBackToTheQuestionInEveryKeymap)
{
    struct Arrows
    {
        const char* name;
        std::string_view up;
        std::string_view down;
    };
    const Arrows arrows[] = {
        {"normal", "\x1b[A", "\x1b[B"},
        {"application", "\x1bOA", "\x1bOB"},
    };
    for (const Keymap& keymap : kKeymaps)
    {
        for (const Arrows& keys : arrows)
        {
            const CommandProvider provider(suggested_reply());
            AskSession session(provider, std::string(keymap.bashrc));
            ask_and_place_in(session, provider, keymap);
            const std::size_t before = session.shown().size();
            // Up twice and Down twice: through the history and back to the unfinished line.
            session.type(keys.up);
            ASSERT_TRUE(session.wait_for("ory-two", before)) << keymap.name << " " << keys.name;
            session.type(keys.up);
            ASSERT_TRUE(session.wait_for("ory-one", before)) << keymap.name << " " << keys.name;
            const std::size_t up_twice = session.shown().size();
            session.type(keys.down);
            session.type(keys.down);
            ASSERT_TRUE(session.wait_for(kAskedLine, up_twice))
                << keymap.name << " " << keys.name << ": " << ::testing::PrintToString(session.shown().substr(before));
            session.watch(kRunWait);
            // The question is back: Enter runs it, and the suggestion never ran.
            EXPECT_TRUE(session.enter_until(kAskedLineRan)) << keymap.name << " " << keys.name;
            session.finish();
            EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name << " " << keys.name;
            EXPECT_FALSE(session.restore_window_open());
        }
    }
}

TEST(AskWithBash, DownAloneRestoresTheQuestionInEveryKeymap)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        const std::size_t before = session.shown().size();
        session.type("\x1b[B");
        ASSERT_TRUE(session.wait_for(kAskedLine, before)) << keymap.name << ": " << session.shown().substr(before);
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << keymap.name << ": nothing runs";
        // Down again: the window is closed, and readline has nothing below.
        session.type("\x1b[B");
        session.watch(200ms);
        EXPECT_TRUE(session.enter_until(kAskedLineRan)) << keymap.name;
        session.finish();
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name;
    }
}

TEST(AskWithBash, CursorMovementThenUpAndDownStillLeadBackToTheQuestion)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        const std::size_t before = session.shown().size();
        // Left, Home and End move the cursor without changing the line.
        session.type("\x1b[D");
        session.type("\x1b[H");
        session.type("\x1b[F");
        session.type("\x1b[A");
        ASSERT_TRUE(session.wait_for("ory-two", before)) << keymap.name;
        const std::size_t up = session.shown().size();
        session.type("\x1b[B");
        ASSERT_TRUE(session.wait_for(kAskedLine, up)) << keymap.name;
        session.watch(kRunWait);
        EXPECT_TRUE(session.enter_until(kAskedLineRan)) << keymap.name;
        session.finish();
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name;
    }
}

TEST(AskWithBash, AnEditedSuggestionIsKeptThroughUpAndDown)
{
    const Keymap keymaps[] = {kKeymaps[0], kKeymaps[1]};
    for (const Keymap& keymap : keymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        // The user's edit makes the line theirs: it is never replaced.
        session.type(" edi\"\"ted");
        ASSERT_TRUE(session.wait_for("edi\"\"ted")) << keymap.name;
        const std::size_t before = session.shown().size();
        session.type("\x1b[A");
        ASSERT_TRUE(session.wait_for("ory-two", before)) << keymap.name;
        const std::size_t up = session.shown().size();
        session.type("\x1b[B");
        ASSERT_TRUE(session.wait_for("edi\"\"ted", up)) << keymap.name;
        session.watch(kRunWait);
        EXPECT_TRUE(session.enter_until("suggested-command edited\r\n")) << keymap.name << ": " << session.shown();
        session.finish();
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << keymap.name;
    }
}

TEST(AskWithBash, WithHistorySearchOnUpTheSearchUsesTheQuestionAndDownShowsIt)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(
        provider, std::string("bind '\"\\e[A\": history-search-backward'\nbind '\"\\e[B\": history-search-forward'\n"));
    const Keymap emacs = kKeymaps[0];
    ask_and_place_in(session, provider, emacs);
    const std::size_t before = session.shown().size();
    // No entry starts with the question: the line stays the question.
    session.type("\x1b[A");
    session.type("\x1b[B");
    ASSERT_TRUE(session.wait_for(kAskedLine, before)) << session.shown().substr(before);
    session.watch(kRunWait);
    EXPECT_TRUE(session.enter_until(kAskedLineRan));
    session.finish();
    EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos);
}

TEST(AskWithBash, TheQuestionNeverEntersTheHistory)
{
    for (const Keymap& keymap : {kKeymaps[0], kKeymaps[1]})
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        // The suggestion, run by the user, is in the history; the question never ran.
        ASSERT_TRUE(session.enter_until(kSuggestedRan)) << keymap.name;
        session.type("echo \"[$(history | grep -c 'ked-li''ne')/$(history | grep -c 'gested-com''mand')]\"\r");
        EXPECT_TRUE(session.wait_for("[0/1]")) << keymap.name << ": " << session.shown();
        session.finish();
    }
}

} // namespace
