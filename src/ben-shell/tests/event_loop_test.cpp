#include "event_loop.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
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
#include <tuple>

#include "bash_startup.hpp"
#include "ben/ai.hpp"
#include "ben/data/sqlite.hpp"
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

// The provider the model dialog switches to. The tests that use it only change the model, so
// it is never asked anything.
class SwitchedProvider final : public ai::Provider
{
public:
    [[nodiscard]] ai::ReplySource source() const override
    {
        return ai::reply_source::LocalStandIn{};
    }

    [[nodiscard]] ai::ClassificationResult classify(ai::ClassificationRequest /*request*/, std::stop_token /*stop*/)
        const override
    {
        return std::unexpected(ai::ProviderError{.message = "not used"});
    }

    [[nodiscard]] ai::CommandReplyResult generate_commands(ai::CommandRequest /*request*/, std::stop_token /*stop*/)
        const override
    {
        return std::unexpected(ai::ProviderError{.message = "not used"});
    }
};

// How the core enters the alternate screen for a dialog, and leaves it.
constexpr std::string_view kEnterScreen = "\x1b[?1049h";
constexpr std::string_view kLeaveScreen = "\x1b[?1049l";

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

// One request as AI History recorded it.
struct RecordedRequest
{
    std::string request;
    std::string status;
    std::string provider;
    std::string model;
    std::optional<std::string> error_message;
    // The response's text, when there is a response.
    std::optional<std::string> text;
    // Each suggestion: its command, its description and whether it was placeable.
    std::vector<std::tuple<std::string, std::string, bool>> suggestions;
    // The classification, once known.
    std::optional<std::string> classification{};

    bool operator==(const RecordedRequest&) const = default;
};

// Every request the session's AI History holds, oldest first.
std::vector<RecordedRequest> read_recorded(SessionHistory& history)
{
    ben::data::Connection& connection = history.database().connection();
    ben::data::Statement messages =
        connection
            .prepare(
                "SELECT m.id, m.request, m.status, m.provider, m.model, m.error_message, "
                "r.id, r.text, m.classification FROM message m LEFT JOIN ai_response r ON r.message_id = m.id "
                "ORDER BY m.id")
            .value();
    std::vector<RecordedRequest> recorded;
    while (messages.step().value())
    {
        RecordedRequest request{
            .request = messages.column_text(1).value(),
            .status = messages.column_text(2).value(),
            .provider = messages.column_text(3).value(),
            .model = messages.column_text(4).value(),
            .error_message = messages.column_text(5),
            .text = messages.column_text(7),
            .suggestions = {},
            .classification = messages.column_text(8),
        };
        ben::data::Statement suggestions =
            connection
                .prepare(
                    "SELECT command, description, placeable FROM ai_suggestion WHERE response_id = ?1 "
                    "ORDER BY position")
                .value();
        suggestions.bind(1, messages.column_int64(6)).value();
        while (suggestions.step().value())
        {
            request.suggestions.emplace_back(
                suggestions.column_text(0).value(), suggestions.column_text(1).value(),
                suggestions.column_int64(2) == 1);
        }
        recorded.push_back(std::move(request));
    }
    return recorded;
}

// An execution as Execution History holds it.
struct RecordedExecution
{
    std::string command;
    std::string working_directory;
    std::optional<std::string> final_working_directory;
    // As text, as SQLite gives an integer column.
    std::optional<std::string> exit_code;
    std::optional<std::string> pipe_status;
    // The output's text and attribution, when there is output.
    std::optional<std::string> output;
    std::optional<std::string> attribution;

    bool operator==(const RecordedExecution&) const = default;
};

// Every execution the session's Execution History holds, oldest first.
std::vector<RecordedExecution> read_executions(SessionHistory& history)
{
    ben::data::Statement rows =
        history.database()
            .connection()
            .prepare(
                "SELECT e.command, e.working_directory, e.final_working_directory, e.exit_code, e.pipe_status, "
                "o.output, o.attribution FROM bash_execution e LEFT JOIN bash_output o ON o.execution_id = e.id "
                "ORDER BY e.id")
            .value();
    std::vector<RecordedExecution> recorded;
    while (rows.step().value())
    {
        recorded.push_back(
            RecordedExecution{
                .command = rows.column_text(0).value(),
                .working_directory = rows.column_text(1).value(),
                .final_working_directory = rows.column_text(2),
                .exit_code = rows.column_text(3),
                .pipe_status = rows.column_text(4),
                .output = rows.column_text(5),
                .attribution = rows.column_text(6),
            });
    }
    return recorded;
}

// A core on its own thread over a live queue, with bash's input and the screen as pipes. The
// test plays bash by queueing its output and messages. Its session history is read when it
// finishes.
class LiveCore
{
public:
    // With `switched_to`, the core can change the model: the dialog lists two, and choosing
    // `claude-haiku-5-5` makes `switched_to` the provider for later requests. A non-empty
    // `save_error` makes saving the choice fail with it.
    explicit LiveCore(
        const ai::Provider* provider = nullptr,
        const ai::Provider* switched_to = nullptr,
        std::string save_error = {},
        AiShortcut shortcut = AiShortcut::CtrlSpace,
        std::chrono::milliseconds insert_delay = kDefaultCommandInsertDelay)
        : save_error_(std::move(save_error))
    {
        enlarge(harness_.screen);
        thread_ = std::jthread(
            [this, provider, switched_to, shortcut, insert_delay]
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
                    core.set_command_insert_delay(insert_delay);
                    core.set_screen_size(
                        [this]
                        {
                            return size_.load();
                        });
                    core.set_session_history(SessionHistory::open().value());
                    result_ = core.run(events_);
                    ask_outcome_ = core.ask_outcome();
                    ask_conflict_ = core.ask_conflict();
                    placement_outcome_ = core.placement_outcome();
                    recorded_ = read_recorded(*core.session_history());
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

    // What AI History recorded, once the core has finished.
    [[nodiscard]] const std::vector<RecordedRequest>& recorded() const
    {
        return recorded_;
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
    // How the last placement ended, once the core has finished.
    [[nodiscard]] const std::optional<PlacementOutcome>& placement_outcome() const
    {
        return placement_outcome_;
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
    std::vector<RecordedRequest> recorded_;
    std::atomic<WindowSize> size_ = WindowSize{.rows = 24, .columns = 80};
    std::atomic<bool> finished_ = false;
    // Declared last, so it is joined before the members it uses are destroyed.
    std::jthread thread_;
};

TEST(DialogCore, OutputWhileTheDialogIsShownIsDisplayedWhenItClosesOrWhenThereIsTooMuch)
{
    const SwitchedProvider provider;
    LiveCore core(nullptr, &provider);
    core.open_model_dialog(1);
    core.push(output("printed while the dialog was open\r\n"));
    core.type("e");
    ASSERT_TRUE(core.wait_for("Claude Haiku 5.5")) << core.shown();
    EXPECT_EQ(core.shown().find("printed while the dialog"), std::string::npos) << "kept while the dialog is shown";

    // Esc closes the dialog once nothing follows it.
    std::size_t before = core.shown().size();
    core.type("\x1b");
    ASSERT_TRUE(core.wait_for("printed while the dialog was open", before));
    EXPECT_LT(core.shown().find(kLeaveScreen, before), core.shown().find("printed while the dialog", before))
        << "displayed on the shell's screen, after leaving the dialog";

    // More than a mebibyte closes the dialog, and all of it is displayed.
    core.open_model_dialog(2);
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

// How the core draws the toast's first shade below the prompt, and removes it (see
// `toast.hpp`).
constexpr std::string_view kToastDrawn = "\033D\033M\0337\033D\r\033[2K\033[38;5;250m  Now using Anthropic \u00b7 ";
constexpr std::string_view kToastRemoved = "\033D\033M\0337\033D\r\033[J\0338";
constexpr std::string_view kHaikuToast = "Now using Anthropic \u00b7 claude-haiku-5-5";

TEST(ToastCore, ChoosingAModelShowsAToastBelowThePromptThatFadesThenGoesByItself)
{
    const SwitchedProvider provider;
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
    const SwitchedProvider provider;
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
        const SwitchedProvider provider;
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
        const SwitchedProvider provider;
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
        const SwitchedProvider provider;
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
        const SwitchedProvider provider;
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
    const SwitchedProvider provider;
    LiveCore core(nullptr, &provider);
    core.choose_haiku(1);
    ASSERT_TRUE(core.wait_for(kHaikuToast)) << core.shown();
    // The dialog opens with nothing else displayed first.
    std::size_t before = core.shown().size();
    core.push(output("", {core.message("model-activation-available")}));
    core.type("\x1bm");
    core.push(output("", {core.message("activate;id=2")}));
    core.push(output("", {core.message("focused;id=2;at-end")}));
    ASSERT_TRUE(core.wait_for(kEnterScreen, before)) << core.shown();
    EXPECT_EQ(
        core.shown().substr(before, kToastRemoved.size() + kEnterScreen.size()),
        std::string(kToastRemoved) + std::string(kEnterScreen));

    before = core.shown().size();
    core.type("\x1b");
    ASSERT_TRUE(core.wait_for(kLeaveScreen, before));
    core.choose_haiku(3);
    ASSERT_TRUE(core.wait_for(kHaikuToast, before)) << core.shown();
    before = core.shown().size();
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(core.shown().substr(before), kToastRemoved) << "removed as the core ends";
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

    // Answers with `classification`, at once unless `hold_classification`, then as
    // `generate_commands` holds (CLS-1).
    [[nodiscard]] ai::ClassificationResult classify(ai::ClassificationRequest request, std::stop_token stop)
        const override
    {
        std::unique_lock lock(mutex_);
        classifications_.push_back(std::move(request));
        changed_.notify_all();
        if (hold_classification)
        {
            changed_.wait_for(
                lock, stop, support::kWaitLimit,
                [this]
                {
                    return releases_ > 0;
                });
            if (releases_ > 0)
            {
                --releases_;
            }
        }
        ++classified_;
        changed_.notify_all();
        if (stop.stop_requested())
        {
            return std::unexpected(ai::ProviderError{.message = "the request was stopped"});
        }
        return classification;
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

    // Waits until `count` classifications have arrived.
    bool wait_for_classifications(std::size_t count) const
    {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(
            lock, support::kWaitLimit,
            [&]
            {
                return classifications_.size() >= count;
            });
    }

    // Waits until `count` classifications have returned.
    bool wait_for_classified(int count) const
    {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(
            lock, support::kWaitLimit,
            [&]
            {
                return classified_ >= count;
            });
    }

    [[nodiscard]] std::vector<ai::ClassificationRequest> classifications() const
    {
        const std::scoped_lock lock(mutex_);
        return classifications_;
    }

    // Set before the provider is used.
    ai::ClassificationResult classification = ai::RequestKind::CommandAssistance;
    bool hold_classification = false;

private:
    ai::CommandReplyResult result_;
    bool held_;
    Stops stops_;
    mutable std::mutex mutex_;
    // `_any`, to wait for a stop as well.
    mutable std::condition_variable_any changed_;
    mutable std::vector<ai::CommandRequest> requests_;
    mutable std::vector<ai::ClassificationRequest> classifications_;
    mutable int classified_ = 0;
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
    // The AI shortcut would cancel (ASK-8): not among them.
    core.type("\x03\x04");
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
    // An exactly empty line starts recall instead (ASK-4, AIH-5).
    const std::pair<std::string, RequestLineError> lines[] = {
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
         ask_outcome::Suggested{.suggestions = {}},
         "No suggested command could be placed: the first is split over several lines."},
        // One command: the reason, in Ben's words, never the command or its description (CMD-6).
        {commands_reply({{.command = "printf 'secret\x1b[2J'", .description = "Clears \x1b[2Jthe screen"}}),
         ask_outcome::Suggested{.suggestions = {}},
         "No suggested command could be placed: it contains a control character."},
        // A reply without commands has no reason to give.
        {commands_reply({}), ask_outcome::Suggested{.suggestions = {}}, "No suggested command could be placed."},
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
        // Neither a rejected command nor its description is ever shown.
        for (std::string_view untrusted : {"rm -rf", "secret", "Clears", "Two lines", "xxxx"})
        {
            EXPECT_EQ(core.shown().find(untrusted), std::string::npos) << untrusted;
        }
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

TEST(AskCore, EachSupportedShortcutIsTheShortcutOnlyWhenConfigured)
{
    for (const AiShortcutKey& key : kAiShortcuts)
    {
        SCOPED_TRACE(key.name);
        const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
        LiveCore core(&provider, nullptr, {}, key.shortcut);
        ask(core, 1, "list files" + std::string(key.bytes), "list files");
        ASSERT_TRUE(provider.wait_for_requests(1));
        acknowledge_placement(core, "list files", "ls");
        const std::string sent = sent_until_forwarded(core);
        EXPECT_TRUE(sent.starts_with("list files\x18\x06")) << ::testing::PrintToString(sent);
        EXPECT_EQ(sent.find('\r'), std::string::npos) << "Enter never reaches bash";
        // Another supported key is then an ordinary key.
        const AiShortcutKey& other =
            key.shortcut == kDefaultAiShortcut ? kAiShortcuts[1] : ai_shortcut_key(kDefaultAiShortcut);
        core.type(other.bytes);
        EXPECT_EQ(core.sent_to_bash(), other.bytes);
        core.push(event::OutputClosed{});
        core.finish();
        EXPECT_EQ(provider.requests().size(), 1U);
    }
}

// What removing the thinking line writes (`LineBelow::hide`).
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

// AIH-1, AIH-2: the request exactly as submitted, its provider and model, and every command
// of the reply in order, with whether it could be placed; AI text is stored without the
// characters that could move the cursor.
TEST(AskCore, ARequestAndItsSuggestionsAreRecordedInAiHistory)
{
    const CommandProvider provider(commands_reply(
        {{.command = "ls -lt", .description = "Newest first"},
         {.command = "printf '\x1b[2J'", .description = "Not \x1b[2Jplaceable"}}));
    LiveCore core(&provider);
    ask(core, 1, "list  files\0"s, "list  files");
    ASSERT_TRUE(provider.wait_for_requests(1));
    acknowledge_placement(core, "list  files", "ls -lt");
    core.push(event::OutputClosed{});
    core.finish();

    EXPECT_EQ(
        core.recorded(),
        (std::vector<RecordedRequest>{{
            .request = "list  files",
            .status = "Succeeded",
            .provider = "Local",
            .model = "stand-in",
            .error_message = std::nullopt,
            .text = "",
            .suggestions = {{"ls -lt", "Newest first", true}, {"printf '�[2J'", "Not �[2Jplaceable", false}},
            .classification = "CommandAssistance",
        }}));
}

// AIH-1, AIH-3: failed and unable requests are kept, with Ben's own message for a failure.
TEST(AskCore, FailedAndUnableRequestsAreRecorded)
{
    struct Case
    {
        ai::CommandReplyResult reply;
        RecordedRequest recorded;
    };
    const Case cases[] = {
        {std::unexpected(ai::ProviderError{.message = "could not reach Anthropic"}),
         {.request = "list files",
          .status = "Failed",
          .provider = "Local",
          .model = "stand-in",
          .error_message = "The request failed: could not reach Anthropic",
          .text = std::nullopt,
          .suggestions = {},
          .classification = "CommandAssistance"}},
        {ai::CommandReply{
             .source = ai::reply_source::LocalStandIn{},
             .outcome = ai::command_reply::Unable{.reason = "Which \x1b[2Jdirectory?"}},
         {.request = "list files",
          .status = "Unable",
          .provider = "Local",
          .model = "stand-in",
          .error_message = std::nullopt,
          .text = "Which �[2Jdirectory?",
          .suggestions = {},
          .classification = "CommandAssistance"}},
        {commands_reply({{.command = "ls\nrm", .description = "Two lines"}}),
         {.request = "list files",
          .status = "Failed",
          .provider = "Local",
          .model = "stand-in",
          .error_message = "No suggested command could be placed: it is split over several lines.",
          .text = "",
          .suggestions = {{"ls�rm", "Two lines", false}},
          .classification = "CommandAssistance"}},
    };
    for (const Case& test : cases)
    {
        const CommandProvider provider(test.reply);
        LiveCore core(&provider);
        ask(core, 1, "list files\0"s, "list files");
        ASSERT_TRUE(core.wait_for(kBell));
        core.push(event::OutputClosed{});
        core.finish();
        EXPECT_EQ(core.recorded(), std::vector<RecordedRequest>{test.recorded});
    }
}

TEST(AskCore, ACancelledRequestIsRecordedAndARefusedLineIsNot)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}), true);
    LiveCore core(&provider);
    ask_and_wait(core, provider, 1, "show me the largest files");
    core.type("\x1b");
    ASSERT_TRUE(core.wait_for(kThinkingRemoved)) << core.shown();
    provider.release();
    // Only whitespace: refused, never sent, so not recorded.
    ask(core, 2, "   \0"s, "   ");
    ASSERT_TRUE(core.wait_for(kBell));
    core.push(event::OutputClosed{});
    core.finish();

    ASSERT_EQ(core.recorded().size(), 1U);
    EXPECT_EQ(core.recorded()[0].request, "show me the largest files");
    EXPECT_EQ(core.recorded()[0].status, "Cancelled");
    EXPECT_EQ(core.recorded()[0].text, std::nullopt);
}

// CLS-1, CLS-2, CLS-8: every request is classified first, with only the line as typed, and
// the classification is recorded with it. Until troubleshooting is built (P7), every
// classification is answered with commands, as before.
TEST(AskCore, EachRequestIsClassifiedFirstWithOnlyTheLineAndThenAnswered)
{
    const std::pair<ai::RequestKind, std::string_view> kinds[] = {
        {ai::RequestKind::CommandAssistance, "CommandAssistance"},
        {ai::RequestKind::SessionTroubleshooting, "SessionTroubleshooting"},
        {ai::RequestKind::SessionTroubleshootingWithHistory, "SessionTroubleshootingWithHistory"},
    };
    for (const auto& [kind, stored] : kinds)
    {
        CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
        provider.classification = kind;
        LiveCore core(&provider);
        ask(core, 1, "why  did it fail?\0"s, "why  did it fail?");
        ASSERT_TRUE(provider.wait_for_requests(1));
        acknowledge_placement(core, "why  did it fail?", "ls -lt");
        core.push(event::OutputClosed{});
        core.finish();

        ASSERT_EQ(provider.classifications().size(), 1U);
        EXPECT_EQ(provider.classifications()[0], ai::ClassificationRequest("why  did it fail?"));
        ASSERT_EQ(provider.requests().size(), 1U);
        EXPECT_EQ(provider.requests()[0].line(), "why  did it fail?");
        ASSERT_EQ(core.recorded().size(), 1U);
        EXPECT_EQ(core.recorded()[0].classification, std::optional<std::string>(stored));
        EXPECT_EQ(core.recorded()[0].status, "Succeeded");
    }
}

// CLS-5: a classification failure keeps the line, sends nothing more, retries nothing, and
// is recorded as failed with Ben's message. The AI shortcut asks again.
TEST(AskCore, AClassificationFailureKeepsTheLineAndOnlyTheShortcutAsksAgain)
{
    CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    provider.classification = std::unexpected(ai::ProviderError{.message = "Anthropic declined to answer"});
    LiveCore core(&provider);
    ask(core, 1, "list files\0"s, "list files");
    ASSERT_TRUE(core.wait_for("The request could not be classified: Anthropic declined to answer")) << core.shown();
    ASSERT_TRUE(core.wait_for(kBell));
    core.watch(300ms);
    EXPECT_EQ(provider.classifications().size(), 1U) << "nothing is retried";
    EXPECT_TRUE(provider.requests().empty()) << "no answer without a classification";
    EXPECT_EQ(core.sent_to_bash().find(readline::kReplaceTrigger), std::string::npos) << "the line is left alone";

    // The shortcut asks again, and this time the classification succeeds.
    provider.classification = ai::RequestKind::CommandAssistance;
    ask(core, 2, "list files\0"s, "list files");
    ASSERT_TRUE(provider.wait_for_requests(1));
    acknowledge_placement(core, "list files", "ls");
    core.push(event::OutputClosed{});
    core.finish();

    EXPECT_EQ(provider.classifications().size(), 2U);
    ASSERT_EQ(core.recorded().size(), 2U);
    EXPECT_EQ(
        core.recorded()[0], (RecordedRequest{
                                .request = "list files",
                                .status = "Failed",
                                .provider = "Local",
                                .model = "stand-in",
                                .error_message = "The request could not be classified: Anthropic declined to answer",
                                .text = std::nullopt,
                                .suggestions = {},
                                .classification = std::nullopt,
                            }));
    EXPECT_EQ(core.recorded()[1].status, "Succeeded");
    EXPECT_EQ(core.recorded()[1].classification, std::optional<std::string>("CommandAssistance"));
}

// CLS-8: Escape cancels while the request is being classified; nothing is answered, and the
// late classification is ignored.
TEST(AskCore, EscapeCancelsAClassificationAndItsLateResultIsIgnored)
{
    CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    provider.hold_classification = true;
    LiveCore core(&provider);
    const std::size_t before = core.shown().size();
    ask(core, 1, "list files\0"s, "list files");
    ASSERT_TRUE(provider.wait_for_classifications(1));
    ASSERT_TRUE(core.wait_for(kThinkingText, before)) << core.shown();
    core.type("\x1b");
    ASSERT_TRUE(core.wait_for(kThinkingRemoved)) << core.shown();
    // Stopped by the cancel, the classification returns, and nothing follows it.
    ASSERT_TRUE(provider.wait_for_classified(1));
    core.watch(300ms);
    EXPECT_TRUE(provider.requests().empty());
    core.push(event::OutputClosed{});
    core.finish();

    EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Cancelled{}));
    ASSERT_EQ(core.recorded().size(), 1U);
    EXPECT_EQ(core.recorded()[0].status, "Cancelled");
    EXPECT_EQ(core.recorded()[0].classification, std::nullopt);
}

// CLS-8: the thinking line stays from the classification through the answer, and keys typed
// meanwhile are discarded.
TEST(AskCore, KeysAreDiscardedFromTheClassificationThroughTheAnswer)
{
    CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    provider.hold_classification = true;
    LiveCore core(&provider);
    const std::size_t before = core.shown().size();
    ask(core, 1, "list files\0"s, "list files");
    ASSERT_TRUE(provider.wait_for_classifications(1));
    ASSERT_TRUE(core.wait_for(kThinkingText, before)) << core.shown();
    static_cast<void>(core.sent_to_bash());
    core.type("abc\r");
    provider.release();
    ASSERT_TRUE(provider.wait_for_requests(1));
    core.type("def\r");
    acknowledge_placement(core, "list files", "ls");
    const std::string sent = core.sent_to_bash();
    EXPECT_EQ(sent.find("abc"), std::string::npos) << to_hex(sent);
    EXPECT_EQ(sent.find("def"), std::string::npos) << to_hex(sent);
    EXPECT_EQ(core.shown().find(kThinkingRemoved, before), std::string::npos) << "one thinking line throughout";
    core.push(event::OutputClosed{});
    core.finish();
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
// acknowledged.
void ask_and_place(LiveCore& core, const CommandProvider& provider, int id = 1)
{
    ask(core, id, "list files\0"s, "list files");
    ASSERT_TRUE(provider.wait_for_requests(static_cast<std::size_t>(id)));
    acknowledge_placement(core, "list files", "ls -lt", static_cast<std::size_t>(id));
    // The probe that shows keys reach bash again.
    ASSERT_EQ(sent_until_forwarded(core), "list files\x18\x06\x18\x02z");
}

TEST(AskCore, UpAndDownAfterAPlacementAreBashsOwn)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    LiveCore core(&provider);
    ask_and_place(core, provider);
    // Up and Down, in normal and application-cursor form: forwarded as they are (SUG-10).
    core.type("\x1b[A");
    core.type("\x1bOB");
    core.type("\x1b[B");
    EXPECT_EQ(core.sent_to_bash(), "\x1b[A\x1bOB\x1b[B");
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(core.shown().find(kBell), std::string::npos);
}

TEST(AskCore, ABashToggleAsksNothingAndTheKeysHeldMeanwhileFollowIt)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    LiveCore core(&provider);
    ask_and_place(core, provider);
    // The shortcut, and keys typed before bash answers: held.
    core.type("\0ab"s);
    core.type("c");
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    // Bash swapped the line itself (SUG-10): the held keys reach it now, in order.
    core.push(output("", {core.message("toggled;id=2;shown=question")}));
    EXPECT_EQ(core.sent_to_bash(), "abc");
    // The shortcut among held keys is the shortcut again.
    core.type("\0x\0"s);
    core.push(output("", {core.message("toggled;id=3;shown=command")}));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06x\x18\x06");
    core.push(output("", {core.message("toggled;id=4;shown=question")}));
    // A toggle that comes with no hold, from a key bash received itself, changes nothing.
    core.push(output("", {core.message("toggled;id=5;shown=command")}));
    core.type("d");
    EXPECT_EQ(core.sent_to_bash(), "d");
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U) << "a toggle sends no request";
    EXPECT_EQ(core.shown().find(kBell), std::string::npos);
    EXPECT_EQ(core.answers().find(" focus 2"), std::string::npos) << "a toggle needs no answer";
}

