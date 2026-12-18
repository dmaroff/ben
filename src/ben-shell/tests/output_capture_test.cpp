#include "output_capture.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using ben::shell::BoundedText;
using ben::shell::CapturedOutput;
using ben::shell::kMaxSanitizedLine;
using ben::shell::kRedactedToken;
using ben::shell::OutputSanitizer;
using ben::shell::TokenRedactor;

// A token of the session token's form, made up for the tests.
constexpr std::string_view kToken = "0123456789abcdef0123456789abcdef";

std::string sanitize_chunks(const std::vector<std::string_view>& chunks)
{
    OutputSanitizer sanitizer;
    std::string text;
    for (std::string_view chunk : chunks)
    {
        sanitizer.push(chunk, text);
    }
    sanitizer.finish(text);
    return text;
}

// The text of `input` read whole, one byte at a time, and split once at every place. Each must
// give `expected`, so no boundary between reads changes what is kept.
void expect_sanitized(std::string_view input, std::string_view expected)
{
    EXPECT_EQ(sanitize_chunks({input}), expected) << "whole";
    std::vector<std::string_view> bytes;
    for (std::size_t index = 0; index < input.size(); ++index)
    {
        bytes.push_back(input.substr(index, 1));
    }
    EXPECT_EQ(sanitize_chunks(bytes), expected) << "one byte at a time";
    for (std::size_t split = 0; split <= input.size(); ++split)
    {
        EXPECT_EQ(sanitize_chunks({input.substr(0, split), input.substr(split)}), expected) << "split at " << split;
    }
}

TEST(OutputSanitizer, PlainTextNewlinesAndTabsAreKept)
{
    expect_sanitized("one\ttwo\nthree\n", "one\ttwo\nthree\n");
    // The terminal's line ends, carriage return and line feed, are one line end.
    expect_sanitized("one\r\ntwo\r\n", "one\ntwo\n");
}

TEST(OutputSanitizer, EveryKindOfEscapeSequenceIsRemoved)
{
    // CSI: colours, cursor movement, erasing, private modes.
    expect_sanitized("\x1b[1;31mred\x1b[0m \x1b[2K\x1b[10;20Hmoved\x1b[?25l\n", "red moved\n");
    // OSC ended by BEL and by ST, such as a window title or a working directory report.
    expect_sanitized(
        "\x1b]0;title\x07"
        "a\x1b]7;file://host/dir\x1b\\b\n",
        "ab\n");
    // DCS, APC, PM and SOS, each ended by ST.
    expect_sanitized("\x1bPq#0;2;0;0;0\x1b\\a\x1b_apc\x1b\\b\x1b^pm\x1b\\c\x1bXsos\x1b\\d\n", "abcd\n");
    // Two-byte sequences and character set designations.
    expect_sanitized(
        "\x1b"
        "7a\x1b"
        "8b\x1b(Bc\x1b"
        "Md\n",
        "abcd\n");
    // CAN ends a sequence; the text after it is kept.
    expect_sanitized("\x1b[12\x18kept\n", "kept\n");
    // A BEL outside a string, and other control characters, are dropped.
    expect_sanitized(
        "a\x07"
        "b\x01"
        "c\x7f\n",
        "abc\n");
}

TEST(OutputSanitizer, AnUnfinishedSequenceAtTheEndIsDropped)
{
    EXPECT_EQ(sanitize_chunks({"text\x1b[31"}), "text");
    EXPECT_EQ(sanitize_chunks({"text\x1b]0;tit"}), "text");
}

TEST(OutputSanitizer, CarriageReturnAndBackspaceApplyWithinTheLine)
{
    // A progress bar keeps its final text.
    expect_sanitized("10%\r20%\r100%\n", "100%\n");
    // A shorter text leaves the end of the longer one, as on the screen.
    expect_sanitized("abcdef\rXY\n", "XYcdef\n");
    expect_sanitized("abc\b\bZ\n", "aZc\n");
    // Backspace stops at the start of the line.
    expect_sanitized("a\b\b\bb\n", "b\n");
    // A carriage return never reaches back into an earlier line.
    expect_sanitized("one\ntwo\rT\n", "one\nTwo\n");
}

