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

namespace
{

using ben::shell::readline::EditingMode;
using ben::shell::readline::parse_placement_message;
using ben::shell::readline::PlacementMessage;
using ben::shell::readline::PlacementResult;

// Authenticates `fields` with a fresh token, then parses them as a placement reply.
std::optional<PlacementMessage> parse_placement(std::string_view fields)
{
    const SessionToken token = SessionToken::generate().value();
    const auto payload = token.authenticate("token=" + std::string(token.as_hex()) + ";" + std::string(fields));
    EXPECT_TRUE(payload.has_value());
    return parse_placement_message(*payload);
}

TEST(PlacementMessage, ParsesEveryOutcomeAndBothModes)
{
    EXPECT_EQ(
        parse_placement("placement;request=4;outcome=placed;mode=emacs;line=6c73202d6c;point=5"),
        (PlacementMessage{
            .request = 4,
            .result = PlacementResult::Placed,
            .mode = EditingMode::Emacs,
            .line = "ls -l",
            .cursor = 5}));
    EXPECT_EQ(
        parse_placement("placement;request=5;outcome=changed;mode=vi;line=6c73;point=1"),
        (PlacementMessage{
            .request = 5, .result = PlacementResult::Changed, .mode = EditingMode::Vi, .line = "ls", .cursor = 1}));
    const std::pair<std::string_view, PlacementResult> outcomes[] = {
        {"placed", PlacementResult::Placed},   {"used", PlacementResult::Used},
        {"invalid", PlacementResult::Invalid}, {"expired", PlacementResult::Expired},
        {"typing", PlacementResult::Typing},   {"changed", PlacementResult::Changed},
    };
    for (const auto& [text, result] : outcomes)
    {
        const std::optional<PlacementMessage> message =
            parse_placement("placement;request=1;outcome=" + std::string(text) + ";mode=emacs;line=;point=0");
        ASSERT_TRUE(message.has_value()) << text;
        EXPECT_EQ(message->result, result) << text;
    }
}

TEST(PlacementMessage, KeepsALineThatIsNotUtf8)
{
    // Whatever bash's line held: the reply still ends the request.
    const std::optional<PlacementMessage> message =
        parse_placement("placement;request=1;outcome=changed;mode=emacs;line=ff61;point=2");
    ASSERT_TRUE(message.has_value());
    EXPECT_EQ(
        message->line, "\xff"
                       "a");
}

TEST(PlacementMessage, RejectsMalformedFields)
{
    for (const std::string_view fields : {
             "request=1;outcome=placed;mode=emacs;line=;point=0",
             "placement;outcome=placed;mode=emacs;line=;point=0",
             "placement;request=x;outcome=placed;mode=emacs;line=;point=0",
             "placement;request=1;outcome=done;mode=emacs;line=;point=0",
             "placement;request=1;outcome=placed;mode=vim;line=;point=0",
             "placement;request=1;outcome=placed;mode=emacs;line=616;point=0",
             "placement;request=1;outcome=placed;mode=emacs;line=;point=",
             "placement;request=1;outcome=placed;mode=emacs;line=;point=0;extra=1",
             "placement;request=1;mode=emacs;outcome=placed;line=;point=0",
             "request=1;line=6c73;point=2",
         })
    {
        EXPECT_EQ(parse_placement(fields), std::nullopt) << fields;
    }
}

TEST(PlacementMessage, ALineMessageIsNotAPlacementAndAPlacementIsNotALine)
{
    EXPECT_EQ(parse_placement("request=1;line=6c73;point=2"), std::nullopt);
    EXPECT_EQ(parse("placement;request=1;outcome=placed;mode=emacs;line=6c73;point=2"), std::nullopt);
}

} // namespace
