#include "readline/message.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>

namespace
{

using ben::shell::SessionToken;
using ben::shell::readline::BashLineMessage;
using ben::shell::readline::parse_bash_line_message;
using ben::shell::readline::parse_decimal;

// Authenticates `fields` with a fresh token, then parses them.
std::optional<BashLineMessage> parse(std::string_view fields)
{
    const SessionToken token = SessionToken::generate().value();
    const auto payload = token.authenticate("token=" + std::string(token.as_hex()) + ";" + std::string(fields));
    EXPECT_TRUE(payload.has_value());
    return parse_bash_line_message(*payload);
}

TEST(BashLineMessage, ParsesRequestLineAndCursor)
{
    EXPECT_EQ(
        parse("request=1;line=6c73202d6c;point=5"), (BashLineMessage{.request = 1, .line = "ls -l", .cursor = 5}));
}

TEST(BashLineMessage, ParsesAnEmptyLine)
{
    EXPECT_EQ(parse("request=2;line=;point=0"), (BashLineMessage{.request = 2, .line = "", .cursor = 0}));
}

TEST(BashLineMessage, CursorIsAByteOffset)
{
    // "é" is two bytes, so a cursor after it is at byte 2.
    EXPECT_EQ(parse("request=3;line=c3a9;point=2"), (BashLineMessage{.request = 3, .line = "é", .cursor = 2}));
}

TEST(BashLineMessage, RejectsAMissingRequest)
{
    EXPECT_EQ(parse("line=6c73;point=0"), std::nullopt);
}

TEST(BashLineMessage, RejectsANonNumericRequest)
{
    EXPECT_EQ(parse("request=x;line=6c73;point=0"), std::nullopt);
}

TEST(BashLineMessage, RejectsAMissingCursor)
{
    EXPECT_EQ(parse("request=1;line=6c73"), std::nullopt);
}

TEST(BashLineMessage, RejectsANonNumericCursor)
{
    EXPECT_EQ(parse("request=1;line=6c73;point=x"), std::nullopt);
}

TEST(BashLineMessage, RejectsOddLengthHex)
{
    EXPECT_EQ(parse("request=1;line=6c7;point=0"), std::nullopt);
}

TEST(BashLineMessage, RejectsNonHexCharacters)
{
    EXPECT_EQ(parse("request=1;line=zz;point=0"), std::nullopt);
}

TEST(BashLineMessage, RejectsALineThatIsNotUtf8)
{
    EXPECT_EQ(parse("request=1;line=ff;point=0"), std::nullopt);
}

TEST(BashLineMessage, RejectsNumbersOutOfRangeOrWithASign)
{
    EXPECT_EQ(parse("request=18446744073709551616;line=;point=0"), std::nullopt);
    EXPECT_EQ(parse("request=-1;line=;point=0"), std::nullopt);
    EXPECT_EQ(parse("request=1;line=;point=-1"), std::nullopt);
    EXPECT_EQ(parse("request=;line=;point=0"), std::nullopt);
}

TEST(ParseDecimal, AcceptsDigitsWithAnOptionalPlus)
{
    EXPECT_EQ(parse_decimal("0"), 0u);
    EXPECT_EQ(parse_decimal("+42"), 42u);
    EXPECT_EQ(parse_decimal("18446744073709551615"), 18446744073709551615u);
    EXPECT_EQ(parse_decimal("+"), std::nullopt);
    EXPECT_EQ(parse_decimal("++1"), std::nullopt);
    EXPECT_EQ(parse_decimal(" 1"), std::nullopt);
    EXPECT_EQ(parse_decimal("1 "), std::nullopt);
}

} // namespace

namespace
{

using ben::shell::readline::parse_bash_version_message;

// Authenticates `fields` with a fresh token, then parses them as a version report.
std::optional<std::string> parse_version(std::string_view fields)
{
    const SessionToken token = SessionToken::generate().value();
    const auto payload = token.authenticate("token=" + std::string(token.as_hex()) + ";" + std::string(fields));
    EXPECT_TRUE(payload.has_value());
    return parse_bash_version_message(*payload);
}

TEST(BashVersionMessage, GivesTheReportedVersion)
{
    EXPECT_EQ(parse_version("version=5.2.21(1)-release"), std::optional<std::string>("5.2.21(1)-release"));
}

TEST(BashVersionMessage, RejectsOtherMessagesAndAnEmptyVersion)
{
    for (const char* fields : {"version=", "version", "prompt", "start", "versions=5.2", "request=1;line=;point=0"})
    {
        EXPECT_EQ(parse_version(fields), std::nullopt) << fields;
    }
}

TEST(BashVersionMessage, LeavesCheckingTheValueToTheFingerprint)
{
    // The parser only takes the value apart; `MachineFingerprint` decides what it may hold.
    EXPECT_EQ(parse_version("version=5.2;x"), std::optional<std::string>("5.2;x"));
}

} // namespace
