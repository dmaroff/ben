#include "request_line.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace
{

using namespace ben::shell;
using namespace std::string_literals;

// `count` copies of `character`.
std::string repeated(std::string_view character, std::size_t count)
{
    std::string text;
    for (std::size_t index = 0; index < count; ++index)
    {
        text += character;
    }
    return text;
}

TEST(RequestLine, AnyTextOfAtMost2000CharactersIsSentAsItIs)
{
    for (const std::string& line :
         {"list files by date"s, "ls -la | grep -i '\\.txt$'"s, "  leading and trailing spaces  "s,
          "fichiers modifiés aujourd'hui"s, "列出文件"s, "x"s, repeated("a", kMaxRequestCharacters),
          // Characters, not bytes: 2,000 four-byte characters are 8,000 bytes.
          repeated("\xF0\x9F\x93\x81", kMaxRequestCharacters)})
    {
        EXPECT_TRUE(check_request_line(line).has_value()) << line;
    }
}

TEST(RequestLine, ABlankLineIsRefused)
{
    for (const std::string& line : {""s, " "s, "   "s, "\xE3\x80\x80"s, "\xC2\xA0 "s})
    {
        EXPECT_EQ(check_request_line(line), std::unexpected(RequestLineError::Blank)) << line;
    }
}

TEST(RequestLine, MoreThan2000CharactersAreRefused)
{
    EXPECT_EQ(check_request_line(repeated("a", kMaxRequestCharacters + 1)), std::unexpected(RequestLineError::TooLong));
    EXPECT_EQ(
        check_request_line(repeated("\xCE\xB2", kMaxRequestCharacters + 1)),
        std::unexpected(RequestLineError::TooLong));
}

TEST(RequestLine, TextThatIsNotUtf8IsRefused)
{
    for (const std::string& line :
         {"\xFF"s, "ls \xC3"s, "\xC0\xAF"s, "\xED\xA0\x80"s, "\xF4\x90\x80\x80"s,
          // Reported as not UTF-8 even when also too long.
          repeated("a", kMaxRequestCharacters + 1) + "\xFF"})
    {
        EXPECT_EQ(check_request_line(line), std::unexpected(RequestLineError::InvalidUtf8))
            << ::testing::PrintToString(line);
    }
}

TEST(RequestLine, ControlAndFormattingCharactersAreRefused)
{
    for (const std::string& line :
         {"ls\tfoo"s, "ls\x1b[2J"s, "ls\rrm"s, "ls\nrm"s, "a\0b"s, "a\x7f"s, "a\xC2\x9B"s,
          "a\xE2\x80\xAE"
          "b"s,
          "a\xE2\x81\xA6"
          "b"s,
          "a\xE2\x80\xA8"
          "b"s,
          "\xEF\xBB\xBFls"s, "\t"s, repeated("a", kMaxRequestCharacters + 1) + "\x1b"})
    {
        EXPECT_EQ(check_request_line(line), std::unexpected(RequestLineError::ProhibitedCharacter))
            << ::testing::PrintToString(line);
    }
}

TEST(RequestLine, EachErrorHasAShortDescription)
{
    for (const RequestLineError error :
         {RequestLineError::Blank, RequestLineError::InvalidUtf8, RequestLineError::TooLong,
          RequestLineError::ProhibitedCharacter})
    {
        EXPECT_FALSE(to_string(error).empty());
    }
    EXPECT_EQ(to_string(RequestLineError::TooLong), "The request is longer than 2,000 characters");
}

} // namespace
