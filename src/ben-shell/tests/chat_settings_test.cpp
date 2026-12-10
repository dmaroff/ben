#include "ben/shell/chat_settings.hpp"

#include <gtest/gtest.h>

#include <sstream>
#include <string>
#include <type_traits>

namespace
{

using ben::ai::ApiKey;
using ben::shell::ChatProvider;
using ben::shell::ChatSettings;

// Settings always hold a key: there is no default.
static_assert(!std::is_default_constructible_v<ChatSettings>);

template <typename T> std::string printed(const T& value)
{
    std::ostringstream stream;
    stream << value;
    return stream.str();
}

ChatSettings settings(ChatProvider provider)
{
    return ChatSettings{
        .provider = provider,
        .model = "claude-haiku-5-5",
        .api_key = ApiKey::create("sk-ant-from-the-store").value(),
    };
}

TEST(ChatSettings, HoldsWhatItWasGiven)
{
    const ChatSettings local = settings(ChatProvider::Local);
    EXPECT_EQ(local.provider, ChatProvider::Local);
    EXPECT_EQ(local.model, "claude-haiku-5-5");
    EXPECT_EQ(local.api_key.secret(), "sk-ant-from-the-store");
}

// The printed form never shows the key.
TEST(ChatSettings, ThePrintedFormHidesTheKey)
{
    EXPECT_EQ(printed(ChatProvider::Anthropic), "Anthropic");
    EXPECT_EQ(printed(ChatProvider::Local), "Local");
    const std::string expected =
        "ChatSettings { provider: Anthropic, model: \"claude-haiku-5-5\", api_key: ApiKey(hidden) }";
    EXPECT_EQ(printed(settings(ChatProvider::Anthropic)), expected);
    // What GoogleTest shows when an assertion on settings fails.
    EXPECT_EQ(testing::PrintToString(settings(ChatProvider::Anthropic)), expected);
}

} // namespace
