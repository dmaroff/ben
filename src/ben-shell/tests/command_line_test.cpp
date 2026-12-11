#include "ben/shell/command_line.hpp"

#include <gtest/gtest.h>

#include <format>
#include <string>
#include <string_view>
#include <type_traits>

namespace
{

using namespace ben::shell;
using namespace ben::shell::command_line_error;

// A CommandLine cannot be built except by validating.
static_assert(!std::is_constructible_v<CommandLine, std::string>);
static_assert(!std::is_constructible_v<CommandLine, std::string_view>);
static_assert(!std::is_constructible_v<CommandLine, const char*>);
static_assert(!std::is_default_constructible_v<CommandLine>);

// `character` as UTF-8.
std::string utf8(char32_t character)
{
    std::string text;
    if (character < 0x80)
    {
        text += static_cast<char>(character);
    }
    else if (character < 0x800)
    {
        text += static_cast<char>(0xC0 | (character >> 6));
        text += static_cast<char>(0x80 | (character & 0x3F));
    }
    else if (character < 0x10000)
    {
        text += static_cast<char>(0xE0 | (character >> 12));
        text += static_cast<char>(0x80 | ((character >> 6) & 0x3F));
        text += static_cast<char>(0x80 | (character & 0x3F));
    }
    else
    {
        text += static_cast<char>(0xF0 | (character >> 18));
        text += static_cast<char>(0x80 | ((character >> 12) & 0x3F));
        text += static_cast<char>(0x80 | ((character >> 6) & 0x3F));
        text += static_cast<char>(0x80 | (character & 0x3F));
    }
    return text;
}

std::string repeat(std::string_view text, std::size_t count)
{
    std::string result;
    for (std::size_t index = 0; index < count; ++index)
    {
        result += text;
    }
    return result;
}

CommandLine accepted(std::string_view text)
{
    auto line = CommandLine::create(text);
    if (!line)
    {
        ADD_FAILURE() << "\"" << text << "\" was rejected: " << to_string(line.error());
        return CommandLine::create("failed").value();
    }
    return *line;
}

CommandLineError rejected(std::string_view text)
{
    auto line = CommandLine::create(text);
    if (line)
    {
        ADD_FAILURE() << "\"" << text << "\" was accepted";
        return Empty{};
    }
    return line.error();
}

// Valid input.

TEST(CommandLine, AcceptsAPlainCommand)
{
    EXPECT_EQ(accepted("ls -la").text(), "ls -la");
}

TEST(CommandLine, AcceptsCompoundCommands)
{
    accepted("grep -r TODO . | sort | uniq -c && echo done || echo failed; cd -");
    accepted("find . -name '*.rs' -exec wc -l {} + > counts.txt 2>&1 &");
}

TEST(CommandLine, AcceptsQuotingAndSubstitution)
{
    accepted(R"cmd(echo "$(date +%F)" 'single quotes' `uname` \$HOME)cmd");
}

TEST(CommandLine, KeepsTheTextExactlyAsGiven)
{
    const std::string text = "  echo  spaced   out  ";
    EXPECT_EQ(accepted(text).text(), text);
}

TEST(CommandLine, AcceptsInternationalText)
{
    const std::string commands[] = {
        "cp 'R" + utf8(0xE9) + "sum" + utf8(0xE9) + ".pdf' ~/" + utf8(0x0414) + utf8(0x043E) + utf8(0x043A) + "/",
        "ls " + utf8(0x6587) + utf8(0x4EF6) + "/" + utf8(0x30D5) + utf8(0x30A1) + "/" + utf8(0xD30C) + utf8(0xC77C),
        "cat " + utf8(0x0645) + utf8(0x0644) + utf8(0x0641) + ".txt",
        "cat " + utf8(0x05E7) + utf8(0x05D5) + utf8(0x05D1) + utf8(0x05E5) + ".txt",
        "echo " + utf8(0x0928) + utf8(0x092E) + utf8(0x0938) + utf8(0x094D) + utf8(0x0924) + utf8(0x0947),
        // Persian, with a zero-width non-joiner (U+200C).
        "touch " + utf8(0x0645) + utf8(0x06CC) + utf8(0x200C) + utf8(0x062E) + utf8(0x0648) + ".txt",
        // A family emoji joined with zero-width joiners (U+200D).
        "echo " + utf8(0x1F468) + utf8(0x200D) + utf8(0x1F469) + utf8(0x200D) + utf8(0x1F467),
        // "e" followed by a combining acute accent.
        "echo cafe" + utf8(0x0301),
        // A private-use character, as used by icon fonts.
        "ls " + utf8(0xE0B0),
    };
    for (const std::string& command : commands)
    {
        accepted(command);
    }
}

TEST(CommandLine, AcceptsUnicodeSpacesInsideACommand)
{
    accepted("echo a" + utf8(0x00A0) + "b");
    accepted("echo a" + utf8(0x3000) + "b");
}

TEST(CommandLine, AcceptsTheNeighboursOfProhibitedRanges)
{
    for (char32_t character :
         {0x0020, 0x007E, 0x00A0, 0x061B, 0x061D, 0x200D, 0x2010, 0x2027, 0x202F, 0x2065, 0x206A, 0xFEFE, 0xFF01})
    {
        accepted("echo a" + utf8(character) + "b");
    }
}

// Empty and whitespace-only input.

TEST(CommandLine, RejectsEmptyText)
{
    EXPECT_EQ(rejected(""), CommandLineError{Empty{}});
}

TEST(CommandLine, RejectsWhitespaceOnlyText)
{
    for (const std::string& text :
         {std::string(" "), std::string("    "), utf8(0x00A0), utf8(0x3000), " " + utf8(0x2003) + " "})
    {
        EXPECT_EQ(rejected(text), CommandLineError{WhitespaceOnly{}}) << text;
    }
}

TEST(CommandLine, WhitespaceMadeOfControlCharactersIsReportedAsProhibited)
{
    EXPECT_EQ(rejected(" \t "), CommandLineError(ProhibitedCharacter{.character = '\t', .offset = 1}));
}

// Prohibited characters.

TEST(CommandLine, RejectsEveryProhibitedRangeAtItsBoundaries)
{
    for (char32_t character : {0x0000, 0x0001, 0x0009, 0x000A, 0x000D, 0x001B, 0x001F, 0x007F, 0x0080, 0x0085, 0x009B,
                               0x009F, 0x061C, 0x200E, 0x200F, 0x202A, 0x202E, 0x2066, 0x2069, 0x2028, 0x2029, 0xFEFF})
    {
        EXPECT_EQ(
            rejected("echo a" + utf8(character) + "b"),
            CommandLineError(ProhibitedCharacter{.character = character, .offset = 6}))
            << std::format("U+{:04X}", static_cast<std::uint32_t>(character));
    }
}

TEST(CommandLine, RejectsATrailingNewlineInsteadOfRemovingIt)
{
    EXPECT_EQ(rejected("ls\n"), CommandLineError(ProhibitedCharacter{.character = '\n', .offset = 2}));
}

TEST(CommandLine, RejectsTerminalEscapeSequences)
{
    EXPECT_EQ(rejected("echo \x1b[31mred"), CommandLineError(ProhibitedCharacter{.character = 0x1B, .offset = 5}));
}

TEST(CommandLine, RejectsTextReorderedByBidirectionalOverrides)
{
    // Displays as "rm -rf ~/tmp.png", but bash receives a different argument.
    const std::string disguised = "rm -rf ~/tmp" + utf8(0x202E) + "gnp." + utf8(0x202C);
    EXPECT_EQ(rejected(disguised), CommandLineError(ProhibitedCharacter{.character = 0x202E, .offset = 12}));
}

TEST(CommandLine, ReportsTheFirstProhibitedCharacterByByteOffset)
{
    // "é" is two bytes, so the newline is at byte 2, although it is the second character.
    EXPECT_EQ(rejected(utf8(0xE9) + "\n\r"), CommandLineError(ProhibitedCharacter{.character = '\n', .offset = 2}));
}

// Length.

TEST(CommandLine, AcceptsTextAtTheByteLimit)
{
    accepted(std::string(kMaxCommandLineBytes, 'a'));
}

TEST(CommandLine, RejectsTextOneByteOverTheLimit)
{
    EXPECT_EQ(
        rejected(std::string(kMaxCommandLineBytes + 1, 'a')),
        CommandLineError(TooLong{.length = kMaxCommandLineBytes + 1, .maximum = kMaxCommandLineBytes}));
}

TEST(CommandLine, CountsTheLimitInBytesNotCharacters)
{
    // "é" is two bytes and "😀" is four, so both fill the limit exactly.
    accepted(repeat(utf8(0xE9), kMaxCommandLineBytes / 2));
    accepted(repeat(utf8(0x1F600), kMaxCommandLineBytes / 4));

    // 2049 characters, but 4098 bytes.
    const std::string text = repeat(utf8(0xE9), kMaxCommandLineBytes / 2 + 1);
    EXPECT_EQ(rejected(text), CommandLineError(TooLong{.length = 4098, .maximum = kMaxCommandLineBytes}));
}

// Error messages.

TEST(CommandLine, ErrorMessagesNameTheRule)
{
    EXPECT_EQ(to_string(Empty{}), "the command is empty");
    EXPECT_EQ(to_string(WhitespaceOnly{}), "the command contains only whitespace");
    EXPECT_EQ(
        to_string(TooLong{.length = 5000, .maximum = 4096}),
        "the command is 5000 bytes long, more than the maximum of 4096 bytes");
    EXPECT_EQ(
        to_string(ProhibitedCharacter{.character = '\n', .offset = 3}),
        "the command contains the prohibited character U+000A at byte 3");
}

// Bytes that are not UTF-8 are rejected at the first bad byte.

TEST(CommandLine, RejectsInvalidUtf8AtItsFirstByte)
{
    const std::pair<std::string, std::size_t> cases[] = {
        {"echo \x80", 5},             // A lone continuation byte.
        {"echo \xC3", 5},             // Cut off.
        {"echo \xC0\xAF", 5},         // An overlong "/".
        {"echo \xED\xA0\x80", 5},     // A surrogate, U+D800.
        {"echo \xF4\x90\x80\x80", 5}, // Above U+10FFFF.
        {"echo \xFF", 5},
        {"\xE9t\xE9", 0}, // Latin-1, not UTF-8.
    };
    for (const auto& [text, offset] : cases)
    {
        EXPECT_EQ(rejected(text), CommandLineError(InvalidUtf8{.offset = offset})) << offset;
    }
    EXPECT_EQ(to_string(InvalidUtf8{.offset = 5}), "the command is not valid UTF-8 at byte 5");
}

TEST(CommandLine, ReportsWhicheverComesFirstOfAProhibitedCharacterAndInvalidUtf8)
{
    EXPECT_EQ(rejected("a\nb\xFF"), CommandLineError(ProhibitedCharacter{.character = '\n', .offset = 1}));
    EXPECT_EQ(rejected("a\xFF\nb"), CommandLineError(InvalidUtf8{.offset = 1}));
    // Length is checked before content.
    EXPECT_EQ(
        rejected(std::string(kMaxCommandLineBytes, 'a') + "\xFF"),
        CommandLineError(TooLong{.length = kMaxCommandLineBytes + 1, .maximum = kMaxCommandLineBytes}));
}

} // namespace
