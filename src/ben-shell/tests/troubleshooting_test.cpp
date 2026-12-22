// The troubleshooting session and the order in which a submitted line is read (TRB-13,
// TRB-19, TRB-20, TRB-23; TEST-67), without a terminal or a provider.

#include "troubleshooting.hpp"

#include "session_history.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using ben::shell::context_choice_line;
using ben::shell::context_size;
using ben::shell::ContextChoice;
using ben::shell::Route;
using ben::shell::route_submission;
using ben::shell::Submission;
using ben::shell::TroubleshootingSession;
namespace route = ben::shell::route;

const Route kRecall = route::Recall{};
const Route kFollowUp = route::FollowUp{};
const Route kClassify = route::Classify{};

TEST(Routing, AnEmptyLineRecallsWhateverElseHolds)
{
    EXPECT_EQ(route_submission({.line = ""}), kRecall);
    EXPECT_EQ(route_submission({.line = "", .from_shelf = true, .conversation_active = true}), kRecall);
}

TEST(Routing, ALineFromTheShelfContinuesAnActiveConversation)
{
    EXPECT_EQ(route_submission({.line = "list files", .from_shelf = true, .conversation_active = true}), kFollowUp);
    // Ahead of a refinement.
    EXPECT_EQ(
        route_submission(
            {.line = "ls -l by size", .from_shelf = true, .conversation_active = true, .command = "ls -l"}),
        kFollowUp);
    // Without a conversation the shelf changes nothing.
    EXPECT_EQ(route_submission({.line = "list files", .from_shelf = true}), kClassify);
}

TEST(Routing, ACorrectedStepContinuesTheConversation)
{
    const auto submitted = [](std::string_view line, bool active = true)
    {
        return route_submission({.line = line, .conversation_active = active, .step = "df -h"});
    };
    EXPECT_EQ(submitted("df -h it shows 100%"), kFollowUp);
    // The step unchanged, modified, or run into the added text is not one.
    EXPECT_EQ(submitted("df -h"), kClassify);
    EXPECT_EQ(submitted("df -h "), kClassify);
    EXPECT_EQ(submitted("df -i it shows 100%"), kClassify);
    EXPECT_EQ(submitted("df -hT"), kClassify);
    // Nor once the conversation has ended.
    EXPECT_EQ(submitted("df -h it shows 100%", false), kClassify);
}

TEST(Routing, ACorrectedInlineCommandIsRefinedAlsoDuringAConversation)
{
    const Route refined = route::Refinement{.correction = "by size"};
    EXPECT_EQ(route_submission({.line = "ls -l by size", .command = "ls -l"}), refined);
    EXPECT_EQ(route_submission({.line = "ls -l by size", .conversation_active = true, .command = "ls -l"}), refined);
}

TEST(Routing, AnythingElseIsClassified)
{
    EXPECT_EQ(route_submission({.line = "it still fails", .conversation_active = true}), kClassify);
    EXPECT_EQ(route_submission({.line = "list files"}), kClassify);
}

TEST(Routing, FormerEndWordsHaveNoMeaning)
{
    // They are ordinary lines, with or without a conversation (D-71).
    for (const std::string_view word : {"goodbye", "exit", "end", "/goodbye", "/exit", "/end"})
    {
        EXPECT_EQ(route_submission({.line = word}), kClassify) << word;
        EXPECT_EQ(route_submission({.line = word, .conversation_active = true}), kClassify) << word;
        EXPECT_EQ(route_submission({.line = word, .from_shelf = true, .conversation_active = true}), kFollowUp) << word;
    }
}

TEST(ConversationChoiceLine, ContinueIsTheDefaultAndTheSelectedOptionIsMarked)
{
    ben::shell::ConversationChoice choice;
    EXPECT_FALSE(choice.start_new);
    ben::shell::ChoiceLine line = ben::shell::choice_line(choice);
    EXPECT_EQ(line.text.substr(0, 36), "Conversation: [Continue]   Start new");
    EXPECT_EQ(line.text.substr(line.selected_begin, line.selected_end - line.selected_begin), "[Continue]");

    choice.toggle();
    EXPECT_TRUE(choice.start_new);
    const ben::shell::ChoiceLine switched = ben::shell::choice_line(choice);
    EXPECT_EQ(
        switched.text.substr(switched.selected_begin, switched.selected_end - switched.selected_begin), "[Start new]");
    // Nothing moves when Tab is pressed, apart from the brackets.
    EXPECT_EQ(switched.text.size(), line.text.size());
    EXPECT_NE(switched.text.find("Tab/←/→ selects · Enter confirms · Esc cancels"), std::string::npos);
    EXPECT_EQ(switched.text.find("Tab switches"), std::string::npos);

    choice.toggle();
    EXPECT_FALSE(choice.start_new);
}