TEST(AskCore, AHeldPasteIsStillAPasteAfterTheToggle)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    LiveCore core(&provider);
    ask_and_place(core, provider);
    // A paste starts behind the shortcut, and holds the shortcut's byte: once given back, the
    // byte is pasted text, not the shortcut.
    core.type("\0\x1b[200~a\0"s);
    core.push(output("", {core.message("toggled;id=2;shown=question")}));
    core.type("b\x1b[201~");
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06\x1b[200~a\0b\x1b[201~"s);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

// D-28: Enter held behind the shortcut was typed before a restored command was on the screen,
// and never runs it. Other held keys, and Enter inside a paste, follow the toggle as typed.
TEST(AskCore, EnterHeldBehindTheShortcutNeverRunsARestoredCommand)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    LiveCore core(&provider);
    ask_and_place(core, provider);
    // To the question, nothing held.
    core.type("\0"s);
    core.push(output("", {core.message("toggled;id=2;shown=question")}));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    const std::size_t before = core.shown().size();
    // Back to the command with CR, text and LF held: the text follows, Enter in neither form.
    core.type("\0\r a\n"s);
    core.push(output("", {core.message("toggled;id=3;shown=command")}));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06 a");
    ASSERT_TRUE(core.wait_for(kBell, before)) << "a dropped Enter rings the bell";
    // Ctrl+O runs the line in emacs mode, the mode of the placement: dropped too.
    core.type("\0"s);
    core.push(output("", {core.message("toggled;id=4;shown=question")}));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    core.type("\0\x0f"s);
    core.push(output("", {core.message("toggled;id=5;shown=command")}));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    // An Enter typed once the toggle has been handled is the user's: it runs the line.
    core.type("\r");
    EXPECT_EQ(core.sent_to_bash(), "\r");
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

TEST(AskCore, EnterInsideAHeldPasteStaysAndOverTheQuestionIsKept)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    LiveCore core(&provider);
    ask_and_place(core, provider);
    core.type("\0"s);
    core.push(output("", {core.message("toggled;id=2;shown=question")}));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    // A pasted line break is text the paste inserts; the Enter after the paste is dropped.
    core.type("\0\x1b[200~a\nb\x1b[201~\r"s);
    core.push(output("", {core.message("toggled;id=3;shown=command")}));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06\x1b[200~a\nb\x1b[201~");
    ASSERT_TRUE(core.wait_for(kBell)) << "the Enter after the paste was dropped";
    const auto bells = std::ranges::count(core.shown(), '\x07');
    // Over the question, the user's own line, held keys are replayed unchanged.
    core.type("\0\r"s);
    core.push(output("", {core.message("toggled;id=4;shown=question")}));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06\r");
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(std::ranges::count(core.shown(), '\x07'), bells) << "no second bell";
}

TEST(AskCore, TheShortcutCancelsAPendingRequestLikeEscape)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lS", .description = "Largest first"}}), true);
    LiveCore core(&provider);
    ask_and_wait(core, provider, 1, "show me the largest files");
    const std::size_t shown_at = core.shown().size();
    core.type("\0"s);
    ASSERT_TRUE(core.wait_for(kThinkingRemoved, shown_at)) << core.shown();
    EXPECT_EQ(provider.wait_for_returns(1), 1) << "the provider was asked to stop";
    const std::string sent = core.sent_to_bash(50ms) + sent_until_forwarded(core);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(sent, "show me the largest files\x18\x06z") << "no second request: " << ::testing::PrintToString(sent);
    EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Cancelled{}));
    EXPECT_EQ(provider.requests().size(), 1U);
    EXPECT_EQ(core.shown().find(kBell), std::string::npos);
}

TEST(AskCore, TheShortcutAgainWhileBashConfirmsCancelsBeforeAnythingIsSent)
{
    const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
    LiveCore core(&provider);
    ask(core, 1, "list files\0\0"s, "list files");
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_TRUE(provider.requests().empty());
    EXPECT_EQ(core.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Cancelled{}));
}

// Readline's redraw of a line holding `command`, as bash writes it after its handler.
std::string redraw(std::string_view command)
{
    return std::format("\r\x1b[K\r$ {}", command);
}

// A command long enough to be typed over the whole duration.
constexpr std::string_view kLongCommand = "find . -size +100M -type f -print";

// Snapshots of the screen, from `from`, until `text` appears in one, taken every few
// milliseconds; the time that took.
struct Snapshots
{
    std::vector<std::string> taken;
    std::chrono::milliseconds elapsed{0};
};

Snapshots snapshots_until(LiveCore& core, std::string_view text, std::size_t from)
{
    Snapshots snapshots;
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < support::kWaitLimit)
    {
        core.watch(5ms);
        snapshots.taken.push_back(core.shown().substr(from));
        if (snapshots.taken.back().find(text) != std::string::npos)
        {
            break;
        }
    }
    snapshots.elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    return snapshots;
}

TEST(AskCore, ThePlacedCommandsRedrawIsTypedOutWithReadlinesOwnBytes)
{
    const CommandProvider provider(commands_reply({{.command = std::string(kLongCommand), .description = "Big"}}));
    LiveCore core(&provider);
    ask(core, 1, "list big files\0"s, "list big files");
    const std::optional<PlaceCommand> place = wait_for_place(core);
    ASSERT_TRUE(place);
    const std::size_t before = core.shown().size();
    // The acknowledgement, then readline's redraw, in one chunk as bash writes them.
    core.push(output(
        redraw(kLongCommand) + "\x1b[K", {core.message(
                                             std::format(
                                                 "placement;request={};outcome=placed;mode=emacs;line={};point={}",
                                                 place->request, to_hex(kLongCommand), kLongCommand.size()))}));
    const Snapshots snapshots = snapshots_until(core, std::string(kLongCommand) + "\x1b[K", before);
    // The start of the redraw at once, then the command a little at a time (SUG-12).
    bool partial = false;
    for (const std::string& snapshot : snapshots.taken)
    {
        const std::size_t start = snapshot.find("\r\x1b[K\r$ ");
        if (start != std::string::npos && snapshot.find(kLongCommand) == std::string::npos &&
            snapshot.size() > start + 8)
        {
            partial = true;
        }
    }
    EXPECT_TRUE(partial) << "part of the command shown before the rest";
    EXPECT_GE(snapshots.elapsed, 350ms);
    EXPECT_LE(snapshots.elapsed, 1500ms);
    core.push(event::OutputClosed{});
    core.finish();
    // Exactly readline's bytes, in order, with nothing added but the thinking line's removal.
    const std::string shown = core.shown().substr(before);
    EXPECT_NE(shown.find(std::string(kThinkingRemoved) + redraw(kLongCommand) + "\x1b[K"), std::string::npos)
        << ::testing::PrintToString(shown);
    EXPECT_EQ(core.shown().find(kBell), std::string::npos);
}

TEST(AskCore, TheInsertDelayPacesTheTypingAndZeroShowsTheCommandAtOnce)
{
    for (const auto delay : {0ms, 100ms})
    {
        SCOPED_TRACE(delay.count());
        const CommandProvider provider(commands_reply({{.command = "ls -la", .description = "List"}}));
        LiveCore core(&provider, nullptr, {}, AiShortcut::CtrlSpace, delay);
        ask(core, 1, "list files\0"s, "list files");
        acknowledge_placement(core, "list files", "ls -la");
        const std::size_t before = core.shown().size();
        core.push(output(redraw("ls -la")));
        const std::chrono::milliseconds elapsed = snapshots_until(core, "ls -la", before).elapsed;
        if (delay == 0ms)
        {
            EXPECT_LT(elapsed, 100ms);
        }
        else
        {
            // Six characters.
            EXPECT_GE(elapsed, 550ms);
            EXPECT_LE(elapsed, 2000ms);
        }
        core.push(event::OutputClosed{});
        core.finish();
    }
}

TEST(AskCore, AResizeShowsTheRestOfASlowlyTypedCommandAtOnce)
{
    const CommandProvider provider(commands_reply({{.command = std::string(kLongCommand), .description = "Big"}}));
    LiveCore core(&provider, nullptr, {}, AiShortcut::CtrlSpace, kMaxCommandInsertDelay);
    ask(core, 1, "list big files\0"s, "list big files");
    acknowledge_placement(core, "list big files", kLongCommand);
    const std::size_t before = core.shown().size();
    core.push(output(redraw(kLongCommand)));
    ASSERT_TRUE(core.wait_for("$ ", before));
    core.watch(100ms);
    EXPECT_EQ(core.shown().find(kLongCommand, before), std::string::npos);
    core.resize(WindowSize{.rows = 24, .columns = 60});
    // Bash redraws its line for the new size.
    core.push(output("redrawn"));
    EXPECT_LT(snapshots_until(core, "redrawn", before).elapsed, 500ms);
    EXPECT_NE(core.shown().find(std::string(kLongCommand) + "redrawn", before), std::string::npos)
        << ::testing::PrintToString(core.shown().substr(before));
    core.push(event::OutputClosed{});
    core.finish();
}

TEST(AskCore, AKeyEndsTheTypingAtOnceAndEnterIsDiscarded)
{
    for (const bool enter : {false, true})
    {
        const CommandProvider provider(commands_reply({{.command = std::string(kLongCommand), .description = "Big"}}));
        LiveCore core(&provider);
        ask(core, 1, "list big files\0"s, "list big files");
        acknowledge_placement(core, "list big files", kLongCommand);
        static_cast<void>(core.sent_to_bash(50ms));
        const std::size_t before = core.shown().size();
        core.push(output(redraw(kLongCommand)));
        ASSERT_TRUE(core.wait_for("$ ", before));
        // While it is being typed: the rest at once, then the key.
        core.type(enter ? "\r" : "x");
        EXPECT_LT(snapshots_until(core, kLongCommand, before).elapsed, 150ms) << enter;
        if (enter)
        {
            // Never run before it was seen whole: Enter is dropped, with the bell.
            ASSERT_TRUE(core.wait_for(kBell, before));
            EXPECT_EQ(core.sent_to_bash(100ms), "");
        }
        else
        {
            EXPECT_EQ(core.sent_to_bash(), "x");
        }
        core.push(event::OutputClosed{});
        core.finish();
    }
}

// D-28: Ctrl+O runs the line in emacs mode (operate-and-get-next), so it cannot bypass the
// typing effect there; in vi modes it does not run the line, and acts as typed.
TEST(AskCore, CtrlOWhileTheCommandIsTypedIsDiscardedInEmacsOnly)
{
    for (const std::string_view mode : {"emacs", "vi"})
    {
        SCOPED_TRACE(mode);
        const CommandProvider provider(commands_reply({{.command = std::string(kLongCommand), .description = "Big"}}));
        LiveCore core(&provider);
        ask(core, 1, "list big files\0"s, "list big files");
        const std::optional<PlaceCommand> place = wait_for_place(core);
        ASSERT_TRUE(place);
        reply_to_place(core, *place, "placed", kLongCommand, mode);
        static_cast<void>(core.sent_to_bash(50ms));
        const std::size_t before = core.shown().size();
        core.push(output(redraw(kLongCommand)));
        ASSERT_TRUE(core.wait_for("$ ", before));
        core.type("\x0f");
        EXPECT_LT(snapshots_until(core, kLongCommand, before).elapsed, 150ms);
        if (mode == "emacs")
        {
            ASSERT_TRUE(core.wait_for(kBell, before));
            EXPECT_EQ(core.sent_to_bash(100ms), "");
        }
        else
        {
            EXPECT_EQ(core.sent_to_bash(), "\x0f");
        }
        core.push(event::OutputClosed{});
        core.finish();
    }
}

TEST(AskCore, OutputDuringTheTypingComesAfterTheWholeCommand)
{
    const CommandProvider provider(commands_reply({{.command = std::string(kLongCommand), .description = "Big"}}));
    LiveCore core(&provider);
    ask(core, 1, "list big files\0"s, "list big files");
    acknowledge_placement(core, "list big files", kLongCommand);
    const std::size_t before = core.shown().size();
    // Readline's redraw in two writes, then other output: typing goes on, and the rest follows
    // the command in order.
    core.push(output(redraw(kLongCommand)));
    core.push(output("\x1b[K"));
    core.push(output("[1]+  Done"));
    const Snapshots snapshots = snapshots_until(core, "[1]+  Done", before);
    EXPECT_GE(snapshots.elapsed, 300ms) << "the command was still typed";
    const std::string shown = core.shown().substr(before);
    EXPECT_NE(shown.find(redraw(kLongCommand) + "\x1b[K[1]+  Done"), std::string::npos)
        << ::testing::PrintToString(shown);
    core.push(event::OutputClosed{});
    core.finish();
}

