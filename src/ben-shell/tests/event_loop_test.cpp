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
#include <mutex>
#include <stop_token>
#include <thread>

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
    [[nodiscard]] ai::CommandReplyResult generate_commands(ai::CommandRequest /*request*/) const override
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
        std::string save_error = {})
        : save_error_(std::move(save_error))
    {
        enlarge(harness_.screen);
        thread_ = std::jthread(
            [this, provider, switched_to]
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
                    result_ = core.run(events_);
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

} // namespace