TEST(TroubleshootingSession, StartsWithAnAnswerAndEndsOnlyWhenEnded)
{
    TroubleshootingSession session;
    EXPECT_FALSE(session.active());

    session.answered({.request = "writing fails", .explanation = "What does it say?"});
    ASSERT_TRUE(session.active());
    session.answered({.request = "no space", .explanation = "Check the disk."});
    ASSERT_EQ(session.turns().size(), 2U);
    EXPECT_EQ(session.turns().front().request, "writing fails");
    EXPECT_FALSE(session.full(3));
    EXPECT_TRUE(session.full(2));

    session.end();
    EXPECT_FALSE(session.active());
    EXPECT_TRUE(session.turns().empty());
    // A new one holds nothing of the last.
    session.answered({.request = "another", .explanation = "Yes."});
    ASSERT_EQ(session.turns().size(), 1U);
    EXPECT_EQ(session.turns().front().request, "another");
}

// The Send step (S6d, D-75, TRB-4)

using Option = ContextChoice::Option;

TEST(ContextChoiceStep, CancelIsTheDefaultSoAStrayEnterSendsNothing)
{
    EXPECT_EQ(ContextChoice{}.selected, Option::Cancel);
}

TEST(ContextChoiceStep, TabGoesRoundTheOptionsInTheOrderTheyAreDrawn)
{
    ContextChoice choice;
    choice.next();
    EXPECT_EQ(choice.selected, Option::Send);
    choice.next();
    EXPECT_EQ(choice.selected, Option::Review);
    choice.next();
    EXPECT_EQ(choice.selected, Option::Cancel);
    choice.next();
    EXPECT_EQ(choice.selected, Option::Send);
}

TEST(ContextChoiceStep, TheLeftArrowGoesBackRoundTheOptionsAndWrapsFromSendToCancel)
{
    ContextChoice choice{.selected = Option::Send};
    choice.previous();
    EXPECT_EQ(choice.selected, Option::Cancel) << "back from the first option wraps to the last";
    choice.previous();
    EXPECT_EQ(choice.selected, Option::Review);
    choice.previous();
    EXPECT_EQ(choice.selected, Option::Send);
    // Forward and back undo each other from every option.
    for (const Option start : {Option::Send, Option::Review, Option::Cancel})
    {
        ContextChoice moved{.selected = start};
        moved.next();
        moved.previous();
        EXPECT_EQ(moved.selected, start);
        moved.previous();
        moved.next();
        EXPECT_EQ(moved.selected, start);
    }
}

TEST(ContextChoiceStep, TheHelpNamesTheKeysThatSelectConfirmAndCancel)
{
    const std::string help = "Tab/\xE2\x86\x90/\xE2\x86\x92 selects \xC2\xB7 Enter confirms \xC2\xB7 Esc cancels";
    EXPECT_EQ(help, "Tab/←/→ selects · Enter confirms · Esc cancels");
    EXPECT_TRUE(context_choice_line({}, 3, 900, false).text.ends_with("   3 commands, 900 bytes   " + help));
    EXPECT_TRUE(
        context_choice_line({}, 3, 900, false, "edited, 900 bytes").text.ends_with("   edited, 900 bytes   " + help));
    EXPECT_EQ(context_choice_line({}, 3, 900, false).text.find("Tab switches"), std::string::npos);
}

TEST(ContextChoiceStep, TheLineMarksTheSelectedOptionAndKeepsTheOptionsFirst)
{
    for (const Option selected : {Option::Send, Option::Review, Option::Cancel})
    {
        const ContextChoice choice{.selected = selected};
        const ben::shell::ChoiceLine line = context_choice_line(choice, 7, 18 * 1024, false);
        const std::string marked = std::string(line.text, line.selected_begin, line.selected_end - line.selected_begin);
        const std::string name = selected == Option::Send ? "Send" : selected == Option::Review ? "Review" : "Cancel";
        EXPECT_EQ(marked, "[" + name + "]") << line.text;
        // Exactly one option is bracketed, and the options are whole within the narrowest width.
        EXPECT_EQ(std::ranges::count(line.text, '['), 1) << line.text;
        EXPECT_LE(line.text.find("Cancel") + std::string_view("Cancel]").size(), ben::shell::kMinContextChoiceColumns)
            << line.text;
        EXPECT_NE(line.text.find("7 commands, 18 KiB"), std::string::npos);
        // Everything before the help is ASCII: only the help has the arrows and the middle dot.
        EXPECT_TRUE(
            std::ranges::all_of(
                line.text.substr(0, line.text.find("Tab/")),
                [](char byte)
                {
                    return byte >= 0x20 && byte < 0x7F;
                }));
    }
    EXPECT_NE(context_choice_line({}, 1, 200, false).text.find("1 command, 200 bytes"), std::string::npos);
    EXPECT_EQ(context_size(0), "0 bytes");
    EXPECT_EQ(context_size(1023), "1023 bytes");
    EXPECT_EQ(context_size(1024), "1 KiB");
    EXPECT_EQ(context_size(1025), "2 KiB");
}

TEST(ContextChoiceStep, WhileTheViewerIsReadNothingIsSelectedAndItSaysNothingIsSent)
{
    const ben::shell::ChoiceLine line = context_choice_line({.selected = Option::Review}, 3, 900, true);
    EXPECT_EQ(line.selected_begin, line.selected_end);
    EXPECT_NE(line.text.find("nothing is sent"), std::string::npos);
}