TEST(AskCore, ATogglesRedrawAndAnyOtherOutputAppearAtOnce)
{
    const CommandProvider provider(commands_reply({{.command = std::string(kLongCommand), .description = "Big"}}));
    LiveCore core(&provider);
    ask(core, 1, "list big files\0"s, "list big files");
    acknowledge_placement(core, "list big files", kLongCommand);
    std::size_t before = core.shown().size();
    core.push(output(redraw(kLongCommand)));
    ASSERT_TRUE(core.wait_for(kLongCommand, before));
    // Back to the question and to the command again: instantly, as redrawn.
    int id = 2;
    for (const std::string_view line : {std::string_view("list big files"), kLongCommand})
    {
        core.type("\0"s);
        core.push(output(
            redraw(line), {core.message(std::format("toggled;id={};shown={}", id, id == 2 ? "question" : "command"))}));
        const Snapshots snapshots = snapshots_until(core, redraw(line), before);
        EXPECT_LT(snapshots.elapsed, 150ms) << line;
        before = core.shown().size();
        ++id;
    }
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

TEST(AskCore, AWrappedOrLongCommandIsNotTyped)
{
    // Not found as one piece in the redraw, or too long: shown as readline draws it.
    const std::string long_command = "echo " + std::string(kMaxTypedCharacters, 'x');
    for (const auto& [command, drawn] : {
             std::pair{std::string("ls -lt --color=auto"), std::string("\r$ ls -lt --co\r\nlor=auto")},
             std::pair{long_command, redraw(long_command)},
         })
    {
        const CommandProvider provider(commands_reply({{.command = command, .description = "List"}}));
        LiveCore core(&provider);
        ask(core, 1, "list files\0"s, "list files");
        acknowledge_placement(core, "list files", command);
        const std::size_t before = core.shown().size();
        core.push(output(drawn));
        const Snapshots snapshots = snapshots_until(core, drawn, before);
        EXPECT_LT(snapshots.elapsed, 150ms) << command;
        core.push(event::OutputClosed{});
        core.finish();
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
        // Keys reach bash again.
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
// Suggestion mode (SUG-2 to SUG-6, SUG-11, TEST-38): the indicator and cycling, with bash
// played by the test.

// Ctrl+Down and Ctrl+Up, as terminals send them.
constexpr std::string_view kNext = "\x1b[1;5B";
constexpr std::string_view kPrevious = "\x1b[1;5A";

// What removing the indicator writes (`LineBelow::hide`), as for the thinking line.
constexpr std::string_view kIndicatorRemoved = kThinkingRemoved;

// The indicator for suggestion `selected` (from 1) of three.
std::string indicator(int selected)
{
    return std::format("  Suggestion {} of 3 · Ctrl+↑/↓ to cycle", selected);
}

// A reply with three commands.
ai::CommandReplyResult three_reply()
{
    return commands_reply(
        {{.command = "ls -lt", .description = "Newest first"},
         {.command = "ls -ltr", .description = "Oldest first"},
         {.command = std::string(kLongCommand), .description = "Big files"}});
}

// Asks for "list files", plays bash's acknowledgement of `ls -lt` in `mode`, and waits for the
// indicator. Nothing is sent to bash after that yet.
void ask_and_show_first(LiveCore& core, const CommandProvider& provider, std::string_view mode = "emacs")
{
    ask(core, 1, "list files\0"s, "list files");
    ASSERT_TRUE(provider.wait_for_requests(1));
    const std::optional<PlaceCommand> place = wait_for_place(core);
    ASSERT_TRUE(place) << core.answers();
    reply_to_place(core, *place, "placed", "ls -lt", mode);
    ASSERT_TRUE(core.wait_for(indicator(1))) << core.shown();
    EXPECT_EQ(core.sent_to_bash(), "list files\x18\x06\x18\x02");
}

// Types `key` and plays bash's acknowledgement, in `mode`, of the `count`th placement, which
// must place `command` over `line`. Waits for the indicator of `selected`.
void cycle_to(
    LiveCore& core,
    std::string_view key,
    std::string_view line,
    std::string_view command,
    std::size_t count,
    int selected,
    std::string_view mode = "emacs")
{
    const std::size_t before = core.shown().size();
    core.type(key);
    const std::optional<PlaceCommand> place = wait_for_place(core, count);
    ASSERT_TRUE(place) << core.answers();
    EXPECT_EQ(place->expected, to_hex(line));
    EXPECT_EQ(place->command, to_hex(command));
    reply_to_place(core, *place, "placed", command, mode);
    ASSERT_TRUE(core.wait_for(indicator(selected), before)) << ::testing::PrintToString(core.shown().substr(before));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x02") << "the replace key only: never Enter, never the arrow";
}

TEST(SuggestionCore, CtrlUpAndDownCycleThroughTheSuggestionsWrappingWithoutARequest)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask_and_show_first(core, provider);
    const std::size_t placed = core.shown().size();
    // Each over the command selected before, which bash replaces only if it is still exactly
    // that (SUG-4, SUG-9).
    cycle_to(core, kNext, "ls -lt", "ls -ltr", 2, 2);
    cycle_to(core, kNext, "ls -ltr", kLongCommand, 3, 3);
    cycle_to(core, kNext, kLongCommand, "ls -lt", 4, 1);
    cycle_to(core, kPrevious, "ls -lt", kLongCommand, 5, 3);
    cycle_to(core, kPrevious, kLongCommand, "ls -ltr", 6, 2);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U) << "cycling asks nothing";
    EXPECT_EQ(core.shown().find(kThinkingText, placed), std::string::npos) << "no thinking line for a cycle";
    EXPECT_EQ(core.shown().find(kBell), std::string::npos);
    EXPECT_EQ(
        core.placement_outcome(), std::optional<PlacementOutcome>(placement_outcome::Placed{.command = "ls -ltr"}));
}

TEST(SuggestionCore, ACycledCommandAppearsAtOnceAndTheIndicatorAfterIt)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask_and_show_first(core, provider);
    const std::size_t before = core.shown().size();
    core.type(kNext);
    core.type(kNext);
    // The second Ctrl+Down came while bash placed the first: discarded, not queued.
    acknowledge_placement(core, "ls -lt", "ls -ltr", 2);
    ASSERT_TRUE(core.wait_for(indicator(2), before));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x02");
    core.type(kNext);
    acknowledge_placement(core, "ls -ltr", kLongCommand, 3);
    // Readline's redraw of a long command: written as it comes, not typed (SUG-12 is for a new
    // command only), with the indicator below it.
    const std::size_t cycled = core.shown().size();
    core.push(output(redraw(kLongCommand)));
    const Snapshots snapshots = snapshots_until(core, redraw(kLongCommand), cycled);
    EXPECT_LT(snapshots.elapsed, 150ms);
    ASSERT_TRUE(core.wait_for(indicator(3), cycled));
    const std::string after = core.shown().substr(cycled);
    EXPECT_LT(after.find(kIndicatorRemoved), after.find(redraw(kLongCommand))) << "removed before the redraw";
    EXPECT_LT(after.find(redraw(kLongCommand)), after.rfind(indicator(3))) << "drawn again after it";
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

TEST(SuggestionCore, TheIndicatorWaitsForTheTypedCommandAndFollowsResizes)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask(core, 1, "list files\0"s, "list files");
    ASSERT_TRUE(provider.wait_for_requests(1));
    const std::optional<PlaceCommand> place = wait_for_place(core);
    ASSERT_TRUE(place);
    const std::size_t before = core.shown().size();
    // Readline's redraw first, then the acknowledgement, as bash writes them.
    core.push(output(
        redraw("ls -lt"),
        {core.message(
            std::format(
                "placement;request={};outcome=placed;mode=emacs;line={};point=6", place->request, to_hex("ls -lt")))}));
    ASSERT_TRUE(core.wait_for(indicator(1), before));
    const std::string shown = core.shown().substr(before);
    EXPECT_LT(shown.find("ls -lt"), shown.find(indicator(1))) << "drawn once the command is fully shown";
    // A narrower terminal: drawn again at its width, before the last column.
    const std::size_t resized = core.shown().size();
    core.resize(WindowSize{.rows = 24, .columns = 20});
    ASSERT_TRUE(core.wait_for("  Suggestion 1 of 3\x1b[39m", resized)) << core.shown().substr(resized);
    core.push(event::OutputClosed{});
    core.finish();
}

// How many `place` commands the core has written.
std::size_t place_count(const LiveCore& core)
{
    const std::string answers = core.answers();
    std::size_t count = 0;
    for (std::size_t at = answers.find(" place "); at != std::string::npos; at = answers.find(" place ", at + 1))
    {
        ++count;
    }
    return count;
}

TEST(SuggestionCore, CursorMovementKeepsSuggestionModeAndAnyOtherKeyEndsIt)
{
    struct Case
    {
        std::string_view mode;
        std::vector<std::string_view> movement;
        std::string_view edit;
    };
    const std::vector<Case> cases = {
        {"emacs",
         {"\x1b[D", "\x1bOC", "\x1b[1;5D", "\x1b[1;5C", "\x1b[H", "\x1b[F", "\x1b[1~", "\x1b[4~", "\x01", "\x05",
          "\x02", "\x06", "\033b", "\033f", "\x1b[D\x1b[D"},
         "x"},
        // In vi, Escape leaves insert mode, which edits nothing; C-a is not movement there.
        {"vi", {"\x1b[D", "\x1bOD", "\x1b[H", "\x1b"}, "\x01"},
    };
    for (const Case& test : cases)
    {
        const CommandProvider provider(three_reply());
        LiveCore core(&provider);
        ask_and_show_first(core, provider, test.mode);
        std::size_t count = 1;
        for (const std::string_view key : test.movement)
        {
            const std::size_t before = core.shown().size();
            core.type(key);
            EXPECT_EQ(core.sent_to_bash(), key) << test.mode << ": forwarded unchanged";
            // The cursor may have left the end of the line: the indicator goes, and stays away.
            ASSERT_TRUE(core.wait_for(kIndicatorRemoved, before)) << test.mode;
            core.watch(50ms);
            EXPECT_EQ(core.shown().find("Suggestion", before), std::string::npos) << test.mode;
            // Still suggestion mode: Ctrl+Down and Ctrl+Up cycle, and the indicator is back.
            cycle_to(core, kNext, "ls -lt", "ls -ltr", ++count, 2, test.mode);
            cycle_to(core, kPrevious, "ls -ltr", "ls -lt", ++count, 1, test.mode);
        }
        // Any other key may edit: forwarded, and Ctrl+Up and Ctrl+Down are bash's again.
        core.type(test.edit);
        EXPECT_EQ(core.sent_to_bash(), test.edit) << test.mode;
        core.type(kNext);
        EXPECT_EQ(core.sent_to_bash(), kNext) << test.mode;
        core.watch(100ms);
        EXPECT_EQ(place_count(core), count) << test.mode << ": no placement after an edit";
        core.push(event::OutputClosed{});
        core.finish();
    }
}

TEST(SuggestionCore, CtrlKeysReachBashOutsideSuggestionModeAndCtrlLeftAndRightAlways)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    core.push(output("$ ", {core.message("ask-available"), core.message("prompt")}));
    // Before any suggestion.
    core.type(kNext);
    core.type(kPrevious);
    EXPECT_EQ(core.sent_to_bash(), std::string(kNext) + std::string(kPrevious));
    ask_and_show_first(core, provider);
    // In suggestion mode, Ctrl+Left and Ctrl+Right still reach bash.
    core.type("\x1b[1;5D");
    core.type("\x1b[1;5C");
    EXPECT_EQ(core.sent_to_bash(), "\x1b[1;5D\x1b[1;5C");
    // Up and Down are history: forwarded, and they end suggestion mode.
    core.type("\x1b[A");
    core.type(kNext);
    EXPECT_EQ(core.sent_to_bash(), "\x1b[A" + std::string(kNext));
    // A new prompt ends it too.
    core.push(output("$ ", {core.message("prompt")}));
    core.type(kPrevious);
    EXPECT_EQ(core.sent_to_bash(), kPrevious);
    // Inside a paste, the bytes are pasted text.
    core.type("\x1b[200~");
    core.type(kNext);
    core.type("\x1b[201~");
    EXPECT_EQ(core.sent_to_bash(), "\x1b[200~" + std::string(kNext) + "\x1b[201~");
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(place_count(core), 1U);
}

TEST(SuggestionCore, EnterRemovesTheIndicatorAndIsForwarded)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask_and_show_first(core, provider);
    const std::size_t before = core.shown().size();
    core.type("\r");
    EXPECT_EQ(core.sent_to_bash(), "\r");
    ASSERT_TRUE(core.wait_for(kIndicatorRemoved, before));
    // Bash runs the line and shows its output: the indicator does not come back.
    core.push(output("\r\nlisted\r\n", {core.message("start")}));
    core.push(output("$ ", {core.message("prompt")}));
    core.watch(100ms);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(core.shown().find("Suggestion", before), std::string::npos);
}

TEST(SuggestionCore, TheToggleSuspendsSuggestionModeAndBringsBackTheSelectedSuggestion)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask_and_show_first(core, provider);
    cycle_to(core, kNext, "ls -lt", "ls -ltr", 2, 2);
    // The shortcut: bash puts the question back. Ctrl+Up and Ctrl+Down are then bash's.
    std::size_t before = core.shown().size();
    core.type("\0"s);
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    core.push(output(redraw("list files"), {core.message("toggled;id=2;shown=question")}));
    ASSERT_TRUE(core.wait_for(redraw("list files"), before));
    core.type(kNext);
    EXPECT_EQ(core.sent_to_bash(), kNext);
    core.watch(100ms);
    EXPECT_EQ(core.shown().find("Suggestion", before), std::string::npos) << "no indicator over the question";
    // Again: bash brings back the selected command, the second, and suggestion mode resumes
    // with it, not with the first (SUG-10).
    before = core.shown().size();
    core.type("\0"s);
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    core.push(output(redraw("ls -ltr"), {core.message("toggled;id=3;shown=command")}));
    ASSERT_TRUE(core.wait_for(indicator(2), before));
    cycle_to(core, kNext, "ls -ltr", kLongCommand, 3, 3);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

TEST(SuggestionCore, EscapeInEmacsPutsTheQuestionBackThroughBashsToggle)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask_and_show_first(core, provider);
    cycle_to(core, kNext, "ls -lt", "ls -ltr", 2, 2);
    const std::size_t before = core.shown().size();
    core.type("\x1b");
    // The ask sequence in its place, never Escape (SUG-11).
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    ASSERT_TRUE(core.wait_for(kIndicatorRemoved, before));
    core.push(output(redraw("list files"), {core.message("toggled;id=2;shown=question")}));
    // Keys reach bash at once: nothing was held.
    core.type("a");
    EXPECT_EQ(core.sent_to_bash(), "a");
    // Had the line been edited after all, bash's handshake would ask: nothing is held, so Ben
    // declines and no request is made.
    core.push(output("", {core.message("activate;id=3")}));
    core.watch(100ms);
    EXPECT_NE(core.answers().find(" decline 3\n"), std::string::npos) << core.answers();
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

// D-28: until bash answers the toggle Esc asked for, keys are discarded, so no AI shortcut
// reaches bash behind it and no answer can be taken for another's.
TEST(SuggestionCore, KeysAfterEscapeInEmacsAreDiscardedUntilBashAnswers)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask_and_show_first(core, provider);
    core.type("\x1b");
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    // The shortcut and Enter, before bash answers: discarded, never held or replayed.
    core.type("\0"s);
    core.type("\r");
    core.type("x");
    EXPECT_EQ(core.sent_to_bash(100ms), "");
    core.push(output(redraw("list files"), {core.message("toggled;id=2;shown=question")}));
    EXPECT_EQ(core.sent_to_bash(100ms), "") << "nothing replayed";
    // Afterwards, keys are the user's again: the shortcut toggles, and Enter is forwarded.
    core.type("\0"s);
    EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
    core.push(output(redraw("ls -lt"), {core.message("toggled;id=3;shown=command")}));
    core.type("\r");
    EXPECT_EQ(core.sent_to_bash(), "\r");
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

TEST(SuggestionCore, AfterEscapeADeclinedLineOrNoAnswerLetsKeysThroughAgain)
{
    {
        // Bash found the line edited after all: it declines, and keys reach it again.
        const CommandProvider provider(three_reply());
        LiveCore core(&provider);
        ask_and_show_first(core, provider);
        core.type("\x1b");
        EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
        core.push(output("", {core.message("activate;id=2")}));
        core.watch(100ms);
        EXPECT_NE(core.answers().find(" decline 2\n"), std::string::npos) << core.answers();
        core.type("a");
        EXPECT_EQ(core.sent_to_bash(100ms), "");
        core.push(output("", {core.message("declined;id=2")}));
        core.watch(50ms);
        core.type("b");
        EXPECT_EQ(core.sent_to_bash(), "b");
        core.push(event::OutputClosed{});
        core.finish();
        EXPECT_EQ(provider.requests().size(), 1U);
    }
    {
        // No answer: after the activation timeout, keys reach bash again.
        const CommandProvider provider(three_reply());
        LiveCore core(&provider);
        ask_and_show_first(core, provider);
        core.type("\x1b");
        EXPECT_EQ(core.sent_to_bash(), "\x18\x06");
        core.type("a");
        EXPECT_EQ(core.sent_to_bash(100ms), "");
        core.watch(readline::kActivationTimeout + 200ms);
        core.type("b");
        EXPECT_EQ(core.sent_to_bash(), "b");
        core.push(event::OutputClosed{});
        core.finish();
    }
}

TEST(SuggestionCore, EscapeInViIsForwardedAndKeepsSuggestionMode)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask_and_show_first(core, provider, "vi");
    core.type("\x1b");
    EXPECT_EQ(core.sent_to_bash(), "\x1b");
    cycle_to(core, kNext, "ls -lt", "ls -ltr", 2, 2, "vi");
    core.type("\x1b");
    EXPECT_EQ(core.sent_to_bash(), "\x1b") << "still vi, as bash reported";
    core.push(event::OutputClosed{});
    core.finish();
}

TEST(SuggestionCore, ARefusedCycleEndsSuggestionModeAndKeepsTheLine)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask_and_show_first(core, provider);
    const std::size_t before = core.shown().size();
    // A key Ben took for movement changed the line, through a binding of the user's own.
    core.type(kNext);
    const std::optional<PlaceCommand> place = wait_for_place(core, 2);
    ASSERT_TRUE(place);
    reply_to_place(core, *place, "changed", "ls -lt --mine");
    ASSERT_TRUE(core.wait_for("The line changed", before)) << core.shown().substr(before);
    EXPECT_NE(core.shown().find(kBell, before), std::string::npos);
    // The line is the user's: Ctrl+Down is bash's.
    EXPECT_EQ(core.sent_to_bash(), "\x18\x02");
    core.type(kNext);
    EXPECT_EQ(core.sent_to_bash(), kNext);
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(place_count(core), 2U);
    EXPECT_EQ(
        core.placement_outcome(),
        std::optional<PlacementOutcome>(placement_outcome::Refused{.result = readline::PlacementResult::Changed}));
}

TEST(SuggestionCore, OneSuggestionHasNothingToCycle)
{
    const CommandProvider provider(commands_reply({{.command = "ls -lt", .description = "Newest first"}}));
    LiveCore core(&provider);
    ask(core, 1, "list files\0"s, "list files");
    ASSERT_TRUE(provider.wait_for_requests(1));
    acknowledge_placement(core, "list files", "ls -lt");
    ASSERT_TRUE(core.wait_for("  Suggestion 1 of 1\x1b[39m")) << core.shown();
    EXPECT_EQ(core.shown().find("to cycle"), std::string::npos);
    EXPECT_EQ(core.sent_to_bash(), "list files\x18\x06\x18\x02");
    // Taken, as in suggestion mode, but there is nothing else to show.
    core.type(kNext);
    core.type(kPrevious);
    EXPECT_EQ(core.sent_to_bash(), "");
    core.push(event::OutputClosed{});
    core.finish();
    EXPECT_EQ(place_count(core), 1U);
}