TEST(OutputSanitizer, TextThatIsNotUtf8BecomesReplacementCharacters)
{
    expect_sanitized("caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80\n", "caf\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80\n");
    // An invalid byte, a cut-off character, an overlong form and a surrogate.
    expect_sanitized("a\xffz\n", "a\xef\xbf\xbdz\n");
    expect_sanitized("a\xe2\x82z\n", "a\xef\xbf\xbdz\n");
    expect_sanitized("a\xc0\xafz\n", "a\xef\xbf\xbd\xef\xbf\xbdz\n");
    expect_sanitized("a\xed\xa0\x80z\n", "a\xef\xbf\xbd\xef\xbf\xbd\xef\xbf\xbdz\n");
    // An escape sequence interrupts a character.
    expect_sanitized("a\xe2\x1b[0mz\n", "a\xef\xbf\xbdz\n");
    // C1 control characters, encoded in UTF-8, are dropped.
    expect_sanitized(
        "a\xc2\x9b"
        "1mz\n",
        "a1mz\n");
}

TEST(OutputSanitizer, NothingWrittenToTheAlternateScreenIsKept)
{
    for (const std::string_view mode : {"1049", "1047", "47", "1;1049"})
    {
        const std::string input = "before\n\x1b[?" + std::string(mode) + "hscreen of a full-screen program\n\x1b[?" +
                                  std::string(mode) + "lafter\n";
        OutputSanitizer sanitizer;
        std::string text;
        sanitizer.push(input, text);
        sanitizer.finish(text);
        EXPECT_EQ(text, "before\nafter\n") << mode;
        EXPECT_TRUE(sanitizer.used_alternate_screen()) << mode;
    }
    OutputSanitizer plain;
    std::string text;
    plain.push("\x1b[?25hcursor shown\n", text);
    EXPECT_FALSE(plain.used_alternate_screen());
}

TEST(OutputSanitizer, AVeryLongLineIsKeptInPiecesSoMemoryStaysBounded)
{
    OutputSanitizer sanitizer;
    std::string text;
    sanitizer.push(std::string(kMaxSanitizedLine + 10, 'x'), text);
    EXPECT_EQ(text.size(), kMaxSanitizedLine);
    sanitizer.push("\rY", text);
    sanitizer.finish(text);
    // The part already kept is not overwritten.
    EXPECT_EQ(text, std::string(kMaxSanitizedLine, 'x') + "Yxxxxxxxxx");
}

std::string redact_chunks(const std::vector<std::string_view>& chunks)
{
    TokenRedactor redactor{std::string(kToken)};
    std::string out;
    for (std::string_view chunk : chunks)
    {
        redactor.push(chunk, out);
    }
    redactor.finish(out);
    return out;
}

TEST(TokenRedactor, ATokenIsReplacedHoweverTheReadsSplitIt)
{
    const std::string input = "before " + std::string(kToken) + " after";
    const std::string expected = "before " + std::string(kRedactedToken) + " after";
    EXPECT_EQ(redact_chunks({input}), expected);
    for (std::size_t split = 0; split <= input.size(); ++split)
    {
        EXPECT_EQ(
            redact_chunks({std::string_view(input).substr(0, split), std::string_view(input).substr(split)}), expected)
            << "split at " << split;
    }
    std::vector<std::string_view> bytes;
    for (std::size_t index = 0; index < input.size(); ++index)
    {
        bytes.push_back(std::string_view(input).substr(index, 1));
    }
    EXPECT_EQ(redact_chunks(bytes), expected) << "one byte at a time";
}

TEST(TokenRedactor, UppercaseRepeatedAndOverlappingStartsAreHandled)
{
    std::string upper(kToken);
    for (char& c : upper)
    {
        c = static_cast<char>(c >= 'a' && c <= 'f' ? c - 'a' + 'A' : c);
    }
    EXPECT_EQ(redact_chunks({upper}), kRedactedToken);
    // A false start just before the token.
    EXPECT_EQ(
        redact_chunks({"0123" + std::string(kToken) + std::string(kToken)}),
        "0123" + std::string(kRedactedToken) + std::string(kRedactedToken));
    // The start of a token at the very end is not one, and is kept.
    EXPECT_EQ(redact_chunks({"x0123456789", "ab"}), "x0123456789ab");
}

TEST(BoundedText, TextWithinTheLimitIsKeptWhole)
{
    BoundedText bounded(100);
    bounded.push(std::string(60, 'a'));
    bounded.push(std::string(40, 'b'));
    const BoundedText::Result result = bounded.take();
    EXPECT_FALSE(result.truncated);
    EXPECT_EQ(result.text, std::string(60, 'a') + std::string(40, 'b'));
}

