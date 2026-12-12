#include "ben/ai.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <string>
#include <type_traits>
#include <variant>
#include <vector>

namespace
{

using ben::ai::ChatRequest;
using ben::ai::CommandChoice;
using ben::ai::LocalStandIn;
using ben::ai::Provider;
using ben::ai::ProviderError;
using ben::ai::Reply;
using ben::ai::ReplySource;
using ben::ai::Turn;
namespace reply_source = ben::ai::reply_source;
using namespace std::chrono_literals;

// A request is made only from the user's text: there is nothing else to fill in.
static_assert(!std::is_default_constructible_v<ChatRequest>);
static_assert(!std::is_convertible_v<std::string, ChatRequest>);
// `Provider` is an interface: it cannot be made, copied or moved through a reference to it.
static_assert(std::is_abstract_v<Provider>);
static_assert(!std::is_copy_constructible_v<Provider>);
static_assert(std::has_virtual_destructor_v<Provider>);
// An earlier turn is a question and a reply, and nothing more: a field added to it, such as
// one for shell context, changes its size and stops the build until it is reviewed
// (CONV-6, CONV-7).
static_assert(sizeof(Turn) == 2 * sizeof(std::string) + sizeof(std::vector<CommandChoice>));

// A turn whose question and reply take `chars` characters together, all ASCII.
Turn turn_of(std::size_t chars, char fill = 'q')
{
    return Turn{
        .question = std::string(chars / 2, fill), .explanation = std::string(chars - chars / 2, 'a'), .choices = {}};
}

TEST(ChatRequest, KeepsTheMessageExactlyAsGiven)
{
    const std::string messages[] = {"", "  spaced  ", "two\nlines", std::string("nul\0byte", 8), "\xC3\xA9"};
    for (const std::string& message : messages)
    {
        EXPECT_EQ(ChatRequest(message).message(), message);
    }
    EXPECT_EQ(ChatRequest("a"), ChatRequest("a"));
    EXPECT_NE(ChatRequest("a"), ChatRequest("b"));
}

TEST(Turn, ItsReplyIsTheExplanationThenEachCommandNumbered)
{
    EXPECT_EQ(ben::ai::reply_text(Turn{.question = "q", .explanation = "Only words.", .choices = {}}), "Only words.");
    const Turn turn{
        .question = "how do I list files?",
        .explanation = "Use ls.",
        .choices =
            {{.label = "List files", .command = "ls"}, {.label = "Include hidden ones", .command = "ls -la | less"}},
    };
    EXPECT_EQ(
        ben::ai::reply_text(turn),
        "Use ls.\n\nCommands offered:\n1. List files\n   ls\n2. Include hidden ones\n   ls -la | less");
    EXPECT_EQ(
        ben::ai::reply_text(Turn{.question = "q", .explanation = "", .choices = {{.label = "Show", .command = "pwd"}}}),
        "Commands offered:\n1. Show\n   pwd");
}

TEST(Turn, IsCountedInCharactersOfTheQuestionAndTheReplyAsSent)
{
    EXPECT_EQ(ben::ai::turn_chars(Turn{.question = "ab", .explanation = "cde", .choices = {}}), 5U);
    // Two-, three- and four-byte characters count one each.
    EXPECT_EQ(ben::ai::turn_chars(Turn{.question = "\u00e9\u20ac", .explanation = "\U0001F600", .choices = {}}), 3U);
    // The numbered list counts as it is sent.
    const Turn turn{.question = "", .explanation = "", .choices = {{.label = "L", .command = "c"}}};
    EXPECT_EQ(ben::ai::turn_chars(turn), ben::ai::reply_text(turn).size());
}

TEST(Turn, TheMostRecentWholeTurnsWithinTheBudgetAreKept)
{
    const std::vector<Turn> turns = {turn_of(30, '1'), turn_of(30, '2'), turn_of(30, '3')};
    EXPECT_EQ(ben::ai::recent_turns(turns, 90), turns) << "exactly the budget";
    EXPECT_EQ(ben::ai::recent_turns(turns, 89), (std::vector<Turn>{turns[1], turns[2]})) << "the oldest goes whole";
    EXPECT_EQ(ben::ai::recent_turns(turns, 60), (std::vector<Turn>{turns[1], turns[2]}));
    EXPECT_EQ(ben::ai::recent_turns(turns, 59), std::vector<Turn>{turns[2]});
    EXPECT_EQ(ben::ai::recent_turns(turns, 29), std::vector<Turn>{}) << "the newest is never cut";
    EXPECT_EQ(ben::ai::recent_turns({}, 10), std::vector<Turn>{});

    // An older turn that would fit is not kept past a newer one that does not: the history
    // has no gaps.
    const std::vector<Turn> uneven = {turn_of(10, '1'), turn_of(80, '2'), turn_of(10, '3')};
    EXPECT_EQ(ben::ai::recent_turns(uneven, 50), std::vector<Turn>{uneven[2]});
    EXPECT_EQ(ben::ai::kMaxHistoryChars, 50'000U);
}

TEST(ChatRequest, CarriesTheEarlierTurnsWithinTheBudgetAndAlwaysTheQuestion)
{
    EXPECT_TRUE(ChatRequest("q").history().empty());
    std::vector<Turn> turns;
    for (char fill = '1'; fill <= '6'; ++fill)
    {
        turns.push_back(turn_of(10'000, fill));
    }
    const ChatRequest request("now?", turns);
    EXPECT_EQ(request.message(), "now?");
    EXPECT_EQ(request.history(), (std::vector<Turn>(turns.begin() + 1, turns.end()))) << "the oldest turn goes";

    // A turn too long to send leaves only the question.
    const ChatRequest alone(std::string(60'000, 'x'), {turn_of(50'001)});
    EXPECT_TRUE(alone.history().empty());
    EXPECT_EQ(alone.message().size(), 60'000U) << "the question is never cut or dropped";
    EXPECT_NE(ChatRequest("a"), ChatRequest("a", {turn_of(4)}));
}

TEST(ReplySource, IsTheLocalStandInUnlessSaidOtherwise)
{
    EXPECT_TRUE(std::holds_alternative<reply_source::LocalStandIn>(ReplySource{}));
    EXPECT_EQ(ReplySource(reply_source::Anthropic{.model = "m"}), ReplySource(reply_source::Anthropic{.model = "m"}));
    EXPECT_NE(ReplySource(reply_source::Anthropic{.model = "m"}), ReplySource(reply_source::Anthropic{.model = "n"}));
    EXPECT_NE(ReplySource(reply_source::Anthropic{.model = "m"}), ReplySource{});
}

TEST(Reply, ComparesEveryField)
{
    const Reply reply{.source = {}, .text = "t", .choices = {{.label = "l", .command = "c"}}};
    Reply other = reply;
    EXPECT_EQ(reply, other);
    other.choices[0].command = "d";
    EXPECT_NE(reply, other);
    other = reply;
    other.text = "u";
    EXPECT_NE(reply, other);
    other = reply;
    other.source = reply_source::Anthropic{.model = "m"};
    EXPECT_NE(reply, other);
    EXPECT_EQ(ben::ai::kMaxChoices, 3U);
    EXPECT_EQ(ProviderError{.message = "x"}, ProviderError{.message = "x"});
}

TEST(LocalStandIn, RepeatsTheQuestionWithTwoFixedChoices)
{
    const LocalStandIn stand_in(0ms);
    EXPECT_EQ(stand_in.source(), ReplySource(reply_source::LocalStandIn{}));
    const ben::ai::ReplyResult reply = stand_in.reply(ChatRequest("where am I?"));
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(
        *reply, (Reply{
                    .source = reply_source::LocalStandIn{},
                    .text = "You asked: where am I?",
                    .choices =
                        {
                            CommandChoice{.label = "Show the current directory", .command = "pwd"},
                            CommandChoice{.label = "List files, including hidden ones", .command = "ls -la"},
                        },
                }));
}

TEST(LocalStandIn, SaysHowManyEarlierQuestionsItWasSent)
{
    const LocalStandIn stand_in(0ms);
    const ben::ai::ReplyResult reply = stand_in.reply(ChatRequest("and now?", {turn_of(4), turn_of(4)}));
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->text, "You asked: and now?\nEarlier questions in this conversation: 2");
}

TEST(LocalStandIn, WaitsBeforeAnswering)
{
    EXPECT_EQ(LocalStandIn().delay, std::chrono::milliseconds(1s));
    const LocalStandIn stand_in(50ms);
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(stand_in.reply(ChatRequest("x")).has_value());
    EXPECT_GE(std::chrono::steady_clock::now() - start, 50ms);
}

} // namespace
