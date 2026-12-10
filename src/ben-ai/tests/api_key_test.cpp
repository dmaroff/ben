#include "ben/ai.hpp"

#include <gtest/gtest.h>

#include <format>
#include <optional>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>

namespace
{

using ben::ai::ApiKey;
using ben::ai::is_valid_model_id;

// A key is made only through `ApiKey::create`: the constructor is private, and a key
// cannot be formatted, so it cannot be shown by accident.
static_assert(!std::is_constructible_v<ApiKey, std::string>);
static_assert(!std::is_constructible_v<ApiKey, const char*>);
static_assert(!std::is_default_constructible_v<ApiKey>);
static_assert(!std::formattable<ApiKey, char>);

std::string printed(const ApiKey& key)
{
    std::ostringstream stream;
    stream << key;
    return stream.str();
}

TEST(ApiKey, KeepsTheKeyExactlyAsGiven)
{
    for (const char* text : {"sk-ant-x", " sk-ant-x ", "x"})
    {
        const std::optional<ApiKey> key = ApiKey::create(text);
        ASSERT_TRUE(key.has_value()) << text;
        EXPECT_EQ(key->secret(), text);
    }
}

// An empty or blank key is no key.
TEST(ApiKey, RefusesEmptyAndWhitespaceOnlyText)
{
    // Every Unicode White_Space character, alone, and some together.
    const char* blanks[] = {
        "",
        "  ",
        "\t",
        "\n",
        "\v",
        "\f",
        "\r",
        " ",
        "\xC2\x85",
        "\xC2\xA0",
        "\xE1\x9A\x80",
        "\xE2\x80\x80",
        "\xE2\x80\x8A",
        "\xE2\x80\xA8",
        "\xE2\x80\xA9",
        "\xE2\x80\xAF",
        "\xE2\x81\x9F",
        "\xE3\x80\x80",
        " \t\r\n\xE3\x80\x80 ",
    };
    for (const char* blank : blanks)
    {
        EXPECT_FALSE(ApiKey::create(blank).has_value()) << testing::PrintToString(std::string(blank));
    }
}

TEST(ApiKey, CharactersThatOnlyLookBlankAreKept)
{
    // Not White_Space in Unicode, so `trim` keeps them: a zero-width space,
    // U+200B, a zero-width no-break space, U+FEFF, and U+180E, which stopped being
    // whitespace in Unicode 6.3.
    for (const char* text : {"\xE2\x80\x8B", "\xEF\xBB\xBF", "\xE1\xA0\x8E", " \xE2\x80\x8B "})
    {
        EXPECT_TRUE(ApiKey::create(text).has_value()) << testing::PrintToString(std::string(text));
    }
}

// Text that is not valid UTF-8 is no key.
TEST(ApiKey, RefusesInvalidUtf8)
{
    const char* invalid[] = {
        "\xFF",             // Never valid.
        "sk-ant-\x80",      // A lone continuation byte.
        "sk-ant-\xC3",      // Cut off.
        "\xC0\xAF",         // An overlong "/".
        "\xE0\x80\xAF",     // An overlong "/" in three bytes.
        "\xED\xA0\x80",     // A surrogate, U+D800.
        "\xF4\x90\x80\x80", // Above U+10FFFF.
        "\xF5\x80\x80\x80", // A lead byte that is never valid.
        " \xC2",            // Blank apart from an invalid byte.
        "sk-ant-\xE9t\xE9", // Latin-1, not UTF-8.
    };
    for (const char* text : invalid)
    {
        EXPECT_FALSE(ApiKey::create(text).has_value()) << testing::PrintToString(std::string(text));
    }
    // The boundaries of each range are still accepted.
    for (const char* text : {"\xC2\x80", "\xDF\xBF", "\xE0\xA0\x80", "\xED\x9F\xBF", "\xEE\x80\x80", "\xEF\xBF\xBF",
                             "\xF0\x90\x80\x80", "\xF4\x8F\xBF\xBF"})
    {
        EXPECT_TRUE(ApiKey::create(text).has_value()) << testing::PrintToString(std::string(text));
    }
}

// Printed, a key is `ApiKey(hidden)`.
TEST(ApiKey, ThePrintedFormHidesTheKey)
{
    const ApiKey key = ApiKey::create("sk-ant-dummy-a7K2").value();
    EXPECT_EQ(printed(key), "ApiKey(hidden)");
    // What GoogleTest shows when an assertion on a key fails.
    EXPECT_EQ(testing::PrintToString(key), "ApiKey(hidden)");
    EXPECT_EQ(testing::PrintToString(std::optional<ApiKey>(key)), "(ApiKey(hidden))");
}

TEST(ApiKey, CopiesAreEqualAndMovingLeavesTheSourceUnchanged)
{
    std::optional<ApiKey> original = ApiKey::create("sk-ant-x");
    const ApiKey copy = *original;
    EXPECT_EQ(copy, *original);
    EXPECT_NE(copy, ApiKey::create("sk-ant-y").value());

    // There is no move constructor, so this copies: the source is never left empty.
    const ApiKey moved = std::move(*original);
    EXPECT_EQ(moved.secret(), "sk-ant-x");
    EXPECT_EQ(original->secret(), "sk-ant-x"); // NOLINT(bugprone-use-after-move): checking the source.
}

TEST(Text, TrimRemovesUnicodeWhitespaceFromBothEnds)
{
    EXPECT_EQ(ben::ai::trim("  claude-haiku-5-5\n"), "claude-haiku-5-5");
    // U+3000 ideographic space and U+00A0 no-break space are whitespace too.
    EXPECT_EQ(ben::ai::trim("\xE3\x80\x80"
                            "a b\xC2\xA0\t"),
              "a b");
    EXPECT_EQ(ben::ai::trim(" \t\r\n"), "");
    EXPECT_EQ(ben::ai::trim(""), "");
    // A zero-width space, U+200B, is not whitespace.
    EXPECT_EQ(ben::ai::trim("\xE2\x80\x8B"
                            "a "),
              "\xE2\x80\x8B"
              "a");
    // A lone continuation byte that ends like part of a space is left alone.
    EXPECT_EQ(ben::ai::trim("a\x80"), "a\x80");
}

TEST(Text, Utf8ValidationRefusesSurrogatesOverlongFormsAndInvalidBytes)
{
    EXPECT_TRUE(ben::ai::is_valid_utf8(""));
    EXPECT_TRUE(ben::ai::is_valid_utf8("caf\xC3\xA9 \xF0\x9F\x98\x80"));
    EXPECT_FALSE(ben::ai::is_valid_utf8("\xED\xA0\x80"));
    EXPECT_FALSE(ben::ai::is_valid_utf8("\xC0\xAF"));
    EXPECT_FALSE(ben::ai::is_valid_utf8("\xFF"));
}

TEST(ModelId, AcceptsLettersDigitsDashesDotsAndUnderscores)
{
    for (const char* id : {"claude-haiku-5-5", "claude-opus-5-5", "model_1.2", "A", "9", "-", "._-"})
    {
        EXPECT_TRUE(is_valid_model_id(id)) << id;
    }
}

TEST(ModelId, RefusesAnythingElse)
{
    // Includes an escape sequence, which would be shown in Chat's title.
    for (const char* id : {"", " ", "claude haiku", " claude", "claude\n", "x\x1b[2J", "a/b", "a:b", "a+b",
                           "caf\xC3\xA9", "\xEF\xBC\xA1", "\xFF"})
    {
        EXPECT_FALSE(is_valid_model_id(id)) << testing::PrintToString(std::string(id));
    }
}

} // namespace
