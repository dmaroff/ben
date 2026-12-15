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
namespace reply_source = ben::ai::reply_source;
using namespace std::chrono_literals;

// A request is made only from the user's text: there is nothing else to fill in.
static_assert(!std::is_default_constructible_v<ChatRequest>);
static_assert(!std::is_convertible_v<std::string, ChatRequest>);
// `Provider` is an interface: it cannot be made, copied or moved through a reference to it.
static_assert(std::is_abstract_v<Provider>);
static_assert(!std::is_copy_constructible_v<Provider>);
static_assert(std::has_virtual_destructor_v<Provider>);
// A request is the question and nothing more: a field added to it, such as one for shell
// context, changes its size and stops the build until it is reviewed.
static_assert(sizeof(ChatRequest) == sizeof(std::string));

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

TEST(LocalStandIn, WaitsBeforeAnswering)
{
    EXPECT_EQ(LocalStandIn().delay, std::chrono::milliseconds(1s));
    const LocalStandIn stand_in(50ms);
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(stand_in.reply(ChatRequest("x")).has_value());
    EXPECT_GE(std::chrono::steady_clock::now() - start, 50ms);
}

} // namespace