TEST(SuggestionCore, ANewRequestReplacesTheSuggestions)
{
    const CommandProvider provider(three_reply());
    LiveCore core(&provider);
    ask_and_show_first(core, provider);
    cycle_to(core, kNext, "ls -lt", "ls -ltr", 2, 2);
    // An edit, then the shortcut: bash asks about the edited line.
    core.type("x");
    core.type("\0"s);
    EXPECT_EQ(core.sent_to_bash(), "x\x18\x06");
    core.push(output("", {core.message("activate;id=2")}));
    core.push(output("", {core.message(std::format("focused;id=2;line={};point=8", to_hex("ls -ltrx")))}));
    ASSERT_TRUE(provider.wait_for_requests(2));
    // The new reply's first command over the edited line, and its indicator from the start.
    const std::size_t before = core.shown().size();
    acknowledge_placement(core, "ls -ltrx", "ls -lt", 3);
    ASSERT_TRUE(core.wait_for(indicator(1), before));
    EXPECT_EQ(core.sent_to_bash(), "\x18\x02");
    cycle_to(core, kNext, "ls -lt", "ls -ltr", 4, 2);
    core.push(event::OutputClosed{});
    core.finish();
}

// A made-up conversation for the shelf's keys and placement.
Transcript sample_conversation()
{
    Transcript transcript;
    const auto suggestion = [](std::string_view command, std::string_view description)
    {
        return Suggestion{.command = CommandLine::create(command).value(), .description = std::string(description)};
    };
    const std::uint64_t first = transcript.submit("how do I find the biggest files under this folder?");
    transcript.resolve(
        first, AssistantReply{
                   .text = "du adds up the space each entry uses, and sort puts the biggest at the end.",
                   .commands = {
                       suggestion("du -ah . | sort -h | tail", "The biggest files and folders under this one."),
                       suggestion("find . -type f -size +100M", "Only the files over 100 MiB."),
                   }});
    transcript.resolve(transcript.submit("undo my last commit but keep the changes"), Cancelled{});
    transcript.resolve(transcript.submit("why is the port already in use?"), Failed{.message = "No reply in time."});
    const std::uint64_t fourth = transcript.submit("show hidden files too");
    transcript.resolve(
        fourth,
        AssistantReply{
            .text = "", .commands = {suggestion("ls -la", "Every entry, hidden ones included, with its details.")}});
    transcript.submit("compress the logs folder");
    return transcript;
}

class AskSession
{
public:
    // `history`: requests already in AI History, oldest first. `history_fails`: the
    // database loses its tables once they are added, so its next use fails.
    explicit AskSession(
        const ai::Provider& provider,
        const std::optional<std::string>& bashrc = std::nullopt,
        AiShortcut shortcut = AiShortcut::CtrlSpace,
        const std::vector<std::string>& history = {},
        bool history_fails = false,
        bool shelf = false,
        const ShelfOptions& shelf_options = {},
        const Transcript& conversation = sample_conversation())
        : dir_(SessionDir::create().value()), fifo_(dir_.create_pipe().value()), home_(support::make_home(dir_, bashrc))
    {
        enlarge(screen_);
        SessionToken token = SessionToken::generate().value();
        const std::filesystem::path script =
            dir_.create_private_file("readline-integration.bash", kIntegrationScript).value();
        ChildCommand command = support::bash_in(home_);
        command.arguments = {"--init-file", script.string()};
        command.environment.insert_or_assign("BEN_COMMAND_FIFO", fifo_.string());
        const AiShortcutKey& key = ai_shortcut_key(shortcut);
        command.environment.insert_or_assign("BEN_AI_SHORTCUT", std::string(key.readline));
        command.environment.insert_or_assign("BEN_AI_SHORTCUT_NAME", std::string(key.name));
        if (shelf)
        {
            const AiShortcutKey& focus = ai_shortcut_key(shelf_options.focus_shortcut);
            command.environment.insert_or_assign("BEN_FOCUS_KEY", std::string(focus.readline));
            command.environment.insert_or_assign("BEN_FOCUS_KEY_NAME", std::string(focus.name));
        }
        support::deliver_token(token, dir_, command);
        session_.emplace(ShellSession::spawn(WindowSize{.rows = 24, .columns = 80}, command).value());
        output_ = start_output_reader(session_->master(), events_, stop_.descriptor());
        core_ = std::jthread(
            [this, &provider, shortcut, history, history_fails, shelf, shelf_options, conversation,
             token = std::move(token), pty = PtyWriter::start(session_->master()).value()]() mutable
            {
                {
                    Core core(std::move(pty), screen_.write_end.get(), std::move(token), readline::LineAccess(fifo_));
                    core.set_assistant(Assistant{.provider = &provider, .replies = events_});
                    SessionHistory requests = SessionHistory::open().value();
                    for (const std::string& request : history)
                    {
                        const std::optional<std::int64_t> id =
                            requests.request_submitted(request, ai::reply_source::LocalStandIn{});
                        requests.request_ended(id.value(), RequestEnd{.status = RequestEnd::Status::Unable});
                    }
                    if (history_fails)
                    {
                        EXPECT_TRUE(requests.database()
                                        .connection()
                                        .execute_batch(
                                            "DROP TABLE ai_suggestion; DROP TABLE ai_response; "
                                            "DROP TABLE message;")
                                        .has_value());
                    }
                    core.set_session_history(std::move(requests));
                    core.set_ai_shortcut(shortcut);
                    core.set_screen_size(
                        [this]
                        {
                            return size_.load();
                        });
                    if (shelf)
                    {
                        core.set_pty_resize(
                            [this](WindowSize size)
                            {
                                pty_rows_ = size.rows;
                                session_->resize(size);
                            });
                        core.enable_shelf({}, shelf_options, conversation);
                    }
                    result_ = core.run(events_);
                    ask_outcome_ = core.ask_outcome();
                    ask_conflict_ = core.ask_conflict();
                    placement_outcome_ = core.placement_outcome();
                    recalled_after_ = core.session_history()->recall();
                    executions_after_ = read_executions(*core.session_history());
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

    // The rows the core last gave bash's terminal, with the shelf.
    [[nodiscard]] std::uint16_t pty_rows() const
    {
        return pty_rows_.load();
    }
    // Changes the terminal's size and tells the core, as the signal watcher does with the
    // shelf: the core resizes bash's terminal itself.
    void resize_screen(WindowSize size)
    {
        size_.store(size);
        ASSERT_TRUE(events_.push(event::Resized{}));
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
    // How the last placement ended, once the core has finished.
    [[nodiscard]] const std::optional<PlacementOutcome>& placement_outcome() const
    {
        return placement_outcome_;
    }
    // What recall would list once the core has finished, newest first.
    [[nodiscard]] const std::vector<std::string>& recalled_after() const
    {
        return recalled_after_;
    }
    // What Execution History holds once the core has finished, oldest first.
    [[nodiscard]] const std::vector<RecordedExecution>& executions_after() const
    {
        return executions_after_;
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
    std::vector<std::string> recalled_after_;
    std::vector<RecordedExecution> executions_after_;
    std::atomic<WindowSize> size_ = WindowSize{.rows = 24, .columns = 80};
    std::atomic<std::uint16_t> pty_rows_ = 24;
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

// The shortcuts the keymap tests use: each kind of key in the list, the three Ctrl keys having
// different readline defaults.
constexpr AiShortcut kSampleShortcuts[] = {
    AiShortcut::CtrlBracket, AiShortcut::CtrlSpace, AiShortcut::CtrlCaret, AiShortcut::F2, AiShortcut::F5};

TEST(AskWithBash, TheShortcutsSendTheLineAndPlaceTheFirstSuggestionInEveryKeymapAndNeverRunIt)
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
    for (const AiShortcut shortcut : kSampleShortcuts)
    {
        for (const Case& test : cases)
        {
            const std::string_view key = ai_shortcut_key(shortcut).bytes;
            SCOPED_TRACE(ai_shortcut_key(shortcut).name);
            const CommandProvider provider(suggested_reply());
            AskSession session(provider, test.bashrc, shortcut);
            if (test.before_key.empty())
            {
                // The text and the key in one read, as fast typing delivers them.
                session.type(std::string(kAskedLine) + std::string(key));
            }
            else
            {
                session.type(kAskedLine);
                ASSERT_TRUE(session.wait_for(kAskedLine));
                session.type(test.before_key);
                session.watch(800ms);
                session.type(key);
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

// D-27: at a continuation prompt the AI shortcut asks nothing and changes nothing. After
// Enter, Ben does not recognize the shortcut until bash's next prompt, so the key reaches
// bash's own binding, which Ben declines.
TEST(AskWithBash, TheShortcutAtAContinuationPromptAsksNothingInEveryKeymap)
{
    const std::pair<const char*, const char*> cases[] = {{"emacs", "set -o emacs\n"}, {"vi", "set -o vi\n"}};
    for (const auto& [name, bashrc] : cases)
    {
        SCOPED_TRACE(name);
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, bashrc, AiShortcut::CtrlBracket);
        const std::string_view key = ai_shortcut_key(AiShortcut::CtrlBracket).bytes;
        session.type("for w in one two; do\r");
        ASSERT_TRUE(session.wait_for("> ")) << session.shown();
        const std::size_t from = session.shown().size();
        session.type("echo con\"\"tinued-$w");
        ASSERT_TRUE(session.wait_for("tinued-$w", from));
        session.type(key);
        session.watch(kRunWait);
        // The key is typed alone too, in case the first was taken with the text.
        session.type(key);
        session.watch(kRunWait);
        EXPECT_TRUE(provider.requests().empty()) << "no request from a continuation prompt";
        EXPECT_EQ(session.shown().find("Thinking"), std::string::npos) << session.shown();
        EXPECT_EQ(session.shown().find(kSuggested), std::string::npos) << "nothing placed";
        EXPECT_EQ(session.shown().find("continued-one"), std::string::npos) << "nothing ran";
        // The line is still the user's: finishing the loop runs it as typed.
        session.type("\rdone\r");
        ASSERT_TRUE(session.wait_for("continued-two\r\n", from)) << session.shown();
        EXPECT_NE(session.shown().find("continued-one\r\n", from), std::string::npos);
        // Back at the prompt, the shortcut asks again.
        ASSERT_TRUE(session.wait_for("$ ", session.shown().size() - 2));
        session.type(std::string(kAskedLine) + std::string(key));
        ASSERT_TRUE(provider.wait_for_requests(1)) << session.shown();
        EXPECT_EQ(provider.requests().at(0).line(), kAskedLine);
        // Placed before bash stops, so the placement is not written to a closed pipe.
        ASSERT_TRUE(session.wait_for(kSuggested, from)) << session.shown();
        session.finish();
        EXPECT_EQ(provider.requests().size(), 1U);
    }
}

// CMD-6: when no command can be placed, the status says why in Ben's words, the question
// stays on the line, and nothing runs.
TEST(AskWithBash, NoPlaceableCommandSaysWhyAndKeepsTheQuestion)
{
    const CommandProvider provider(commands_reply(
        {{.command = "echo un\nsafe-marker", .description = "Splits \x1b[2Jthe line"},
         {.command = "printf 'x\x1b[2J'", .description = "Escape"}}));
    AskSession session(provider, std::nullopt, AiShortcut::CtrlBracket);
    session.type(std::string(kAskedLine) + std::string(ai_shortcut_key(AiShortcut::CtrlBracket).bytes));
    ASSERT_TRUE(provider.wait_for_requests(1));
    ASSERT_TRUE(session.wait_for("No suggested command could be placed: the first is split over several lines."))
        << session.shown();
    session.watch(kRunWait);
    EXPECT_EQ(session.shown().find("safe-marker"), std::string::npos) << "never shown or run";
    EXPECT_EQ(session.shown().find("Splits"), std::string::npos) << "the description is never shown";
    EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << "the question did not run";
    // The line is still the question: Enter runs only that.
    EXPECT_TRUE(session.enter_until(kAskedLineRan)) << session.shown();
    session.finish();
    EXPECT_EQ(session.shown().find("safe-marker"), std::string::npos);
    EXPECT_EQ(session.placement_outcome(), std::nullopt);
    EXPECT_EQ(session.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Suggested{.suggestions = {}}));
}

TEST(AskWithBash, TheShortcutTwiceInOneReadCancelsAndOnceMoreAsks)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider);
    // Twice in one read: the second, held behind the first, cancels it before it is sent.
    session.type(std::string(kAskedLine) + "\0\0"s);
    session.watch(kRunWait);
    EXPECT_TRUE(provider.requests().empty());
    // Once more: the request is sent, and its command placed.
    session.type("\0"s);
    ASSERT_TRUE(provider.wait_for_requests(1));
    ASSERT_TRUE(session.wait_for(kSuggested)) << session.shown();
    session.watch(kRunWait);
    EXPECT_EQ(provider.requests().at(0).line(), kAskedLine);
    EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos);
    EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos);
    EXPECT_TRUE(session.enter_until(kSuggestedRan));
    session.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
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
        // Only spaces.
        AskSession session(provider);
        session.type("   \0"s);
        ASSERT_TRUE(session.wait_for(kBell));
        session.finish();
        EXPECT_EQ(
            session.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Refused{.error = RequestLineError::Blank}));
    }
    {
        // Nothing typed, and nothing to recall yet (AIH-5).
        AskSession session(provider);
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for("No requests to recall yet.")) << session.shown();
        session.finish();
        EXPECT_EQ(session.ask_outcome(), std::nullopt);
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
    for (const AiShortcut shortcut : kSampleShortcuts)
    {
        const std::string key = std::format("\"{}\" \"__ben_ask \\\"$_\\\"\"", ai_shortcut_key(shortcut).readline);
        SCOPED_TRACE(key);
        const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
        AskSession session(provider, std::nullopt, shortcut);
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
        EXPECT_EQ(count("\"\\C-x\\C-f\" \"__ben_ask \\\"$_\\\"\""), 3U) << session.shown();
        // The Down-arrow restore of earlier versions is gone. Its sequence now reports the line
        // (HIST-15).
        EXPECT_EQ(count("\\C-x\\C-n"), count("\"\\C-x\\C-n\" \"__ben_report_line \\\"$_\\\"\"")) << session.shown();
        EXPECT_EQ(count(key), 3U) << session.shown();
        session.finish();
    }
}

TEST(AskWithBash, AnFKeySplitAcrossReadsReachesBashsOwnBindingAndRunsNothing)
{
    for (const AiShortcut shortcut : {AiShortcut::F2, AiShortcut::F5})
    {
        for (const char* bashrc : {"set -o emacs\n", "set -o vi\n"})
        {
            const std::string_view key = ai_shortcut_key(shortcut).bytes;
            SCOPED_TRACE(std::format("{} {}", ai_shortcut_key(shortcut).name, bashrc));
            const CommandProvider provider(commands_reply({{.command = "ls", .description = "List"}}));
            AskSession session(provider, std::string(bashrc), shortcut);
            session.type(kAskedLine);
            ASSERT_TRUE(session.wait_for(kAskedLine)) << session.shown();

            // Escape and the rest of the key in two reads, within readline's key sequence timeout:
            // Ben does not see the key, so bash's own binding calls the handler, which Ben
            // declines. The line stays and is not run, and nothing is sent.
            session.type(key.substr(0, 1));
            session.watch(100ms);
            session.type(key.substr(1));
            session.watch(1500ms);
            EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << session.shown();
            EXPECT_TRUE(provider.requests().empty());
            session.finish();
        }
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

// The toggle (SUG-10, TEST-44) and the typing effect (SUG-12), with real bash in every keymap.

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
    // The prompt after it, shown only once Ben has its report. A shortcut typed earlier reaches
    // bash while Ben takes the command to be running, and asks nothing.
    ASSERT_TRUE(session.wait_for("$ ", session.shown().find("history-two\r\n"))) << keymap.name;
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

TEST(AskWithBash, TheShortcutTogglesTheQuestionAndTheCommandInEveryKeymapWithoutARequest)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        // Question, command, question: each at once, from bash alone.
        for (const std::string_view line : {kAskedLine, kSuggested, kAskedLine})
        {
            const std::size_t before = session.shown().size();
            session.type("\0"s);
            ASSERT_TRUE(session.wait_for(line, before))
                << keymap.name << ": " << ::testing::PrintToString(session.shown().substr(before));
        }
        session.watch(kRunWait);
        // The question is on the line: Enter runs it, and the command never ran.
        EXPECT_TRUE(session.enter_until(kAskedLineRan)) << keymap.name;
        session.finish();
        EXPECT_EQ(provider.requests().size(), 1U) << keymap.name << ": no request for a toggle";
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name;
    }
}

// D-28: Ctrl+] and Enter in one read over the question restore the command and never run it;
// a fresh Enter, once the command is shown, does.
TEST(AskWithBash, EnterRightAfterTheToggleNeverRunsTheRestoredCommandInEveryKeymap)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        std::size_t before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kAskedLine, before)) << keymap.name;
        session.watch(200ms);
        // The exact sequence that ran the command before the fix.
        before = session.shown().size();
        session.type("\0\r"s);
        ASSERT_TRUE(session.wait_for(kSuggested, before)) << keymap.name << ": " << session.shown();
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name << ": not executed";
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << keymap.name;
        EXPECT_NE(session.shown().find(kBell, before), std::string::npos) << keymap.name << ": the bell";
        // The deliberate Enter runs the command shown.
        EXPECT_TRUE(session.enter_until(kSuggestedRan)) << keymap.name << ": " << session.shown();
        session.finish();
        EXPECT_EQ(provider.requests().size(), 1U) << keymap.name;
    }
}

// D-28: Esc in emacs, then the AI shortcut and Enter before bash has answered the Esc. The
// first toggle's answer once ended the shortcut's hold, and the Enter ran the command the
// second toggle restored. Now the keys after Esc are discarded until bash answers it.
TEST(AskWithBash, EscapeThenTheShortcutAndEnterNeverRunTheCommand)
{
    for (int attempt = 0; attempt < 3; ++attempt)
    {
        SCOPED_TRACE(attempt);
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(kKeymaps[0].bashrc));
        ask_and_place_in(session, provider, kKeymaps[0]);
        session.watch(300ms);
        const std::size_t before = session.shown().size();
        // The exact sequence that ran the command before the fix.
        session.type("\x1b");
        session.type("\0\r"s);
        ASSERT_TRUE(session.wait_for(kAskedLine, before)) << session.shown().substr(before);
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << "the command never ran";
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << "nor the question";
        // Deliberately: the shortcut brings the command back, and Enter runs it.
        const std::size_t shown = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kSuggested, shown)) << session.shown().substr(shown);
        session.watch(200ms);
        EXPECT_TRUE(session.enter_until(kSuggestedRan)) << session.shown();
        session.finish();
        EXPECT_EQ(provider.requests().size(), 1U);
    }
}

