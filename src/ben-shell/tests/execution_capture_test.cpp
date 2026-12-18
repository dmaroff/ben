#include "execution_capture.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <utility>

namespace
{

using ben::shell::Attribution;
using ben::shell::ExecutionCapture;
using ben::shell::FinishedExecution;
using ben::shell::SystemTime;
using ben::shell::readline::HistoryEntry;
using ben::shell::readline::HistoryState;
using ben::shell::readline::PromptReport;
using ben::shell::readline::StartReport;
using ben::shell::readline::SubmittedLine;

constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";

const SystemTime kT0{std::chrono::seconds(1000)};
const SystemTime kT1{std::chrono::seconds(1001)};

// The history as a report gives it, with the defaults of a usual session.
HistoryState history(std::optional<HistoryEntry> last, std::string control = "ignoreboth", std::string ignore = "")
{
    return HistoryState{
        .on = true,
        .control = std::move(control),
        .ignore = std::move(ignore),
        .last_known = true,
        .last = std::move(last)};
}

HistoryEntry entry(std::uint64_t number, std::string text)
{
    return HistoryEntry{.number = number, .text = std::move(text)};
}

PromptReport prompt_report(std::uint64_t n, HistoryState state, std::optional<int> status = 0)
{
    PromptReport report{
        .prompt = n, .status = status, .hook_last = true, .working_directory = "/home/u", .history = std::move(state)};
    if (status)
    {
        report.pipe_status = {*status};
    }
    return report;
}

StartReport start_report(std::uint64_t n, HistoryState state)
{
    return StartReport{.prompt = n, .working_directory = "/home/u", .history = std::move(state)};
}

// A capture at prompt 1, with `last` as the last history entry.
ExecutionCapture at_prompt(std::optional<HistoryEntry> last, std::string control = "ignoreboth")
{
    ExecutionCapture capture{std::string(kToken)};
    EXPECT_FALSE(capture.prompt(prompt_report(1, history(std::move(last), std::move(control))), kT0));
    return capture;
}

TEST(ExecutionCapture, ALineBashAddsToItsHistoryIsRecordedWithItsOutputAndStatus)
{
    ExecutionCapture capture = at_prompt(entry(4, "ls"));
    capture.submitted({.prompt = 1, .line = "make  test"});
    EXPECT_FALSE(capture.start(start_report(1, history(entry(5, "make  test"))), kT0));
    capture.output("building\r\n\x1b[31merror\x1b[0m\r\n");
    PromptReport closing = prompt_report(2, history(entry(5, "make  test")), 2);
    closing.pipe_status = {0, 2};
    closing.working_directory = "/home/u/src";
    const std::optional<FinishedExecution> finished = capture.prompt(closing, kT1);

    ASSERT_TRUE(finished);
    EXPECT_EQ(finished->command, "make  test");
    EXPECT_EQ(finished->working_directory, "/home/u");
    EXPECT_EQ(finished->final_working_directory, "/home/u/src");
    EXPECT_EQ(finished->started_at, kT0);
    EXPECT_EQ(finished->completed_at, kT1);
    EXPECT_EQ(finished->exit_code, 2);
    EXPECT_EQ(finished->pipe_status, (std::vector<int>{0, 2}));
    EXPECT_FALSE(finished->used_full_screen);
    ASSERT_TRUE(finished->output);
    EXPECT_EQ(finished->output->text, "building\nerror\n");
    EXPECT_FALSE(finished->output->truncated);
    EXPECT_EQ(finished->output->original_size, 26U);
    EXPECT_EQ(finished->output->attribution, Attribution::Certain);
}

TEST(ExecutionCapture, TheCommandIsTheHistoryEntryNotTheTypedLine)
{
    // `!!` expanded, and a multiline command as Bash joined it.
    ExecutionCapture capture = at_prompt(entry(7, "echo hi"));
    capture.submitted({.prompt = 1, .line = "!!"});
    EXPECT_FALSE(capture.start(start_report(1, history(entry(8, "echo hi"))), kT0));
    const std::optional<FinishedExecution> finished =
        capture.prompt(prompt_report(2, history(entry(8, "echo hi"))), kT1);
    ASSERT_TRUE(finished);
    EXPECT_EQ(finished->command, "echo hi");
    EXPECT_FALSE(finished->output) << "no output was written";
}

// Runs one line from prompt 1 and returns what is recorded, with `before` and `after` the last
// history entry at the prompt and when the line starts.
std::optional<FinishedExecution> run_line(
    ExecutionCapture& capture,
    std::uint64_t n,
    const HistoryState& before,
    const HistoryState& after,
    std::optional<std::string> line)
{
    EXPECT_FALSE(capture.prompt(prompt_report(n, before), kT0));
    if (line)
    {
        capture.submitted({.prompt = n, .line = std::move(line)});
    }
    EXPECT_FALSE(capture.start(start_report(n, after), kT0));
    capture.output("output of the command\r\n");
    return capture.prompt(prompt_report(n + 1, after), kT1);
}

TEST(ExecutionCapture, LinesBashLeavesOutOfItsHistoryLeaveNoTrace)
{
    struct Case
    {
        std::string name;
        HistoryState after;
        std::string line;
    };
    const std::vector<Case> cases = {
        // A leading space under ignorespace or ignoreboth, a HISTIGNORE match, history off: the
        // history is unchanged, and the line is not the last entry.
        {"leading space", history(entry(4, "ls")), " cat secret"},
        {"HISTIGNORE", history(entry(4, "ls"), "ignoreboth", "cat *"), "cat secret"},
        {"history off",
         HistoryState{.on = false, .control = "ignoreboth", .ignore = "", .last_known = true, .last = entry(4, "ls")},
         "cat secret"},
        // A private line equal to the last entry, with a leading space.
        {"private repeat", history(entry(4, "ls")), " ls"},
    };
    for (const Case& c : cases)
    {
        ExecutionCapture capture{std::string(kToken)};
        // An execution recorded first, so the repeat rule has settings to compare.
        ASSERT_TRUE(run_line(capture, 1, history(entry(3, "pwd")), history(entry(4, "ls")), "ls")) << c.name;
        EXPECT_FALSE(run_line(capture, 3, history(entry(4, "ls")), c.after, c.line)) << c.name;
        EXPECT_FALSE(capture.capturing()) << c.name;
    }
}

TEST(ExecutionCapture, ARepeatBashFoldsIsRecordedOnlyWhenItIsCertain)
{
    const auto first = [](ExecutionCapture& capture)
    {
        ASSERT_TRUE(run_line(capture, 1, history(entry(3, "pwd")), history(entry(4, "ls")), "ls"));
    };
    {
        // Under ignoreboth, the same line again: Bash folds it, history unchanged.
        ExecutionCapture capture{std::string(kToken)};
        first(capture);
        const std::optional<FinishedExecution> repeat =
            run_line(capture, 3, history(entry(4, "ls")), history(entry(4, "ls")), "ls");
        ASSERT_TRUE(repeat);
        EXPECT_EQ(repeat->command, "ls");
    }
    {
        // erasedups among other values.
        ExecutionCapture capture{std::string(kToken)};
        ASSERT_TRUE(run_line(
            capture, 1, history(entry(3, "pwd"), "ignorespace:erasedups"),
            history(entry(4, "ls"), "ignorespace:erasedups"), "ls"));
        EXPECT_TRUE(run_line(
            capture, 3, history(entry(4, "ls"), "ignorespace:erasedups"),
            history(entry(4, "ls"), "ignorespace:erasedups"), "ls"));
    }
    struct Case
    {
        std::string name;
        HistoryState after;
        std::optional<std::string> line;
    };
    const std::vector<Case> refused = {
        {"no submitted line", history(entry(4, "ls")), std::nullopt},
        {"a different line", history(entry(4, "ls")), "ls -l"},
        {"HISTCONTROL does not fold", history(entry(4, "ls"), "ignorespace"), "ls"},
        {"HISTCONTROL changed", history(entry(4, "ls"), "ignoredups"), "ls"},
        {"HISTIGNORE changed", history(entry(4, "ls"), "ignoreboth", "ls"), "ls"},
        {"history off",
         HistoryState{.on = false, .control = "ignoreboth", .ignore = "", .last_known = true, .last = entry(4, "ls")},
         "ls"},
        {"settings too long to report",
         HistoryState{.on = true, .control = std::nullopt, .ignore = "", .last_known = true, .last = entry(4, "ls")},
         "ls"},
    };
    for (const Case& c : refused)
    {
        ExecutionCapture capture{std::string(kToken)};
        first(capture);
        EXPECT_FALSE(run_line(capture, 3, history(entry(4, "ls")), c.after, c.line)) << c.name;
    }
    // No execution recorded yet: nothing to compare the settings with.
    ExecutionCapture fresh{std::string(kToken)};
    EXPECT_FALSE(run_line(fresh, 1, history(entry(4, "ls")), history(entry(4, "ls")), "ls"));
}

TEST(ExecutionCapture, WithoutAReliableBaselineTheExecutionIsOmitted)
{
    {
        // No prompt report before the start.
        ExecutionCapture capture{std::string(kToken)};
        EXPECT_FALSE(capture.start(start_report(1, history(entry(5, "ls"))), kT0));
        capture.output("x\n");
        EXPECT_FALSE(capture.prompt(prompt_report(2, history(entry(5, "ls"))), kT1));
    }
    {
        // A prompt Ben did not see came between: the start's prompt number is not the baseline's.
        ExecutionCapture capture = at_prompt(entry(4, "ls"));
        EXPECT_FALSE(capture.start(start_report(2, history(entry(5, "cat x"))), kT0));
        EXPECT_FALSE(capture.capturing());
    }
    {
        // Something in PROMPT_COMMAND runs after Ben's hook, such as `history -n`.
        ExecutionCapture capture{std::string(kToken)};
        PromptReport report = prompt_report(1, history(entry(4, "ls")));
        report.hook_last = false;
        EXPECT_FALSE(capture.prompt(report, kT0));
        EXPECT_FALSE(capture.start(start_report(1, history(entry(5, "from another terminal"))), kT0));
        EXPECT_FALSE(capture.capturing());
    }
    {
        // A history entry too long to report, before or after.
        for (bool before_known : {false, true})
        {
            HistoryState before = history(entry(4, "ls"));
            HistoryState after = history(entry(5, "long"));
            (before_known ? after : before).last_known = false;
            ExecutionCapture capture{std::string(kToken)};
            EXPECT_FALSE(run_line(capture, 1, before, after, "long"));
        }
    }
    {
        // A prompt or start message without a valid report.
        ExecutionCapture capture{std::string(kToken)};
        EXPECT_FALSE(capture.prompt(std::nullopt, kT0));
        EXPECT_FALSE(capture.start(start_report(1, history(entry(5, "ls"))), kT0));
        EXPECT_FALSE(capture.capturing());
        ExecutionCapture other = at_prompt(entry(4, "ls"));
        EXPECT_FALSE(other.start(std::nullopt, kT0));
        EXPECT_FALSE(other.capturing());
    }
}

TEST(ExecutionCapture, TheStatusIsUnknownUnlessTheNextPromptReportsItReliably)
{
    {
        // Ben's hook did not run first in its own element: the report says so.
        ExecutionCapture capture = at_prompt(entry(4, "ls"));
        EXPECT_FALSE(capture.start(start_report(1, history(entry(5, "false"))), kT0));
        const std::optional<FinishedExecution> finished =
            capture.prompt(prompt_report(2, history(entry(5, "false")), std::nullopt), kT1);
        ASSERT_TRUE(finished);
        EXPECT_FALSE(finished->exit_code);
        EXPECT_TRUE(finished->pipe_status.empty());
    }
    {
        // A prompt was missed: the status reported is not this command's.
        ExecutionCapture capture = at_prompt(entry(4, "ls"));
        EXPECT_FALSE(capture.start(start_report(1, history(entry(5, "exec >file"))), kT0));
        capture.output("x\n");
        const std::optional<FinishedExecution> finished =
            capture.prompt(prompt_report(3, history(entry(7, "y")), 1), kT1);
        ASSERT_TRUE(finished);
        EXPECT_FALSE(finished->exit_code);
        ASSERT_TRUE(finished->output);
        EXPECT_EQ(finished->output->attribution, Attribution::Uncertain);
    }
}

TEST(ExecutionCapture, PastedLinesAreEachRecordedAndAllButTheLastHaveNoStatus)
{
    ExecutionCapture capture = at_prompt(entry(3, "pwd"));
    capture.submitted({.prompt = 1, .line = "echo p1\necho p2\necho p3"});
    EXPECT_FALSE(capture.start(start_report(1, history(entry(4, "echo p1"))), kT0));
    capture.output("p1\r\n");
    const std::optional<FinishedExecution> first = capture.start(start_report(1, history(entry(5, "echo p2"))), kT0);
    capture.output("p2\r\n");
    const std::optional<FinishedExecution> second = capture.start(start_report(1, history(entry(6, "echo p3"))), kT0);
    capture.output("p3\r\n");
    const std::optional<FinishedExecution> third =
        capture.prompt(prompt_report(2, history(entry(6, "echo p3")), 0), kT1);
    ASSERT_TRUE(first && second && third);
    EXPECT_EQ(first->command, "echo p1");
    EXPECT_EQ(second->command, "echo p2");
    EXPECT_EQ(third->command, "echo p3");
    EXPECT_FALSE(first->exit_code);
    EXPECT_FALSE(second->exit_code);
    EXPECT_EQ(third->exit_code, 0);
    EXPECT_EQ(first->output->text, "p1\n");
    EXPECT_EQ(second->output->text, "p2\n");
    EXPECT_EQ(third->output->text, "p3\n");
    EXPECT_EQ(first->output->attribution, Attribution::Uncertain);
    EXPECT_EQ(third->output->attribution, Attribution::Uncertain) << "it followed another line without a prompt";
}

TEST(ExecutionCapture, OutputIsCertainOnlyWithoutJobsOrHooksThatCouldHaveWrittenIt)
{
    const auto attribution = [](std::uint64_t jobs_before, std::uint64_t jobs_after, bool hooks)
    {
        ExecutionCapture capture{std::string(kToken)};
        PromptReport before = prompt_report(1, history(entry(4, "ls")));
        before.jobs = jobs_before;
        before.hooks_before = hooks;
        EXPECT_FALSE(capture.prompt(before, kT0));
        EXPECT_FALSE(capture.start(start_report(1, history(entry(5, "make"))), kT0));
        capture.output("text\n");
        PromptReport after = prompt_report(2, history(entry(5, "make")));
        after.jobs = jobs_after;
        after.hooks_before = hooks;
        return capture.prompt(after, kT1)->output->attribution;
    };
    EXPECT_EQ(attribution(0, 0, false), Attribution::Certain);
    EXPECT_EQ(attribution(1, 0, false), Attribution::Uncertain);
    EXPECT_EQ(attribution(0, 1, false), Attribution::Uncertain);
    EXPECT_EQ(attribution(0, 0, true), Attribution::Uncertain);
}

TEST(ExecutionCapture, AnExecutionStillOpenWhenBashEndsIsUnattributable)
{
    ExecutionCapture capture = at_prompt(entry(4, "ls"));
    EXPECT_FALSE(capture.start(start_report(1, history(entry(5, "exit"))), kT0));
    capture.output("exit\r\n");
    const std::optional<FinishedExecution> finished = capture.end();
    ASSERT_TRUE(finished);
    EXPECT_FALSE(finished->exit_code);
    EXPECT_FALSE(finished->completed_at);
    EXPECT_EQ(finished->output->attribution, Attribution::Unattributable);
}

TEST(ExecutionCapture, OutputBetweenExecutionsAndOfOmittedOnesIsNeverKept)
{
    ExecutionCapture capture = at_prompt(entry(4, "ls"));
    capture.output("typed at the prompt\r\n");
    capture.submitted({.prompt = 1, .line = " cat secret"});
    EXPECT_FALSE(capture.start(start_report(1, history(entry(4, "ls"))), kT0));
    capture.output("the secret\r\n");
    EXPECT_FALSE(capture.prompt(prompt_report(2, history(entry(4, "ls"))), kT1));
    capture.submitted({.prompt = 2, .line = "date"});
    EXPECT_FALSE(capture.start(start_report(2, history(entry(5, "date"))), kT0));
    capture.output("Monday\r\n");
    const std::optional<FinishedExecution> finished = capture.prompt(prompt_report(3, history(entry(5, "date"))), kT1);
    ASSERT_TRUE(finished);
    EXPECT_EQ(finished->output->text, "Monday\n");
}

TEST(ExecutionCapture, FullScreenOutputIsMarkedAndNotKept)
{
    ExecutionCapture capture = at_prompt(entry(4, "ls"));
    EXPECT_FALSE(capture.start(start_report(1, history(entry(5, "vim notes"))), kT0));
    capture.output("\x1b[?1049h\x1b[Hthe file being edited\x1b[?1049l");
    const std::optional<FinishedExecution> finished =
        capture.prompt(prompt_report(2, history(entry(5, "vim notes"))), kT1);
    ASSERT_TRUE(finished);
    EXPECT_TRUE(finished->used_full_screen);
    ASSERT_TRUE(finished->output);
    EXPECT_EQ(finished->output->text, "");
}

} // namespace
