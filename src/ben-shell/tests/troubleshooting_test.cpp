// The troubleshooting session and the order in which a submitted line is read (TRB-13,
// TRB-19, TRB-20, TRB-23; TEST-67), without a terminal or a provider.

#include "troubleshooting.hpp"

#include <gtest/gtest.h>

#include <string>

namespace
{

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
    EXPECT_NE(switched.text.find("Tab switches, Enter confirms, Esc cancels"), std::string::npos);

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

} // namespace