// D-28: Ctrl+O, which runs the line in emacs mode, behind the AI shortcut or while the command
// is typed out, never runs it.
TEST(AskWithBash, CtrlONeverRunsARestoredOrTypedCommandInEmacs)
{
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(kKeymaps[0].bashrc));
        ask_and_place_in(session, provider, kKeymaps[0]);
        std::size_t before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kAskedLine, before));
        session.watch(200ms);
        before = session.shown().size();
        session.type("\0\x0f"s);
        ASSERT_TRUE(session.wait_for(kSuggested, before)) << session.shown().substr(before);
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << "not run by Ctrl+O";
        EXPECT_NE(session.shown().find(kBell, before), std::string::npos);
        EXPECT_TRUE(session.enter_until(kSuggestedRan));
        session.finish();
    }
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(kKeymaps[0].bashrc));
        session.type(kAskedLine);
        ASSERT_TRUE(session.wait_for(kAskedLine));
        const std::size_t before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for("$ " + std::string(kSuggested.substr(0, 6)), before)) << session.shown();
        session.type("\x0f");
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << "not run before it was seen";
        EXPECT_NE(session.shown().find(kBell, before), std::string::npos);
        EXPECT_TRUE(session.enter_until(kSuggestedRan));
        session.finish();
    }
}

TEST(AskWithBash, CursorMovementKeepsTheToggle)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        // Left and Home move the cursor without changing the line.
        session.type("\x1b[D");
        session.type("\x1b[H");
        session.watch(200ms);
        const std::size_t before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kAskedLine, before)) << keymap.name;
        session.watch(kRunWait);
        EXPECT_TRUE(session.enter_until(kAskedLineRan)) << keymap.name;
        session.finish();
        EXPECT_EQ(provider.requests().size(), 1U) << keymap.name;
    }
}

TEST(AskWithBash, AnEditedCommandIsNeverReplacedAndTheShortcutThenAsksAboutIt)
{
    for (const Keymap& keymap : {kKeymaps[0], kKeymaps[1]})
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        // The user's edit makes the line theirs: the shortcut does not toggle it away.
        session.type(" edi\"\"ted");
        ASSERT_TRUE(session.wait_for("edi\"\"ted")) << keymap.name;
        session.watch(200ms);
        const std::size_t before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(provider.wait_for_requests(2)) << keymap.name << ": " << session.shown();
        EXPECT_EQ(provider.requests().at(1).line(), std::string(kSuggested) + " edi\"\"ted") << keymap.name;
        // Placed before bash stops, so the placement is not written to a closed pipe.
        ASSERT_TRUE(session.wait_for(kSuggested, before)) << keymap.name << ": " << session.shown();
        session.finish();
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << keymap.name;
    }
}

TEST(AskWithBash, AnEditedQuestionIsANewRequestWhoseReplyReplacesTheSuggestions)
{
    for (const Keymap& keymap : {kKeymaps[0], kKeymaps[1]})
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        std::size_t before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kAskedLine, before)) << keymap.name;
        session.watch(200ms);
        // Two characters fewer: a different question.
        session.type("\x7f\x7f");
        session.watch(200ms);
        before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(provider.wait_for_requests(2)) << keymap.name << ": " << session.shown();
        const std::string edited(kAskedLine.substr(0, kAskedLine.size() - 2));
        EXPECT_EQ(provider.requests().at(1).line(), edited) << keymap.name;
        ASSERT_TRUE(session.wait_for(kSuggested, before)) << keymap.name;
        session.watch(kRunWait);
        // The new command toggles with the edited question, not the first one.
        before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(edited, before)) << keymap.name;
        session.watch(kRunWait);
        session.finish();
        EXPECT_EQ(provider.requests().size(), 2U) << keymap.name;
    }
}

TEST(AskWithBash, UpAndDownAfterAPlacementAreBashsHistory)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        const std::size_t before = session.shown().size();
        session.type("\x1b[A");
        ASSERT_TRUE(session.wait_for("ory-two", before)) << keymap.name;
        session.type("\x1b[A");
        ASSERT_TRUE(session.wait_for("ory-one", before)) << keymap.name;
        const std::size_t up_twice = session.shown().size();
        session.type("\x1b[B");
        session.type("\x1b[B");
        // Back at the unfinished line, as readline keeps it: the command.
        ASSERT_TRUE(session.wait_for(kSuggested, up_twice)) << keymap.name;
        session.watch(kRunWait);
        EXPECT_TRUE(session.enter_until(kSuggestedRan)) << keymap.name;
        session.finish();
        EXPECT_EQ(session.shown().find(kAskedLineRan), std::string::npos) << keymap.name;
    }
}

TEST(AskWithBash, TheShortcutCancelsAPendingRequestInEveryKeymap)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply(), true);
        AskSession session(provider, std::string(keymap.bashrc));
        session.type(kAskedLine);
        ASSERT_TRUE(session.wait_for(kAskedLine)) << keymap.name;
        if (!keymap.after_placement.empty())
        {
            session.type(keymap.after_placement);
            session.watch(800ms);
        }
        session.type("\0"s);
        ASSERT_TRUE(provider.wait_for_requests(1)) << keymap.name;
        ASSERT_TRUE(session.wait_for(kThinkingText)) << keymap.name;
        const std::size_t before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kThinkingRemoved, before)) << keymap.name;
        provider.release();
        session.watch(kRunWait);
        // The line is the question, as typed.
        EXPECT_TRUE(session.enter_until(kAskedLineRan)) << keymap.name;
        session.finish();
        EXPECT_EQ(session.ask_outcome(), std::optional<AskOutcome>(ask_outcome::Cancelled{})) << keymap.name;
        EXPECT_EQ(provider.requests().size(), 1U) << keymap.name;
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name;
    }
}

// Whether the screen showed the redraw's start without the whole command for a while: the
// command was typed out. Watches until `command` appears, and reports how long that took.
std::pair<bool, std::chrono::milliseconds> typed_out(AskSession& session, std::string_view command, std::size_t from)
{
    bool partial = false;
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < support::kWaitLimit)
    {
        session.watch(5ms);
        const std::string_view shown = std::string_view(session.shown()).substr(from);
        if (shown.find(command) != std::string_view::npos)
        {
            break;
        }
        // Part of the command after the prompt, but not all of it.
        if (shown.find("$ " + std::string(command.substr(0, 6))) != std::string_view::npos)
        {
            partial = true;
        }
    }
    return {partial, std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start)};
}

TEST(AskWithBash, ANewCommandIsTypedOutInEveryKeymapAndNothingRunsMeanwhile)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        session.type(kAskedLine);
        ASSERT_TRUE(session.wait_for(kAskedLine)) << keymap.name;
        if (!keymap.after_placement.empty())
        {
            session.type(keymap.after_placement);
            session.watch(800ms);
        }
        const std::size_t before = session.shown().size();
        session.type("\0"s);
        const auto [partial, elapsed] = typed_out(session, kSuggested, before);
        EXPECT_TRUE(partial) << keymap.name << ": " << ::testing::PrintToString(session.shown().substr(before));
        EXPECT_GE(elapsed, 250ms) << keymap.name;
        session.watch(kRunWait);
        // The line is the whole command, and only Enter runs it.
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name;
        EXPECT_TRUE(session.enter_until(kSuggestedRan)) << keymap.name;
        session.finish();
    }
}

TEST(AskWithBash, EnterWhileTheCommandIsTypedIsDiscardedAndAnotherKeyEditsTheWholeCommand)
{
    for (const bool enter : {true, false})
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider);
        session.type(kAskedLine);
        ASSERT_TRUE(session.wait_for(kAskedLine));
        const std::size_t before = session.shown().size();
        session.type("\0"s);
        // As soon as part of it is shown.
        const std::string start = "$ " + std::string(kSuggested.substr(0, 6));
        ASSERT_TRUE(session.wait_for(start, before)) << session.shown().substr(before);
        session.type(enter ? "\r" : " mo\"\"re");
        session.watch(kRunWait);
        if (enter)
        {
            EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << "not run before it was seen";
            EXPECT_NE(session.shown().find(kBell, before), std::string::npos);
            EXPECT_TRUE(session.enter_until(kSuggestedRan));
        }
        else
        {
            // Typed at the end of the whole command.
            EXPECT_TRUE(session.enter_until("suggested-command more\r\n")) << session.shown().substr(before);
        }
        session.finish();
    }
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

// Suggestion mode with real bash in every keymap (SUG-2 to SUG-6, SUG-11, TEST-38).

// The other two suggestions, and what running each displays. Each starts differently from the
// others, so readline draws it whole.
constexpr std::string_view kSecond = "printf '%s\\n' sec\"\"ond-command";
constexpr std::string_view kSecondRan = "second-command\r\n";
constexpr std::string_view kThird = "true; echo thi\"\"rd-command";
constexpr std::string_view kThirdRan = "third-command\r\n";

// A reply with `kSuggested`, `kSecond` and `kThird`, in that order.
ai::CommandReplyResult three_suggestions_reply()
{
    return commands_reply(
        {{.command = std::string(kSuggested), .description = "First"},
         {.command = std::string(kSecond), .description = "Second"},
         {.command = std::string(kThird), .description = "Third"}});
}

// Types `key` and waits until bash shows `line` with the indicator for `selected` of three.
void cycle_in(AskSession& session, std::string_view key, std::string_view line, int selected, const char* name)
{
    const std::size_t before = session.shown().size();
    session.type(key);
    ASSERT_TRUE(session.wait_for(line, before))
        << name << ": " << ::testing::PrintToString(session.shown().substr(before));
    ASSERT_TRUE(session.wait_for(std::format("Suggestion {} of 3", selected), before)) << name;
}

TEST(AskWithBash, CtrlUpAndDownCycleInEveryKeymapAndNothingRuns)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(three_suggestions_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        ASSERT_TRUE(session.wait_for("Suggestion 1 of 3 · Ctrl+↑/↓ to cycle")) << keymap.name;
        // Moving the cursor keeps suggestion mode.
        session.type("\x1b[D");
        session.watch(200ms);
        cycle_in(session, kNext, kSecond, 2, keymap.name);
        cycle_in(session, kNext, kThird, 3, keymap.name);
        cycle_in(session, kNext, kSuggested, 1, keymap.name);
        cycle_in(session, kPrevious, kThird, 3, keymap.name);
        session.watch(kRunWait);
        // Enter runs the command shown, as the user's own.
        EXPECT_TRUE(session.enter_until(kThirdRan)) << keymap.name;
        session.finish();
        EXPECT_EQ(provider.requests().size(), 1U) << keymap.name << ": cycling asks nothing";
        for (const std::string_view ran : {kSuggestedRan, kSecondRan, kAskedLineRan})
        {
            EXPECT_EQ(session.shown().find(ran), std::string::npos) << keymap.name << ": " << ran;
        }
    }
}

TEST(AskWithBash, TheToggleAfterCyclingBringsBackTheSelectedSuggestionInEveryKeymap)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(three_suggestions_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        cycle_in(session, kNext, kSecond, 2, keymap.name);
        session.watch(200ms);
        std::size_t before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kAskedLine, before)) << keymap.name;
        session.watch(200ms);
        // Over the question, Ctrl+Down is bash's own: the line stays.
        session.type(kNext);
        session.watch(200ms);
        before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(session.wait_for(kSecond, before)) << keymap.name;
        ASSERT_TRUE(session.wait_for("Suggestion 2 of 3", before)) << keymap.name;
        session.watch(kRunWait);
        EXPECT_TRUE(session.enter_until(kSecondRan)) << keymap.name;
        session.finish();
        EXPECT_EQ(provider.requests().size(), 1U) << keymap.name;
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name;
    }
}

TEST(AskWithBash, AnEditedSuggestionEndsSuggestionModeAndIsNeverReplaced)
{
    for (const Keymap& keymap : {kKeymaps[0], kKeymaps[1]})
    {
        const CommandProvider provider(three_suggestions_reply());
        AskSession session(provider, std::string(keymap.bashrc));
        ask_and_place_in(session, provider, keymap);
        session.type("; echo edi\"\"ted");
        ASSERT_TRUE(session.wait_for("edi\"\"ted")) << keymap.name;
        session.watch(200ms);
        // Ctrl+Down now reaches bash, which by default does nothing with it.
        const std::size_t before = session.shown().size();
        session.type(kNext);
        session.watch(300ms);
        EXPECT_EQ(session.shown().find("Suggestion 2", before), std::string::npos) << keymap.name;
        EXPECT_TRUE(session.enter_until("edited\r\n")) << keymap.name;
        session.finish();
        EXPECT_NE(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name << ": the edited line ran";
        EXPECT_EQ(session.shown().find(kSecondRan), std::string::npos) << keymap.name;
    }
}

TEST(AskWithBash, EscapeInEmacsPutsTheQuestionBackAndTheShortcutTheSelectedCommand)
{
    const CommandProvider provider(three_suggestions_reply());
    AskSession session(provider, "set -o emacs\n");
    ask_and_place_in(session, provider, kKeymaps[0]);
    cycle_in(session, kNext, kSecond, 2, "emacs");
    session.watch(200ms);
    std::size_t before = session.shown().size();
    session.type("\x1b");
    ASSERT_TRUE(session.wait_for(kAskedLine, before)) << ::testing::PrintToString(session.shown().substr(before));
    // Past readline's key sequence timeout: nothing of Escape reached readline as a prefix.
    session.watch(800ms);
    before = session.shown().size();
    session.type("\0"s);
    ASSERT_TRUE(session.wait_for(kSecond, before));
    session.watch(kRunWait);
    EXPECT_TRUE(session.enter_until(kSecondRan));
    session.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
}

// Recall with real bash in every keymap (AIH-5 to AIH-12, D-47, D-54, TEST-51). Under `tmux`, and
// in terminals that take Ctrl+Up and Ctrl+Down, recall is checked by hand (P8).

// Requests in AI History. Each displays a marker when run that its typed text does not, and
// they start differently, so readline draws each whole.
constexpr std::string_view kOldest = "echo old\"\"est-request";
constexpr std::string_view kOldestRan = "oldest-request\r\n";
constexpr std::string_view kNewest = "printf '%s\\n' new\"\"est-request";
constexpr std::string_view kNewestRan = "newest-request\r\n";

// AI History, oldest first: `kNewest` twice, which recall shows once, at its most recent
// (AIH-7), and a request that is not a `CommandLine`, which recall skips (AIH-12). Recall
// lists `kNewest`, then `kOldest`.
std::vector<std::string> recall_history()
{
    return {std::string(kNewest), std::string(kOldest), "echo bad\tline", std::string(kNewest)};
}

// The reminder that Enter shows during recall, with the sessions' shortcut, Ctrl+Space.
constexpr std::string_view kReminder = "Press Ctrl+Space to ask Ben";

// Types `keymap.after_placement` on the empty line, then the AI shortcut, and waits until
// bash shows the newest request.
void start_recall_in(AskSession& session, const Keymap& keymap)
{
    if (!keymap.after_placement.empty())
    {
        session.type(keymap.after_placement);
        // Past readline's key sequence timeout, so Escape is not taken as Meta.
        session.watch(800ms);
    }
    const std::size_t before = session.shown().size();
    session.type("\0"s);
    ASSERT_TRUE(session.wait_for(kNewest, before))
        << keymap.name << ": " << ::testing::PrintToString(session.shown().substr(before));
    session.watch(200ms);
}

// Types `key` and waits until bash shows `line`.
void browse_in(AskSession& session, std::string_view key, std::string_view line, const char* name)
{
    const std::size_t before = session.shown().size();
    session.type(key);
    ASSERT_TRUE(session.wait_for(line, before))
        << name << ": " << ::testing::PrintToString(session.shown().substr(before));
    session.watch(200ms);
}

// The requests recall lists, newest first.
std::vector<std::string> recall_list()
{
    return {std::string(kNewest), "echo bad\tline", std::string(kOldest)};
}

TEST(RecallWithBash, TheShortcutOnAnEmptyLineRecallsAndCtrlUpAndDownBrowseInEveryKeymap)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc), AiShortcut::CtrlSpace, recall_history());
        start_recall_in(session, keymap);
        // Moving the cursor keeps recall.
        session.type("\x1b[D");
        session.watch(200ms);
        browse_in(session, kPrevious, kOldest, keymap.name);
        // Nothing is older: the bell, and the line stays.
        std::size_t before = session.shown().size();
        session.type(kPrevious);
        ASSERT_TRUE(session.wait_for(kBell, before)) << keymap.name;
        session.watch(200ms);
        browse_in(session, kNext, kNewest, keymap.name);
        // Past the newest, the empty line: recall has ended, and Enter runs nothing.
        before = session.shown().size();
        session.type(kNext);
        session.watch(300ms);
        session.type("\r");
        session.watch(kRunWait);
        EXPECT_EQ(session.shown().find(kReminder, before), std::string::npos) << keymap.name;
        session.finish();
        EXPECT_TRUE(provider.requests().empty()) << keymap.name << ": recall sends nothing (AIH-5)";
        EXPECT_EQ(session.shown().find(kNewestRan), std::string::npos) << keymap.name;
        EXPECT_EQ(session.shown().find(kOldestRan), std::string::npos) << keymap.name;
        EXPECT_EQ(session.recalled_after(), recall_list()) << keymap.name << ": recall records nothing";
    }
}

TEST(RecallWithBash, EnterCtrlJAndCtrlORunNothingAndTheShortcutSubmitsInEveryKeymap)
{
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc), AiShortcut::CtrlSpace, recall_history());
        start_recall_in(session, keymap);
        browse_in(session, kPrevious, kOldest, keymap.name);
        std::vector<std::string_view> keys = {"\r", "\n"};
        if (std::string_view(keymap.name) == "emacs")
        {
            keys.emplace_back("\x0f");
        }
        for (const std::string_view key : keys)
        {
            const std::size_t before = session.shown().size();
            session.type(key);
            ASSERT_TRUE(session.wait_for(kReminder, before))
                << keymap.name << " " << ::testing::PrintToString(key) << ": "
                << ::testing::PrintToString(session.shown().substr(before));
            session.watch(200ms);
        }
        // The shortcut submits the recalled request as a new request (AIH-8).
        const std::size_t before = session.shown().size();
        session.type("\0"s);
        ASSERT_TRUE(provider.wait_for_requests(1)) << keymap.name;
        ASSERT_TRUE(session.wait_for(kSuggested, before)) << keymap.name;
        session.finish();
        EXPECT_EQ(provider.requests().front().line(), kOldest) << keymap.name;
        EXPECT_EQ(session.shown().find(kOldestRan), std::string::npos) << keymap.name;
        EXPECT_EQ(session.shown().find(kSuggestedRan), std::string::npos) << keymap.name;
        EXPECT_EQ(session.recalled_after().front(), kOldest) << keymap.name << ": recorded as the newest";
    }
}

TEST(RecallWithBash, AnEditEndsRecallAndKeepsTheText)
{
    for (const Keymap& keymap : {kKeymaps[0], kKeymaps[1]})
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc), AiShortcut::CtrlSpace, recall_history());
        start_recall_in(session, keymap);
        session.type("; echo edi\"\"ted");
        ASSERT_TRUE(session.wait_for("edi\"\"ted")) << keymap.name;
        session.watch(200ms);
        // Ctrl+Up now reaches bash, which by default does nothing with it.
        const std::size_t before = session.shown().size();
        session.type(kPrevious);
        session.watch(300ms);
        EXPECT_EQ(session.shown().find(kOldest, before), std::string::npos) << keymap.name;
        // Enter is the user's again: it runs the edited line.
        EXPECT_TRUE(session.enter_until("edited\r\n")) << keymap.name;
        session.finish();
        EXPECT_NE(session.shown().find(kNewestRan), std::string::npos) << keymap.name;
        EXPECT_TRUE(provider.requests().empty()) << keymap.name;
    }
}