TEST(ContextChoiceStep, AfterReviewTheLineSaysWhatBenChangedInTheEditedTextAndKeepsTheOptionsFirst)
{
    using ben::shell::context_detail;
    EXPECT_EQ(context_detail("", false, 900, 0, 0), "") << "the original text has the counts of its commands";
    EXPECT_EQ(context_detail("", true, 900, 0, 0), "edited, 900 bytes");
    EXPECT_EQ(context_detail("", true, 2048, 2, 5), "edited; 2 secrets hidden; 5 chars removed");
    EXPECT_EQ(context_detail("", true, 2048, 1, 0), "edited; 1 secret hidden");
    EXPECT_EQ(
        context_detail("Editor failed (status 1): not used", true, 2048, 1, 1), "Editor failed (status 1): not used")
        << "a notice comes before everything";
    const ben::shell::ChoiceLine line =
        context_choice_line({.selected = Option::Cancel}, 3, 900, false, "edited, 900 bytes");
    EXPECT_TRUE(line.text.starts_with("History:  Send    Review   [Cancel]   edited, 900 bytes   Tab/"));
    EXPECT_EQ(line.text.find("3 commands"), std::string::npos);
    EXPECT_EQ(line.text.substr(line.selected_begin, line.selected_end - line.selected_begin), "[Cancel]");
}

// The one place that approves a context (D-75): checked on the sources, so that a second one,
// which would bypass the Send step, cannot be added without this test being changed with it.
TEST(ContextChoiceStep, OnlyTheSendStepMakesAnAuthorizedContextInProduction)
{
    const std::filesystem::path root = BEN_SOURCE_ROOT;
    ASSERT_TRUE(std::filesystem::exists(root / "ben-ai")) << root;
    std::map<std::string, int> making;
    std::map<std::string, int> attaching;
    const auto count = [](const std::string& text, std::string_view needle)
    {
        int found = 0;
        for (std::size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1))
        {
            ++found;
        }
        return found;
    };
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
    {
        const std::filesystem::path& path = entry.path();
        const std::string name = path.generic_string();
        if (!entry.is_regular_file() || name.contains("/tests/") ||
            (path.extension() != ".cpp" && path.extension() != ".hpp" && path.extension() != ".in"))
        {
            continue;
        }
        std::ifstream file(path);
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        if (const int found = count(text, "from_approved_text"); found > 0)
        {
            making[path.filename().string()] += found;
        }
        if (const int found = count(text, ".with_context("); found > 0)
        {
            attaching[path.filename().string()] += found;
        }
    }
    // Declared and defined in ben-ai, and called once, by the Send step.
    ASSERT_TRUE(making.contains("event_loop.cpp"));
    EXPECT_EQ(making["event_loop.cpp"], 1);
    making.erase("event_loop.cpp");
    making.erase("ai.hpp");
    making.erase("ai.cpp");
    EXPECT_TRUE(making.empty()) << "another file makes an AuthorizedContext";
    // Attached only where the request is built after Send.
    EXPECT_TRUE(attaching.contains("event_loop.cpp"));
    attaching.erase("event_loop.cpp");
    attaching.erase("ai.hpp");
    EXPECT_TRUE(attaching.empty()) << "another file attaches a context to a request";
}

// What `SessionHistory::prepare_context` hands the Send step.
ben::shell::FinishedExecution finished(std::string command, std::string output)
{
    ben::shell::FinishedExecution execution;
    execution.command = std::move(command);
    execution.working_directory = "/work";
    execution.exit_code = 1;
    execution.pipe_status = {1};
    execution.started_at = std::chrono::system_clock::now();
    execution.completed_at = execution.started_at;
    execution.output = ben::shell::FinishedExecution::Output{.text = std::move(output), .original_size = 0};
    execution.output->original_size = execution.output->text.size();
    return execution;
}

TEST(SessionHistoryContext, IsPreparedFromTheRecordedExecutionsAndReadOnly)
{
    std::expected<ben::shell::SessionHistory, std::string> opened = ben::shell::SessionHistory::open();
    ASSERT_TRUE(opened.has_value());
    ben::shell::SessionHistory& history = *opened;
    // Nothing recorded: nothing to send, and the history is still in use.
    std::optional<ben::shell::PreparedContext> none = history.prepare_context("why did make fail", "/home/x");
    ASSERT_TRUE(none.has_value());
    EXPECT_TRUE(none->text.empty());
    EXPECT_FALSE(history.stopped());

    history.execution_finished(finished("make all", "cc: error: unknown option"));
    history.execution_finished(finished("ls", "a b"));
    const std::optional<ben::shell::PreparedContext> first = history.prepare_context("why did make fail", "/home/x");
    ASSERT_TRUE(first.has_value());
    EXPECT_NE(first->text.find("make all"), std::string::npos);
    EXPECT_NE(first->text.find("unknown option"), std::string::npos);
    EXPECT_GE(first->executions, 1U);
    // The same request gives the same text, and reading changed nothing.
    const std::optional<ben::shell::PreparedContext> second = history.prepare_context("why did make fail", "/home/x");
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(first->text, second->text);
}

} // namespace