TEST(BoundedText, OverTheLimitTheFirstQuarterAndTheLastThreeQuartersAreKept)
{
    constexpr std::size_t kLimit = 64 * 1024;
    BoundedText bounded(kLimit);
    // Lines of 100 bytes, numbered, far over the limit, pushed in uneven pieces.
    std::string all;
    for (int line = 0; line < 5000; ++line)
    {
        std::string text = std::to_string(line);
        text.resize(99, '.');
        text.push_back('\n');
        all += text;
    }
    for (std::size_t at = 0; at < all.size(); at += 777)
    {
        bounded.push(std::string_view(all).substr(at, 777));
    }
    const BoundedText::Result result = bounded.take();
    EXPECT_TRUE(result.truncated);
    EXPECT_LE(result.text.size(), kLimit);
    // Cut at line boundaries: the head ends after a whole line, the tail starts with one.
    const std::size_t marker = result.text.find("[... ");
    ASSERT_NE(marker, std::string::npos);
    const std::string head = result.text.substr(0, marker);
    const std::size_t marker_end = result.text.find('\n', marker) + 1;
    const std::string tail = result.text.substr(marker_end);
    EXPECT_EQ(head, all.substr(0, head.size()));
    EXPECT_EQ(head.back(), '\n');
    EXPECT_EQ(tail, all.substr(all.size() - tail.size()));
    EXPECT_EQ(all[all.size() - tail.size() - 1], '\n');
    // About a quarter and three quarters.
    EXPECT_GT(head.size(), kLimit / 4 - 1024);
    EXPECT_LE(head.size(), kLimit / 4);
    EXPECT_GT(tail.size(), kLimit * 3 / 4 - 1024 - 64);
    // The marker counts exactly what was left out.
    const std::size_t omitted = all.size() - head.size() - tail.size();
    EXPECT_EQ(
        result.text.substr(marker, marker_end - marker), "[... " + std::to_string(omitted) + " bytes omitted ...]\n");
}

TEST(BoundedText, WithoutALineBoundaryNearbyTheCutsKeepWholeCharacters)
{
    constexpr std::size_t kLimit = 16 * 1024;
    BoundedText bounded(kLimit);
    // Three-byte characters and no line breaks.
    std::string all;
    for (int i = 0; i < 20000; ++i)
    {
        all += "\xe2\x82\xac";
    }
    bounded.push(all);
    const BoundedText::Result result = bounded.take();
    EXPECT_TRUE(result.truncated);
    EXPECT_LE(result.text.size(), kLimit);
    const std::size_t marker = result.text.find("\n[... ");
    ASSERT_NE(marker, std::string::npos);
    EXPECT_EQ(marker % 3, 0U) << "the head ends after a whole character";
    const std::size_t tail_start = result.text.find("...]\n") + 5;
    EXPECT_EQ((result.text.size() - tail_start) % 3, 0U) << "the tail starts with a whole character";
    EXPECT_EQ(static_cast<unsigned char>(result.text[tail_start]), 0xE2);
}

TEST(CapturedOutput, TheStoredTextHasNoTokenHoweverItWasSplitOrPiecedTogether)
{
    const std::string token(kToken);
    const std::vector<std::string> inputs = {
        "x " + token + "\n",
        // Pieced together on the screen by a removed sequence, or by a carriage return.
        "x " + token.substr(0, 10) + "\x1b[0m" + token.substr(10) + "\n",
        "x ...." + token.substr(4) + "\rx " + token.substr(0, 4) + "\n",
        // Inside a sequence that is not a message, which is removed.
        "x \x1b]7777;token=" + token + ";prompt\x07\n",
    };
    for (const std::string& input : inputs)
    {
        for (std::size_t piece : {std::size_t{1}, std::size_t{2}, std::size_t{7}, input.size()})
        {
            CapturedOutput output{std::string(token)};
            for (std::size_t at = 0; at < input.size(); at += piece)
            {
                output.push(std::string_view(input).substr(at, piece));
            }
            const CapturedOutput::Result result = output.finish();
            EXPECT_EQ(result.text.find(token), std::string::npos) << "pieces of " << piece;
            EXPECT_EQ(result.text.find(token.substr(0, 16)), std::string::npos) << "pieces of " << piece;
            EXPECT_EQ(result.original_size, input.size());
        }
    }
}

TEST(CapturedOutput, TheOriginalSizeCountsEveryByteAndTheLimitAppliesWhileCapturing)
{
    constexpr std::size_t kLimit = 8 * 1024;
    CapturedOutput output{std::string(kToken), kLimit};
    const std::string line = "\x1b[32m" + std::string(70, 'y') + "\x1b[0m\r\n";
    for (int i = 0; i < 10000; ++i)
    {
        output.push(line);
    }
    const CapturedOutput::Result result = output.finish();
    EXPECT_EQ(result.original_size, line.size() * 10000);
    EXPECT_TRUE(result.truncated);
    EXPECT_LE(result.text.size(), kLimit);
    EXPECT_FALSE(result.used_alternate_screen);
}

} // namespace