TEST(RecallWithBash, EscapeInEmacsRestoresTheEmptyLine)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, "set -o emacs\n", AiShortcut::CtrlSpace, recall_history());
    start_recall_in(session, kKeymaps[0]);
    browse_in(session, kPrevious, kOldest, "emacs");
    session.type("\x1b");
    // Past readline's key sequence timeout: nothing of Escape reached readline as a prefix.
    session.watch(800ms);
    // A recalled text left on the line would come before what is typed now.
    session.type("echo \"[e\"\"nd]\"\r");
    EXPECT_TRUE(session.wait_for("\r[end]\r\n")) << ::testing::PrintToString(session.shown());
    session.finish();
    EXPECT_EQ(session.shown().find(kOldestRan), std::string::npos);
    EXPECT_TRUE(provider.requests().empty());
}

TEST(RecallWithBash, EscapeInViKeepsItsMeaningAndRecall)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, "set -o vi\n", AiShortcut::CtrlSpace, recall_history());
    start_recall_in(session, kKeymaps[1]);
    // Escape enters vi command mode, as always.
    session.type("\x1b");
    session.watch(800ms);
    browse_in(session, kPrevious, kOldest, "vi");
    const std::size_t before = session.shown().size();
    session.type("\r");
    EXPECT_TRUE(session.wait_for(kReminder, before));
    session.finish();
    EXPECT_EQ(session.shown().find(kOldestRan), std::string::npos);
    EXPECT_TRUE(provider.requests().empty());
}

TEST(RecallWithBash, UpAndDownStayBashsHistoryAndRecallNeverEntersIt)
{
    for (const Keymap& keymap : {kKeymaps[0], kKeymaps[1]})
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, std::string(keymap.bashrc), AiShortcut::CtrlSpace, recall_history());
        session.type("echo bash-hi\"\"story\r");
        ASSERT_TRUE(session.wait_for("bash-history\r\n")) << keymap.name;
        start_recall_in(session, keymap);
        // Up ends recall, and is bash's own.
        browse_in(session, "\x1b[A", "bash-hi\"\"story", keymap.name);
        ASSERT_TRUE(session.enter_until("bash-history\r\n")) << keymap.name;
        session.type("echo \"[$(history | grep -c 'est-req''uest')]\"\r");
        EXPECT_TRUE(session.wait_for("[0]")) << keymap.name << ": " << session.shown();
        session.finish();
        EXPECT_TRUE(provider.requests().empty()) << keymap.name;
        EXPECT_EQ(session.shown().find(kNewestRan), std::string::npos) << keymap.name;
    }
}

TEST(RecallWithBash, BrowsingWorksAfterAResize)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, "set -o emacs\n", AiShortcut::CtrlSpace, recall_history());
    start_recall_in(session, kKeymaps[0]);
    session.resize(WindowSize{.rows = 30, .columns = 100});
    session.watch(300ms);
    browse_in(session, kPrevious, kOldest, "emacs");
    browse_in(session, kNext, kNewest, "emacs");
    session.finish();
    EXPECT_TRUE(provider.requests().empty());
}

TEST(RecallWithBash, AFailedHistoryIsUnavailableAndRequestsStillWork)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, "set -o emacs\n", AiShortcut::CtrlSpace, recall_history(), true);
    // Recall fails, and says so, rather than offering part of the session (HIST-21).
    session.type("\0"s);
    ASSERT_TRUE(session.wait_for("Session history is unavailable.")) << session.shown();
    EXPECT_EQ(session.shown().find(kNewest), std::string::npos) << "nothing recalled";
    // Command assistance goes on (SH-9).
    session.type(std::string(kAskedLine) + "\0"s);
    ASSERT_TRUE(provider.wait_for_requests(1)) << session.shown();
    ASSERT_TRUE(session.wait_for(kSuggested)) << session.shown();
    // And the history stays unavailable for the rest of the session.
    session.type("\x15\0"s);
    session.watch(kRunWait);
    const std::size_t first = session.shown().find("Session history is unavailable.");
    EXPECT_NE(session.shown().find("Session history is unavailable.", first + 1), std::string::npos) << session.shown();
    session.finish();
    EXPECT_EQ(provider.requests().size(), 1U);
    EXPECT_TRUE(session.recalled_after().empty());
}

// Types `keys`, which run a line, and waits for `marker`, which running it shows, then for the
// next prompt, so the execution has ended.
void run_line(AskSession& session, std::string_view keys, std::string_view marker)
{
    const std::size_t before = session.shown().size();
    session.type(keys);
    ASSERT_TRUE(session.wait_for(marker, before)) << ::testing::PrintToString(session.shown().substr(before));
    const std::size_t ran = session.shown().find(marker, before) + marker.size();
    ASSERT_TRUE(session.wait_for("$ ", ran)) << ::testing::PrintToString(session.shown().substr(before));
}

// The commands Execution History holds, oldest first.
std::vector<std::string> recorded_commands(const AskSession& session)
{
    std::vector<std::string> commands;
    for (const RecordedExecution& execution : session.executions_after())
    {
        commands.push_back(execution.command);
    }
    return commands;
}

TEST(CaptureWithBash, EachExecutionIsRecordedWithItsStatusDirectoriesAndOutput)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, std::string("PS1='$ '\n"));
    run_line(session, "echo fir\"\"st\r", "first\r\n");
    run_line(session, "false | (exit 3)\r", "");
    run_line(session, "cd / && echo mo\"\"ved\r", "moved\r\n");
    session.finish();
    const std::vector<RecordedExecution>& recorded = session.executions_after();
    ASSERT_EQ(recorded.size(), 3U) << ::testing::PrintToString(recorded_commands(session));
    const std::string home = recorded[0].working_directory;
    EXPECT_TRUE(home.ends_with("/home")) << home;
    EXPECT_EQ(
        recorded[0], (RecordedExecution{
                         .command = "echo fir\"\"st",
                         .working_directory = home,
                         .final_working_directory = home,
                         .exit_code = "0",
                         .pipe_status = "0",
                         .output = "first\n",
                         .attribution = "Certain",
                     }));
    EXPECT_EQ(
        recorded[1], (RecordedExecution{
                         .command = "false | (exit 3)",
                         .working_directory = home,
                         .final_working_directory = home,
                         .exit_code = "3",
                         .pipe_status = "1 3",
                         .output = std::nullopt,
                         .attribution = std::nullopt,
                     }));
    EXPECT_EQ(
        recorded[2], (RecordedExecution{
                         .command = "cd / && echo mo\"\"ved",
                         .working_directory = home,
                         .final_working_directory = "/",
                         .exit_code = "0",
                         .pipe_status = "0",
                         .output = "moved\n",
                         .attribution = "Certain",
                     }));
}

TEST(CaptureWithBash, UserHooksSeeWhatTheySawAndTheStatusRecordedIsTheCommands)
{
    // The user's hook reports `$?`, then changes it; the prompt shows it too.
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, std::string("PS1='ps1=$? $ '\nPROMPT_COMMAND='echo hook=$?; (exit 7)'\n"));
    run_line(session, "echo out; (exit 3)\r", "hook=3\r\n");
    EXPECT_NE(session.shown().find("ps1=3 $ "), std::string::npos) << session.shown();
    session.finish();
    ASSERT_EQ(session.executions_after().size(), 1U);
    const RecordedExecution& recorded = session.executions_after().front();
    EXPECT_EQ(recorded.exit_code, "3");
    EXPECT_EQ(recorded.pipe_status, "3");
    // The hook's output reached the terminal before Ben's report, so the output may hold it.
    EXPECT_EQ(recorded.attribution, "Uncertain");
    EXPECT_TRUE(recorded.output.value_or("").starts_with("out\n")) << recorded.output.value_or("");
}

TEST(CaptureWithBash, CommandsBashLeavesOutOfItsHistoryLeaveNoTrace)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, std::string("PS1='$ '\nHISTCONTROL=ignoreboth\nHISTIGNORE='echo hid*'\n"));
    // A repeat Bash folds is recorded: the line reported equals the entry.
    run_line(session, "echo vis\"\"ible\r", "visible\r\n");
    run_line(session, "echo vis\"\"ible\r", "visible\r\n");
    // A private line equal to the last entry leaves the history as it was.
    run_line(session, " echo vis\"\"ible\r", "visible\r\n");
    run_line(session, " echo sec\"\"ret-one\r", "secret-one\r\n");
    run_line(session, "echo hid\"\"den\r", "hidden\r\n");
    run_line(session, "set +o history; echo history-off\r", "history-off\r\n");
    run_line(session, "echo sec\"\"ret-two\r", "secret-two\r\n");
    run_line(session, "set -o history; echo history-on\r", "history-on\r\n");
    // A repeat after the history settings changed is omitted.
    run_line(session, "HISTCONTROL=ignoredups; echo chan\"\"ged\r", "changed\r\n");
    run_line(session, "HISTCONTROL=ignoredups; echo chan\"\"ged\r", "changed\r\n");
    session.finish();
    EXPECT_EQ(
        recorded_commands(session), (std::vector<std::string>{
                                        "echo vis\"\"ible", "echo vis\"\"ible", "set +o history; echo history-off",
                                        "HISTCONTROL=ignoredups; echo chan\"\"ged"}));
    for (const RecordedExecution& execution : session.executions_after())
    {
        for (const std::string_view hidden : {"secret", "hidden", "history-on"})
        {
            EXPECT_EQ(execution.output.value_or("").find(hidden), std::string::npos) << execution.command;
        }
    }
}

TEST(CaptureWithBash, EveryExecutionKeyReportsTheLineInEveryKeymap)
{
    // Under `ignoredups` a repeat is recorded only from the line its key reported.
    for (const Keymap& keymap : kKeymaps)
    {
        const CommandProvider provider(suggested_reply());
        AskSession session(provider, "PS1='$ '\nHISTCONTROL=ignoredups\n" + std::string(keymap.bashrc));
        const std::string line = "echo rep\"\"eat" + std::string(keymap.after_placement);
        std::vector<std::string_view> keys = {"\r", "\r", "\n"};
        if (std::string_view(keymap.name) == "emacs")
        {
            keys.push_back("\x0f");
        }
        for (const std::string_view key : keys)
        {
            run_line(session, line + std::string(key), "repeat\r\n");
        }
        session.finish();
        EXPECT_EQ(recorded_commands(session), std::vector<std::string>(keys.size(), "echo rep\"\"eat")) << keymap.name;
    }
}

TEST(CaptureWithBash, AUsersOwnBindingOfAnExecutionKeyIsKeptAndCaptureFailsClosed)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, std::string("PS1='$ '\nHISTCONTROL=ignoredups\nbind '\"\\C-o\": accept-line'\n"));
    run_line(session, "echo rep\"\"eat\x0f", "repeat\r\n");
    run_line(session, "echo rep\"\"eat\x0f", "repeat\r\n");
    run_line(session, "bind -p | grep -F '\"\\C-o\"'\r", "accept-line");
    session.finish();
    // The repeat Bash folded is omitted: no line was reported for it.
    EXPECT_EQ(
        recorded_commands(session), (std::vector<std::string>{"echo rep\"\"eat", "bind -p | grep -F '\"\\C-o\"'"}));
}

TEST(CaptureWithBash, HistoryExpansionAndMultilineCommandsAreRecordedAsBashKeptThem)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, std::string("PS1='$ '\nPS2='> '\n"));
    run_line(session, "echo ban\"\"g\r", "bang\r\n");
    run_line(session, "!!\r", "bang\r\n");
    session.type("for x in a b; do\r");
    ASSERT_TRUE(session.wait_for("> "));
    run_line(session, "echo item-$x; done\r", "item-b\r\n");
    session.finish();
    EXPECT_EQ(
        recorded_commands(session),
        (std::vector<std::string>{"echo ban\"\"g", "echo ban\"\"g", "for x in a b; do echo item-$x; done"}));
}

TEST(CaptureWithBash, APasteOfSeveralLinesAndReverseSearchAreRecorded)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, std::string("PS1='$ '\n"));
    run_line(session, "\x1b[200~echo pas\"\"ted-one\recho pas\"\"ted-two\x1b[201~\r", "pasted-two\r\n");
    run_line(session, "echo sear\"\"ched\r", "searched\r\n");
    run_line(session, "\x12sear\r", "searched\r\n");
    session.finish();
    const std::vector<RecordedExecution>& recorded = session.executions_after();
    ASSERT_EQ(recorded.size(), 4U) << ::testing::PrintToString(recorded_commands(session));
    // Bash runs each pasted line with no prompt between them: the first one's status is
    // unknown, and where one's output ends is less certain.
    EXPECT_EQ(recorded[0].command, "echo pas\"\"ted-one");
    EXPECT_EQ(recorded[0].exit_code, std::nullopt);
    EXPECT_EQ(recorded[0].attribution, "Uncertain");
    EXPECT_EQ(recorded[1].command, "echo pas\"\"ted-two");
    EXPECT_EQ(recorded[1].exit_code, "0");
    EXPECT_EQ(recorded[1].attribution, "Uncertain");
    // A line found by reverse search is a new history entry.
    EXPECT_EQ(recorded[2].command, "echo sear\"\"ched");
    EXPECT_EQ(recorded[3].command, "echo sear\"\"ched");
    EXPECT_EQ(recorded[3].attribution, "Certain");
}

// The AI shelf's placeholder, with a real bash. The screen is a pipe, so each test answers the
// core's cursor queries as a terminal that only answers the plain form would.
constexpr std::string_view kShelfText = "Ben AI shelf";

// Waits for the core's next cursor query after `from`, and answers it with `reply`.
void answer_cursor_query(AskSession& session, std::size_t from, std::string_view reply)
{
    ASSERT_TRUE(session.wait_for(kCursorQuery, from)) << ::testing::PrintToString(session.shown().substr(from));
    session.type(reply);
}

// Waits until the core has given bash's terminal `rows` rows.
bool wait_for_pty_rows(const AskSession& session, std::uint16_t rows)
{
    const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
    while (session.pty_rows() != rows && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(10ms);
    }
    return session.pty_rows() == rows;
}

// F7, as most terminals send it.
constexpr std::string_view kFocusKey = "\x1b[18~";

// Types `keys`, which change what the shelf shows, and answers the cursor query for the new
// drawing, the cursor at `reply`'s position. Waits for the drawing.
void press(AskSession& session, std::string_view keys, std::string_view reply = "\x1b[5;3R")
{
    const std::size_t before = session.shown().size();
    session.type(keys);
    answer_cursor_query(session, before, reply);
    ASSERT_TRUE(session.wait_for("\x1b[?7h", before)) << ::testing::PrintToString(session.shown().substr(before));
}

// Types the dismiss key `key` in the shelf, and answers the cursor query for closing it, which
// draws nothing.
void dismiss(AskSession& session, std::string_view key, std::string_view reply = "\x1b[5;3R")
{
    const std::size_t before = session.shown().size();
    session.type(key);
    answer_cursor_query(session, before, reply);
}

// What the screen gets while `keys` are pressed.
std::string drawn_by(AskSession& session, std::string_view keys)
{
    const std::size_t before = session.shown().size();
    press(session, keys);
    session.watch(100ms);
    return session.shown().substr(before);
}

// Enter on a command that will be refused. The shelf takes the focus back to say why,
// which may be a drawing of its own with its own cursor query. All that was drawn.
std::string enter_refused(AskSession& session, std::string_view notice)
{
    const std::size_t before = session.shown().size();
    press(session, "\r");
    std::size_t queried = session.shown().find(kCursorQuery, before) + 1;
    const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
    while (session.shown().find(notice, before) == std::string::npos && std::chrono::steady_clock::now() < deadline)
    {
        session.watch(10ms);
        if (const std::size_t next = session.shown().find(kCursorQuery, queried); next != std::string::npos)
        {
            queried = next + 1;
            session.type("\x1b[5;3R");
        }
    }
    session.watch(100ms);
    return session.shown().substr(before);
}

// Opens the shelf at bash's prompt, the cursor at `reply`'s position, on a 24-row screen, which
// gives it the focus.
void open_shelf(AskSession& session, std::string_view reply = "\x1b[5;3R")
{
    const std::size_t before = session.shown().size();
    session.type(kFocusKey);
    answer_cursor_query(session, before, reply);
    ASSERT_TRUE(session.wait_for(kShelfText, before)) << ::testing::PrintToString(session.shown().substr(before));
    ASSERT_TRUE(wait_for_pty_rows(session, 14));
}

// Answers the check, at the first prompt, that the terminal reports the cursor.
void answer_probe(AskSession& session)
{
    ASSERT_TRUE(session.wait_for(kCursorQuery)) << ::testing::PrintToString(session.shown());
    session.type("\x1b[1;1R");
}

// An interactive bash with the shelf available, its prompt `$ `.
struct ShelfSession
{
    explicit ShelfSession(const std::string& bashrc = "PS1='$ '\n", const ShelfOptions& options = {})
        : provider(suggested_reply()), session(provider, bashrc, AiShortcut::CtrlSpace, {}, false, true, options)
    {
        // A binding of the user's own for the focus key leaves the shelf unused, and then Ben
        // does not check the terminal for it.
        if (bashrc.find("\"mine\"") == std::string::npos)
        {
            answer_probe(session);
        }
        session.watch(200ms);
    }

    CommandProvider provider;
    AskSession session;
};

TEST(ShelfWithBash, APartlyTypedLineSurvivesOpeningAndClosingAndRunsAsTyped)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    session.type("echo par");
    ASSERT_TRUE(session.wait_for("echo par"));
    std::size_t before = session.shown().size();
    open_shelf(session, "\x1b[5;11R");
    const std::string opened = session.shown().substr(before);
    EXPECT_NE(opened.find("\x1b[1;14r"), std::string::npos) << ::testing::PrintToString(opened);
    EXPECT_NE(opened.find("\x1b[5;11H\x1b[0m"), std::string::npos) << ::testing::PrintToString(opened);
    press(session, "\x1b", "\x1b[5;11R");
    session.watch(200ms);

    run_line(session, "tial\r", "partial\r\n");
    session.type("echo again");
    ASSERT_TRUE(session.wait_for("echo again"));
    press(session, kFocusKey, "\x1b[7;13R");
    before = session.shown().size();
    dismiss(session, "q", "\x1b[7;13R");
    ASSERT_TRUE(session.wait_for("\x1b[r\x1b[15;1H\x1b[0m\x1b[J\x1b[7;13H\x1b[0m", before))
        << ::testing::PrintToString(session.shown().substr(before));
    ASSERT_TRUE(wait_for_pty_rows(session, 24));
    session.watch(200ms);
    run_line(session, "\r", "again\r\n");
    session.finish();
    EXPECT_EQ(recorded_commands(session), (std::vector<std::string>{"echo partial", "echo again"}));
}

// Runs a command that resets the scroll region and moves below the shelf, and returns what
// Execution History recorded of it.
RecordedExecution run_region_escape(bool with_shelf)
{
    const CommandProvider provider(suggested_reply());
    AskSession session(provider, std::string("PS1='$ '\n"), AiShortcut::CtrlSpace, {}, false, with_shelf);
    if (with_shelf)
    {
        answer_probe(session);
        session.watch(200ms);
        open_shelf(session);
        press(session, "\x1b");
    }
    const std::size_t before = session.shown().size();
    run_line(
        session, "printf 'a\\e[r\\e[30;1Hb\\n'\r",
        with_shelf ? "a\x1b[1;14r\x1b[14;1Hb\r\n" : "a\x1b[r\x1b[30;1Hb\r\n");
    EXPECT_EQ(session.shown().find("\x1b[30;1Hb", before) == std::string::npos, with_shelf)
        << ::testing::PrintToString(session.shown().substr(before));
    session.finish();
    EXPECT_EQ(session.executions_after().size(), 1U);
    return session.executions_after().empty() ? RecordedExecution{} : session.executions_after().front();
}

TEST(ShelfWithBash, OnlyTheScreenSeesTheClampedSequencesAndCaptureIsUnchanged)
{
    const RecordedExecution with_shelf = run_region_escape(true);
    const RecordedExecution without = run_region_escape(false);
    EXPECT_EQ(with_shelf.output, without.output);
    EXPECT_EQ(with_shelf.command, without.command);
    EXPECT_TRUE(with_shelf.output.has_value());
}

TEST(ShelfWithBash, TheFocusKeyReachesAProgramReadingIt)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    const std::size_t before = session.shown().size();
    session.type("read -r v; echo \"got-${#v}\"\r");
    session.watch(300ms);
    session.type(kFocusKey);
    session.type("\r");
    ASSERT_TRUE(session.wait_for("got-5", before)) << ::testing::PrintToString(session.shown().substr(before));
    EXPECT_EQ(session.shown().find(kCursorQuery, before), std::string::npos);
    session.finish();
}

TEST(ShelfWithBash, AUsersOwnBindingOfTheFocusKeyIsKept)
{
    ShelfSession shelf("PS1='$ '\nbind '\"\\e[18~\": \"mine\"'\n");
    AskSession& session = shelf.session;
    EXPECT_NE(session.shown().find("F7"), std::string::npos) << "Ben says the shelf cannot be focused";
    const std::size_t before = session.shown().size();
    session.type(kFocusKey);
    ASSERT_TRUE(session.wait_for("mine", before)) << ::testing::PrintToString(session.shown().substr(before));
    EXPECT_EQ(session.shown().find(kCursorQuery, before), std::string::npos);
    EXPECT_EQ(session.pty_rows(), 24);
    session.finish();
}

TEST(ShelfWithBash, ErasingTheScreenAndResizingDrawTheShelfAgainAndTooSmallHidesIt)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    open_shelf(session);
    press(session, "\x1b");

    std::size_t before = session.shown().size();
    session.type("printf '\\e[H\\e[2J'\r");
    answer_cursor_query(session, before, "\x1b[2;3R");
    ASSERT_TRUE(session.wait_for(kShelfText, before)) << ::testing::PrintToString(session.shown().substr(before));
    session.watch(200ms);

    before = session.shown().size();
    session.resize_screen(WindowSize{.rows = 30, .columns = 80});
    answer_cursor_query(session, before, "\x1b[2;3R");
    ASSERT_TRUE(session.wait_for("\x1b[1;20r", before)) << ::testing::PrintToString(session.shown().substr(before));
    EXPECT_TRUE(wait_for_pty_rows(session, 20));
    session.watch(200ms);

    before = session.shown().size();
    session.resize_screen(WindowSize{.rows = 9, .columns = 80});
    answer_cursor_query(session, before, "\x1b[2;3R");
    ASSERT_TRUE(session.wait_for("\x1b[r", before)) << ::testing::PrintToString(session.shown().substr(before));
    EXPECT_TRUE(wait_for_pty_rows(session, 9));
    session.watch(200ms);

    // It comes back when the terminal grows again.
    before = session.shown().size();
    session.resize_screen(WindowSize{.rows = 24, .columns = 80});
    answer_cursor_query(session, before, "\x1b[2;3R");
    ASSERT_TRUE(session.wait_for(kShelfText, before)) << ::testing::PrintToString(session.shown().substr(before));
    EXPECT_TRUE(wait_for_pty_rows(session, 14));
    session.finish();
}

TEST(ShelfWithBash, AFullScreenProgramHasEveryRowAndTheShelfComesBackAfterIt)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    open_shelf(session);
    press(session, "\x1b");
    std::size_t before = session.shown().size();
    session.type("printf '\\e[?1049h'; read -r v; printf '\\e[?1049l'; echo ba''ck\r");
    ASSERT_TRUE(session.wait_for("\x1b[?1049h\x1b[r", before))
        << ::testing::PrintToString(session.shown().substr(before));
    ASSERT_TRUE(wait_for_pty_rows(session, 24));
    session.watch(300ms);
    before = session.shown().size();
    session.type("\r");
    answer_cursor_query(session, before, "\x1b[3;1R");
    ASSERT_TRUE(session.wait_for("back\r\n", before)) << ::testing::PrintToString(session.shown().substr(before));
    const std::string after = session.shown().substr(before);
    EXPECT_LT(after.find(kShelfText), after.find("back\r\n")) << "drawn before anything more of the program's";
    EXPECT_TRUE(wait_for_pty_rows(session, 14));
    session.finish();
}

TEST(ShelfWithBash, ExitingGivesTheWholeScreenBack)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    open_shelf(session);
    const std::size_t before = session.shown().size();
    session.finish();
    EXPECT_NE(session.shown().find("\x1b[r", before), std::string::npos)
        << ::testing::PrintToString(session.shown().substr(before));
}

// The keymaps the shelf's keys are tried in (TEST-62). In vi command mode, Esc has been typed.
struct ShelfKeymap
{
    std::string_view name;
    std::string bashrc;
    bool command_mode = false;
};

const std::array<ShelfKeymap, 3> kShelfKeymaps = {
    ShelfKeymap{.name = "emacs", .bashrc = "PS1='$ '\n"},
    ShelfKeymap{.name = "vi-insert", .bashrc = "PS1='$ '\nset -o vi\n"},
    ShelfKeymap{.name = "vi-command", .bashrc = "PS1='$ '\nset -o vi\n", .command_mode = true},
};

// Types `text` on the line, and leaves readline in the keymap's mode.
void type_in(AskSession& session, const ShelfKeymap& keymap, std::string_view text)
{
    if (!text.empty())
    {
        session.type(text);
        ASSERT_TRUE(session.wait_for(text));
    }
    if (keymap.command_mode)
    {
        session.type("\x1b");
        // Past readline's wait for the rest of a sequence.
        session.watch(700ms);
    }
}

// Removes whatever the line holds, so the session can be ended.
void clear_line(AskSession& session)
{
    session.type("\x15");
    session.watch(200ms);
}

TEST(ShelfWithBash, NoKeyReachesBashFromTheShelfAndTheLineAndCursorAreKept)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        SCOPED_TRACE(keymap.name);
        ShelfSession shelf(keymap.bashrc);
        AskSession& session = shelf.session;
        session.type("echo ab");
        ASSERT_TRUE(session.wait_for("echo ab"));
        // The cursor before the b.
        session.type("\x1b[D");
        session.watch(200ms);
        type_in(session, keymap, "");
        if (keymap.command_mode)
        {
            // In command mode the cursor is on a character: the b again.
            session.type("l");
            session.watch(200ms);
        }
        open_shelf(session);
        const std::size_t before = session.shown().size();
        // Text, control keys, an unknown sequence, Alt with a key and a paste with line ends.
        session.type("xyz");
        session.type("\x03\x04\x15\x17\x18\x05");
        session.type("\x1b[24~");
        session.type("\x1bz");
        session.type("\x1b[200~oops\rq\rmore\x1b[201~");
        for (const std::string_view key :
             {"\x1b[A", "\x1b[B", "\x1b[5~", "\x1b[6~", "\x1b[H", "\x1b[F", "\t", "\x1b[Z"})
        {
            press(session, key);
        }
        EXPECT_EQ(session.shown().find("oops", before), std::string::npos);
        EXPECT_EQ(session.shown().find("xyz", before), std::string::npos);
        press(session, "\x1b");
        session.watch(200ms);
        run_line(session, keymap.command_mode ? "iX\r" : "X\r", "aXb\r\n");
        session.finish();
        EXPECT_EQ(recorded_commands(session), (std::vector<std::string>{"echo aXb"}));
    }
}

TEST(ShelfWithBash, EscSplitFromItsSequenceIsStillAnArrow)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    open_shelf(session);
    session.type("\x1b");
    press(session, "[A");
    EXPECT_NE(session.shown().rfind("Shelf focus"), std::string::npos);
    EXPECT_EQ(session.shown().find("[A$"), std::string::npos);
    const std::string drawn = drawn_by(session, "\x1b");
    EXPECT_NE(drawn.find("Bash focus"), std::string::npos) << ::testing::PrintToString(drawn);
    session.finish();
}

TEST(ShelfWithBash, EnterPlacesTheSelectedCommandOverAnEmptyLineOrItsRequestAndNeverRunsIt)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        for (const std::string_view line : {"", "show hidden files too"})
        {
            SCOPED_TRACE(std::string(keymap.name) + " over `" + std::string(line) + "`");
            ShelfSession shelf(keymap.bashrc);
            AskSession& session = shelf.session;
            type_in(session, keymap, line);
            open_shelf(session);
            const std::size_t before = session.shown().size();
            press(session, "\r");
            EXPECT_NE(session.shown().find("Bash focus", before), std::string::npos);
            session.watch(800ms);
            EXPECT_EQ(session.shown().find("total ", before), std::string::npos) << "placed, not run";
            run_line(session, "\r", "total ");
            session.finish();
            EXPECT_EQ(recorded_commands(session), (std::vector<std::string>{"ls -la"}));
        }
    }
}

TEST(ShelfWithBash, AnEditedLineIsKeptAndTheShelfSaysWhy)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        SCOPED_TRACE(keymap.name);
        ShelfSession shelf(keymap.bashrc);
        AskSession& session = shelf.session;
        type_in(session, keymap, "echo mine");
        open_shelf(session);
        const std::string drawn = enter_refused(session, "The line was edited");
        EXPECT_NE(drawn.find("The line was edited: nothing placed"), std::string::npos)
            << ::testing::PrintToString(drawn);
        EXPECT_NE(drawn.find("Shelf focus"), std::string::npos);
        // Again, and nothing is retried or run by it.
        press(session, "\r");
        session.watch(300ms);
        press(session, "\x1b");
        run_line(session, "\r", "mine\r\n");
        session.finish();
        EXPECT_EQ(recorded_commands(session), (std::vector<std::string>{"echo mine"}));
    }
}

// Replacing a command the shelf placed. The sample's newest command is `ls -la`; the two
// before it answer an earlier request.
constexpr std::string_view kFindCommand = "find . -type f -size +100M";
constexpr std::string_view kDiskUsageCommand = "du -ah . | sort -h | tail";

// Ctrl+G prints the line and the cursor's position, in every keymap.
std::string with_line_report(const std::string& bashrc)
{
    std::string result = bashrc;
    for (const std::string_view map : {"emacs", "vi-insert", "vi-command"})
    {
        result += std::format(
            "bind -m {} -x '\"\\C-g\": printf \"<%s|%s>\\n\" \"$READLINE_LINE\" \"$READLINE_POINT\"'\n", map);
    }
    return result;
}

void expect_line(AskSession& session, std::string_view line, std::optional<std::size_t> point)
{
    const std::size_t before = session.shown().size();
    session.type("\x07");
    const std::string report = point ? std::format("<{}|{}>", line, *point) : std::format("<{}|", line);
    EXPECT_TRUE(session.wait_for(report, before)) << ::testing::PrintToString(session.shown().substr(before));
}

// Opens the shelf, chooses `find` and places it on the empty line.
void place_find(AskSession& session, const ShelfKeymap& keymap)
{
    type_in(session, keymap, "");
    open_shelf(session);
    press(session, "\x1b[Z");
    press(session, "\r");
    session.watch(800ms);
}

// Back to the shelf, and to the command before the selected one.
void select_the_one_before(AskSession& session)
{
    press(session, kFocusKey);
    press(session, "\x1b[Z");
}

TEST(ShelfWithBash, AnUnchangedPlacedCommandIsReplacedByAnotherFromItsRequestAndNeverRun)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        for (const bool cursor_moved : {false, true})
        {
            SCOPED_TRACE(std::format("{}, cursor moved: {}", keymap.name, cursor_moved));
            ShelfSession shelf(with_line_report(keymap.bashrc));
            AskSession& session = shelf.session;
            place_find(session, keymap);
            if (cursor_moved)
            {
                session.type("\x1b[D\x1b[D");
                session.watch(200ms);
            }
            select_the_one_before(session);
            press(session, "\r");
            session.watch(800ms);
            // The whole command; in vi's command mode readline keeps the cursor on a character.
            expect_line(
                session, kDiskUsageCommand,
                keymap.command_mode ? std::nullopt : std::optional(kDiskUsageCommand.size()));
            clear_line(session);
            session.finish();
            EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
        }
    }
}

TEST(ShelfWithBash, AnEditedPlacedCommandIsNeverReplacedEvenOnceChangedBack)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        for (const bool changed_back : {false, true})
        {
            SCOPED_TRACE(std::format("{}, changed back: {}", keymap.name, changed_back));
            ShelfSession shelf(with_line_report(keymap.bashrc));
            AskSession& session = shelf.session;
            place_find(session, keymap);
            // `x` deletes a character in vi's command mode, where `u` undoes it.
            session.type("x");
            session.watch(100ms);
            if (changed_back)
            {
                session.type(keymap.command_mode ? "u" : "\x7f");
                session.watch(100ms);
            }
            select_the_one_before(session);
            const std::string drawn = enter_refused(session, "The line was edited");
            EXPECT_NE(drawn.find("The line was edited: nothing placed"), std::string::npos)
                << ::testing::PrintToString(drawn);
            press(session, "\x1b");
            if (changed_back)
            {
                expect_line(session, kFindCommand, std::nullopt);
            }
            else
            {
                const std::size_t before = session.shown().size();
                session.type("\x07");
                ASSERT_TRUE(session.wait_for("<", before));
                session.watch(100ms);
                EXPECT_EQ(session.shown().find(std::format("<{}", kDiskUsageCommand), before), std::string::npos);
            }
            clear_line(session);
            session.finish();
            EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
        }
    }
}

TEST(ShelfWithBash, AnotherRequestsCommandDoesNotReplaceAPlacedOne)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        SCOPED_TRACE(keymap.name);
        ShelfSession shelf(with_line_report(keymap.bashrc));
        AskSession& session = shelf.session;
        type_in(session, keymap, "");
        open_shelf(session);
        press(session, "\r");
        session.watch(800ms);
        select_the_one_before(session);
        const std::string drawn = enter_refused(session, "another request's command");
        EXPECT_NE(drawn.find("another request's command"), std::string::npos) << ::testing::PrintToString(drawn);
        press(session, "\x1b");
        expect_line(session, "ls -la", std::nullopt);
        clear_line(session);
        session.finish();
        EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
    }
}

TEST(ShelfWithBash, ARepeatedEnterDoesNotRunThePlacedCommand)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        SCOPED_TRACE(keymap.name);
        ShelfSession shelf(keymap.bashrc);
        AskSession& session = shelf.session;
        open_shelf(session);
        const std::size_t before = session.shown().size();
        session.type("\r");
        session.type("\r");
        answer_cursor_query(session, before, "\x1b[5;3R");
        // At once after the acknowledgement, and while the command is typed out.
        session.type("\r");
        session.watch(100ms);
        session.type("\r");
        session.watch(800ms);
        EXPECT_EQ(session.shown().find("total ", before), std::string::npos);
        clear_line(session);
        session.finish();
        EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
    }
}

TEST(ShelfWithBash, TabChoosesAnotherCommandAndScrollingShowsOlderOnes)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    open_shelf(session);
    std::string drawn = drawn_by(session, "\x1b[H");
    EXPECT_NE(drawn.find("how do I find"), std::string::npos) << ::testing::PrintToString(drawn);
    EXPECT_NE(drawn.find("↓ newer"), std::string::npos);
    drawn = drawn_by(session, "\x1b[F");
    EXPECT_NE(drawn.find("compress the logs folder"), std::string::npos) << ::testing::PrintToString(drawn);
    EXPECT_EQ(drawn.find("↓ newer"), std::string::npos);
    EXPECT_NE(drawn.find("\x1b[1;7m\u203a ls -la"), std::string::npos) << ::testing::PrintToString(drawn);
    // Back from the newest command to the one before it, which the view moves to show.
    drawn = drawn_by(session, "\x1b[Z");
    EXPECT_NE(drawn.find("\x1b[1;7m\u203a find . -type f -size +100M"), std::string::npos)
        << ::testing::PrintToString(drawn);
    press(session, "\r");
    session.watch(800ms);
    run_line(session, "\r", "$ ");
    session.finish();
    EXPECT_EQ(recorded_commands(session), (std::vector<std::string>{"find . -type f -size +100M"}));
}

TEST(ShelfWithBash, TheDismissKeyClosesTheShelfAndTheFocusKeyOpensItAgain)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    for (int round = 0; round < 3; ++round)
    {
        SCOPED_TRACE(round);
        session.type("echo ke''pt");
        ASSERT_TRUE(session.wait_for("echo ke''pt"));
        open_shelf(session);
        dismiss(session, "q");
        ASSERT_TRUE(wait_for_pty_rows(session, 24));
        session.watch(200ms);
        run_line(session, "\r", "kept\r\n");
    }
    session.finish();
    EXPECT_EQ(recorded_commands(session), std::vector<std::string>(3, "echo ke''pt"));
}

TEST(ShelfWithBash, TheFocusKeyInTheShelfClosesItAndKeepsThePendingLine)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        SCOPED_TRACE(keymap.name);
        ShelfSession shelf(with_line_report(keymap.bashrc));
        AskSession& session = shelf.session;
        type_in(session, keymap, "echo ke''pt");
        for (int round = 0; round < 3; ++round)
        {
            SCOPED_TRACE(round);
            open_shelf(session);
            dismiss(session, kFocusKey);
            ASSERT_TRUE(wait_for_pty_rows(session, 24));
            session.watch(200ms);
        }
        EXPECT_TRUE(session.executions_after().empty());
        expect_line(session, "echo ke''pt", std::nullopt);
        session.finish();
        EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
    }
}

TEST(ShelfWithBash, EscLeavesTheShelfOpenAndTheFocusKeyFocusesItAgain)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    open_shelf(session);
    press(session, "\x1b");
    EXPECT_EQ(session.pty_rows(), 14);
    const std::string drawn = drawn_by(session, kFocusKey);
    EXPECT_NE(drawn.find("Shelf focus"), std::string::npos) << ::testing::PrintToString(drawn);
    EXPECT_EQ(session.pty_rows(), 14);
    press(session, "\x1b");
    run_line(session, "echo st''ill\r", "still\r\n");
    session.finish();
}

TEST(ShelfWithBash, ReopeningKeepsTheScrollPositionAndTheSelection)
{
    for (const std::string_view close : {kFocusKey, std::string_view("q")})
    {
        SCOPED_TRACE(::testing::PrintToString(close));
        ShelfSession shelf(with_line_report("PS1='$ '\n"));
        AskSession& session = shelf.session;
        open_shelf(session);
        // Back to the oldest message, whose second command is selected, and round all three
        // commands to it again: not what a shelf opened for the first time shows.
        press(session, "\x1b[H");
        press(session, "\t");
        press(session, "\t");
        press(session, "\t");
        dismiss(session, close);
        ASSERT_TRUE(wait_for_pty_rows(session, 24));
        session.watch(200ms);
        const std::size_t before = session.shown().size();
        open_shelf(session);
        session.watch(100ms);
        const std::string drawn = session.shown().substr(before);
        EXPECT_NE(drawn.find(std::format("\x1b[1;7m\u203a {}", kFindCommand)), std::string::npos)
            << ::testing::PrintToString(drawn);
        press(session, "\r");
        session.watch(800ms);
        expect_line(session, kFindCommand, kFindCommand.size());
        clear_line(session);
        session.finish();
        EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
    }
}

TEST(ShelfWithBash, TheConfiguredKeysAndHeightAreUsed)
{
    ShelfSession shelf(
        "PS1='$ '\n", ShelfOptions{.focus_shortcut = AiShortcut::CtrlCaret, .dismiss_key = 'x', .rows = 5});
    AskSession& session = shelf.session;
    const std::size_t before = session.shown().size();
    session.type("\x1e");
    answer_cursor_query(session, before, "\x1b[5;3R");
    ASSERT_TRUE(wait_for_pty_rows(session, 19));
    session.watch(200ms);
    session.type("q");
    session.watch(200ms);
    EXPECT_EQ(session.pty_rows(), 19);
    dismiss(session, "x");
    EXPECT_TRUE(wait_for_pty_rows(session, 24));
    session.finish();
}

TEST(ShelfWithBash, AUsersOwnBindingOfAConfiguredFocusKeyIsKept)
{
    ShelfSession shelf("PS1='$ '\nbind '\"\\C-^\": \"mine\"'\n", ShelfOptions{.focus_shortcut = AiShortcut::CtrlCaret});
    AskSession& session = shelf.session;
    EXPECT_NE(session.shown().find("binds Ctrl+^"), std::string::npos) << ::testing::PrintToString(session.shown());
    const std::size_t before = session.shown().size();
    session.type("\x1e");
    ASSERT_TRUE(session.wait_for("mine", before)) << ::testing::PrintToString(session.shown().substr(before));
    EXPECT_EQ(session.shown().find(kCursorQuery, before), std::string::npos);
    clear_line(session);
    session.finish();
}

TEST(ShelfWithBash, ATerminalThatBecomesTooSmallGivesBashTheKeysBack)
{
    ShelfSession shelf;
    AskSession& session = shelf.session;
    open_shelf(session);
    const std::size_t before = session.shown().size();
    session.resize_screen(WindowSize{.rows = 9, .columns = 80});
    answer_cursor_query(session, before, "\x1b[2;3R");
    ASSERT_TRUE(wait_for_pty_rows(session, 9));
    session.watch(300ms);
    run_line(session, "echo sm''all\r", "small\r\n");
    session.finish();
}

// Command assistance in the shelf (S4). Each drawing asks where the cursor is, so these
// answer every query while they wait.
struct ShelfScreen
{
    AskSession& session;
    std::size_t answered = 0;

    // Answers the cursor queries not yet answered.
    void answer()
    {
        for (std::size_t next = session.shown().find(kCursorQuery, answered); next != std::string::npos;
             next = session.shown().find(kCursorQuery, answered))
        {
            answered = next + kCursorQuery.size();
            session.type("\x1b[5;3R");
        }
    }

    // Whether `text` appears in what is shown from `from`.
    bool shows(std::string_view text, std::size_t from)
    {
        const auto deadline = std::chrono::steady_clock::now() + support::kWaitLimit;
        while (session.shown().find(text, from) == std::string::npos && std::chrono::steady_clock::now() < deadline)
        {
            answer();
            session.watch(10ms);
        }
        return session.shown().find(text, from) != std::string::npos;
    }

    // Lets what is under way be drawn.
    void settle(std::chrono::milliseconds duration = 300ms)
    {
        const auto deadline = std::chrono::steady_clock::now() + duration;
        while (std::chrono::steady_clock::now() < deadline)
        {
            answer();
            session.watch(10ms);
        }
    }

    // Types `keys` and returns what was shown for them.
    std::string press(std::string_view keys)
    {
        const std::size_t before = session.shown().size();
        session.type(keys);
        settle();
        return session.shown().substr(before);
    }
};

// Ctrl+Space, the AI shortcut of these sessions.
constexpr std::string_view kAsk{"\0", 1};

// An interactive bash whose requests `provider` answers, the shelf empty unless
// `conversation` says otherwise.
struct AiShelf
{
    explicit AiShelf(
        const CommandProvider& provider,
        const std::string& bashrc = "PS1='$ '\n",
        const Transcript& conversation = Transcript{})
        : session(provider, with_line_report(bashrc), AiShortcut::CtrlSpace, {}, false, true, {}, conversation),
          screen{session}
    {
        answer_probe(session);
        session.watch(200ms);
        screen.answered = session.shown().size();
    }

    // Submits `line` and waits until the shelf shows it being thought about.
    void ask(std::string_view line)
    {
        if (!line.empty())
        {
            session.type(line);
            ASSERT_TRUE(session.wait_for(line));
        }
        const std::size_t before = session.shown().size();
        session.type(kAsk);
        ASSERT_TRUE(screen.shows("Thinking, please wait", before))
            << ::testing::PrintToString(session.shown().substr(before));
        screen.settle();
    }

    AskSession session;
    ShelfScreen screen;
};

ai::CommandReplyResult two_commands()
{
    return commands_reply(
        {{.command = "ls -la", .description = "List every file"}, {.command = "pwd", .description = "Show where"}});
}

constexpr std::string_view kCursorLeft = "\x1b[D";

TEST(ShelfAssistance, TheReplyShowsInTheShelfAndNothingIsPlacedUntilChosen)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        SCOPED_TRACE(keymap.name);
        const CommandProvider provider(two_commands(), true);
        AiShelf shelf(provider, keymap.bashrc);
        AskSession& session = shelf.session;
        type_in(session, keymap, "list files");
        for (int step = 0; step < 4; ++step)
        {
            session.type(kCursorLeft);
        }
        session.watch(100ms);
        const std::size_t before = session.shown().size();
        session.type(kAsk);
        ASSERT_TRUE(shelf.screen.shows("Thinking, please wait", before));
        EXPECT_EQ(session.pty_rows(), 14);
        const std::size_t replied = session.shown().size();
        provider.release();
        ASSERT_TRUE(shelf.screen.shows("List every file", replied));
        shelf.screen.settle(700ms);
        EXPECT_NE(session.shown().find("Bash focus", replied), std::string::npos);
        // Only the line, classified once and answered once.
        ASSERT_EQ(provider.classifications().size(), 1U);
        ASSERT_EQ(provider.requests().size(), 1U);
        // The line and the cursor are where they were.
        std::size_t report = session.shown().size();
        session.type("\x07");
        ASSERT_TRUE(session.wait_for(keymap.command_mode ? "<list files|" : "<list files|6>", report))
            << ::testing::PrintToString(session.shown().substr(report));
        shelf.screen.press(kFocusKey);
        shelf.screen.press("\r");
        shelf.screen.settle(800ms);
        expect_line(session, "ls -la", keymap.command_mode ? std::nullopt : std::optional<std::size_t>(6));
        clear_line(session);
        session.finish();
        EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
    }
}

TEST(ShelfAssistance, TheShelfWorksWhileARequestIsPendingAndAScrolledViewStays)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        SCOPED_TRACE(keymap.name);
        const CommandProvider provider(two_commands(), true);
        AiShelf shelf(provider, keymap.bashrc, sample_conversation());
        AskSession& session = shelf.session;
        type_in(session, keymap, "list files");
        shelf.ask("");
        EXPECT_NE(shelf.screen.press(kFocusKey).find("Shelf focus"), std::string::npos);
        EXPECT_NE(shelf.screen.press("\x1b[H").find("how do I find"), std::string::npos);
        // Nothing is placed while the request is pending.
        EXPECT_NE(shelf.screen.press("\r").find("Waiting for the reply"), std::string::npos);
        // Closed, opened and left again.
        shelf.screen.press("q");
        ASSERT_TRUE(wait_for_pty_rows(session, 24));
        shelf.screen.press(kFocusKey);
        ASSERT_TRUE(wait_for_pty_rows(session, 14));
        shelf.screen.press("\x1b");
        // Back at bash, keys are still discarded, Enter included.
        shelf.screen.press("x\r");
        const std::size_t replied = session.shown().size();
        provider.release();
        ASSERT_TRUE(shelf.screen.shows("newer", replied)) << ::testing::PrintToString(session.shown().substr(replied));
        shelf.screen.settle(700ms);
        EXPECT_EQ(session.shown().find("List every file", replied), std::string::npos) << "the view stayed";
        expect_line(session, "list files", std::nullopt);
        clear_line(session);
        session.finish();
        EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
    }
}

TEST(ShelfAssistance, ALongReplyShowsFromItsStartAndItsFirstCommandIsSelected)
{
    const std::string description(200, 'd');
    const CommandProvider provider(
        commands_reply(
            {{.command = "echo first", .description = description},
             {.command = "echo second", .description = description},
             {.command = "echo third", .description = "The last one"}}),
        true);
    AiShelf shelf(provider);
    AskSession& session = shelf.session;
    shelf.ask("print things");
    provider.release();
    shelf.screen.settle(700ms);
    EXPECT_NE(session.shown().find("echo first"), std::string::npos);
    EXPECT_EQ(session.shown().find("The last one"), std::string::npos);
    shelf.screen.press(kFocusKey);
    shelf.screen.press("\r");
    shelf.screen.settle(800ms);
    expect_line(session, "echo first", 10);
    clear_line(session);
    session.finish();
    EXPECT_TRUE(session.executions_after().empty());
}

TEST(ShelfAssistance, AnEnterAsTheReplyArrivesPlacesNothing)
{
    const CommandProvider provider(two_commands(), true);
    AiShelf shelf(provider);
    AskSession& session = shelf.session;
    shelf.ask("list files");
    shelf.screen.press(kFocusKey);
    const std::size_t replied = session.shown().size();
    provider.release();
    ASSERT_TRUE(shelf.screen.shows("List every file", replied));
    session.type("\r");
    shelf.screen.settle(800ms);
    shelf.screen.press("\x1b");
    expect_line(session, "list files", 10);
    clear_line(session);
    session.finish();
    EXPECT_TRUE(session.executions_after().empty());
}

TEST(ShelfAssistance, CancellingKeepsTheLineAndClosesOnlyAShelfTheRequestOpened)
{
    enum class Shelf
    {
        ClosedBefore,
        OpenBefore,
        UsedMeanwhile,
    };
    for (const Shelf state : {Shelf::ClosedBefore, Shelf::OpenBefore, Shelf::UsedMeanwhile})
    {
        SCOPED_TRACE(static_cast<int>(state));
        const CommandProvider provider(two_commands(), true);
        AiShelf shelf(provider);
        AskSession& session = shelf.session;
        if (state == Shelf::OpenBefore)
        {
            shelf.screen.press(kFocusKey);
            shelf.screen.press("\x1b");
        }
        shelf.ask("list files");
        if (state == Shelf::UsedMeanwhile)
        {
            shelf.screen.press(kFocusKey);
            shelf.screen.press("\x1b");
        }
        const std::string drawn = shelf.screen.press("\x1b");
        ASSERT_TRUE(wait_for_pty_rows(session, state == Shelf::ClosedBefore ? 24 : 14));
        if (state == Shelf::ClosedBefore)
        {
            EXPECT_NE(shelf.screen.press(kFocusKey).find("Cancelled"), std::string::npos);
            shelf.screen.press("\x1b");
        }
        else
        {
            EXPECT_NE(drawn.find("Cancelled"), std::string::npos) << ::testing::PrintToString(drawn);
        }
        expect_line(session, "list files", 10);
        clear_line(session);
        session.finish();
        EXPECT_TRUE(session.executions_after().empty());
    }
}

TEST(ShelfAssistance, FailuresAndRefusalsAreShownInTheShelf)
{
    const std::pair<ai::CommandReplyResult, std::string_view> cases[] = {
        {std::unexpected(ai::ProviderError{.message = "the network is down"}), "the network is down"},
        {ai::CommandReply{
             .source = ai::reply_source::LocalStandIn{}, .outcome = ai::command_reply::Unable{.reason = "too vague"}},
         "too vague"},
        {commands_reply({{.command = "printf '\x1b[2J'", .description = "Clears"}}), "could be placed"},
    };
    for (const auto& [reply, expected] : cases)
    {
        SCOPED_TRACE(expected);
        const CommandProvider provider(reply, true);
        AiShelf shelf(provider);
        AskSession& session = shelf.session;
        shelf.ask("do it");
        const std::size_t replied = session.shown().size();
        provider.release();
        ASSERT_TRUE(shelf.screen.shows(expected, replied)) << ::testing::PrintToString(session.shown().substr(replied));
        shelf.screen.settle();
        expect_line(session, "do it", 5);
        clear_line(session);
        session.finish();
        EXPECT_TRUE(session.executions_after().empty());
    }
}

TEST(ShelfAssistance, AfterAFailureTheShelfKeysAndTheShortcutStillWork)
{
    for (const ShelfKeymap& keymap : kShelfKeymaps)
    {
        SCOPED_TRACE(keymap.name);
        const CommandProvider provider(
            std::unexpected(ai::ProviderError{.message = "a reason with success (after one correction attempt)"}),
            true);
        AiShelf shelf(provider, keymap.bashrc);
        AskSession& session = shelf.session;
        type_in(session, keymap, "list files");
        for (int step = 0; step < 4; ++step)
        {
            session.type(kCursorLeft);
        }
        session.watch(100ms);
        std::size_t before = session.shown().size();
        session.type(kAsk);
        ASSERT_TRUE(shelf.screen.shows("Thinking, please wait", before));
        provider.release();
        ASSERT_TRUE(shelf.screen.shows("tries again. Esc returns", before))
            << ::testing::PrintToString(session.shown().substr(before));
        shelf.screen.settle(700ms);
        EXPECT_NE(shelf.screen.press(kFocusKey).find("Shelf focus"), std::string::npos);
        EXPECT_NE(shelf.screen.press("\r").find("No command to place"), std::string::npos);
        EXPECT_NE(shelf.screen.press("\x1b").find("Bash focus"), std::string::npos);
        // Closed by the dismiss key and by the focus key, and opened again.
        for (const std::string_view close : {std::string_view("q"), kFocusKey})
        {
            shelf.screen.press(kFocusKey);
            shelf.screen.press(close);
            ASSERT_TRUE(wait_for_pty_rows(session, 24));
        }
        shelf.screen.press(kFocusKey);
        ASSERT_TRUE(wait_for_pty_rows(session, 14));
        // The shortcut in the shelf gives bash the focus and asks again with the line.
        before = session.shown().size();
        session.type(kAsk);
        ASSERT_TRUE(shelf.screen.shows("Thinking, please wait", before))
            << ::testing::PrintToString(session.shown().substr(before));
        shelf.screen.settle();
        EXPECT_NE(session.shown().find("Bash focus", before), std::string::npos);
        provider.release();
        ASSERT_TRUE(provider.wait_for_returns(2));
        shelf.screen.settle(700ms);
        // And so does the shortcut from bash.
        before = session.shown().size();
        session.type(kAsk);
        ASSERT_TRUE(shelf.screen.shows("Thinking, please wait", before));
        shelf.screen.settle();
        provider.release();
        ASSERT_TRUE(provider.wait_for_returns(3));
        shelf.screen.settle(700ms);
        ASSERT_EQ(provider.requests().size(), 3U);
        for (const ai::CommandRequest& request : provider.requests())
        {
            EXPECT_EQ(request.line(), "list files");
        }
        // The line and the cursor are where they were.
        const std::size_t report = session.shown().size();
        session.type("\x07");
        ASSERT_TRUE(session.wait_for(keymap.command_mode ? "<list files|" : "<list files|6>", report))
            << ::testing::PrintToString(session.shown().substr(report));
        clear_line(session);
        session.finish();
        EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
    }
}

TEST(ShelfAssistance, TheShortcutInTheShelfCancelsAPendingRequestAsInBash)
{
    const CommandProvider provider(two_commands(), true);
    AiShelf shelf(provider);
    AskSession& session = shelf.session;
    shelf.screen.press(kFocusKey);
    shelf.screen.press("\x1b");
    shelf.ask("list files");
    shelf.screen.press(kFocusKey);
    // Keys after it in the same read go nowhere.
    const std::string drawn = shelf.screen.press(std::string(kAsk) + "x\r");
    EXPECT_NE(drawn.find("Cancelled"), std::string::npos) << ::testing::PrintToString(drawn);
    EXPECT_NE(drawn.find("Bash focus"), std::string::npos) << ::testing::PrintToString(drawn);
    ASSERT_TRUE(provider.wait_for_returns(1));
    EXPECT_EQ(provider.requests().size(), 1U);
    expect_line(session, "list files", 10);
    clear_line(session);
    session.finish();
    EXPECT_TRUE(session.executions_after().empty()) << ::testing::PrintToString(recorded_commands(session));
}

TEST(ShelfAssistance, AReplyForAShelfClosedMeanwhileSaysWhereItIs)
{
    const CommandProvider provider(two_commands(), true);
    AiShelf shelf(provider);
    AskSession& session = shelf.session;
    shelf.ask("list files");
    shelf.screen.press(kFocusKey);
    shelf.screen.press("q");
    ASSERT_TRUE(wait_for_pty_rows(session, 24));
    const std::size_t replied = session.shown().size();
    provider.release();
    ASSERT_TRUE(shelf.screen.shows("The reply is in the AI shelf. Press F7", replied))
        << ::testing::PrintToString(session.shown().substr(replied));
    EXPECT_EQ(session.pty_rows(), 24);
    EXPECT_NE(shelf.screen.press(kFocusKey).find("List every file"), std::string::npos);
    shelf.screen.press("\x1b");
    clear_line(session);
    session.finish();
}

TEST(ShelfAssistance, WithoutTheShelfAssistanceIsInlineAndBenSaysWhyOnce)
{
    for (const bool small : {false, true})
    {
        SCOPED_TRACE(small ? "too small" : "no cursor report");
        const CommandProvider provider(two_commands());
        AskSession session(
            provider, std::string("PS1='$ '\n"), AiShortcut::CtrlSpace, {}, false, true, {}, Transcript{});
        ASSERT_TRUE(session.wait_for(kCursorQuery));
        if (small)
        {
            session.type("\x1b[1;1R");
            session.watch(200ms);
            session.resize_screen(WindowSize{.rows = 9, .columns = 80});
            session.watch(200ms);
        }
        else
        {
            // The check is given up.
            session.watch(1300ms);
        }
        const std::string_view note = small ? "(no AI shelf: terminal too small)" : "(no AI shelf: no cursor report)";
        for (int round = 0; round < 2; ++round)
        {
            session.type("list files");
            ASSERT_TRUE(session.wait_for("list files"));
            const std::size_t before = session.shown().size();
            session.type(kAsk);
            // Placed inline, as before.
            ASSERT_TRUE(session.wait_for("Suggestion 1 of 2", before))
                << ::testing::PrintToString(session.shown().substr(before));
            EXPECT_EQ(session.shown().find(note, before) != std::string::npos, round == 0);
            session.type("\x15");
            session.watch(300ms);
        }
        session.finish();
        EXPECT_TRUE(session.executions_after().empty());
    }
}

} // namespace
