// Validated text for bash's editable command line (SH-7).
//
// `CommandLine` guarantees that a recommendation can be placed in readline's line buffer
// without executing anything, and without displaying differently from what it is. It does
// not judge whether the command is safe or appropriate to run: that is the user's decision,
// made by reading the placed command before pressing Enter.
//
// The rules are listed in ARCHITECTURE.md, "Command placement". Text that breaks a rule is
// rejected, never cleaned, because silently changing a command changes what it does.
//
// The constructor is private, so the only way to obtain a `CommandLine` is
// `CommandLine::create`, which validates. Code outside this class cannot build one with
// unvalidated text (checked by static_assert in the tests).

#pragma once

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace ben::shell
{

// The longest command line Ben will place, in bytes of UTF-8 (not characters).
//
// A recommendation must be short enough to read in full on the command line before
// running it. Longer work is recommended as a script instead (CMD-5). The limit also
// bounds the messages that carry the line: Ben sends it to bash hex-encoded (twice the
// size), and bash replies with it hex-encoded inside an OSC 7777 message, which the
// output filter limits to 16 KiB.
inline constexpr std::size_t kMaxCommandLineBytes = 4096;

// The alternatives of `CommandLineError`.
namespace command_line_error
{

struct Empty
{
    bool operator==(const Empty&) const = default;
};

struct WhitespaceOnly
{
    bool operator==(const WhitespaceOnly&) const = default;
};

// `length` and `maximum` are in bytes.
struct TooLong
{
    std::size_t length = 0;
    std::size_t maximum = 0;

    bool operator==(const TooLong&) const = default;
};

// The first prohibited character, and its byte offset in the text.
struct ProhibitedCharacter
{
    char32_t character = 0;
    std::size_t offset = 0;

    bool operator==(const ProhibitedCharacter&) const = default;
};

// The text is not valid UTF-8 from byte `offset` on.
struct InvalidUtf8
{
    std::size_t offset = 0;

    bool operator==(const InvalidUtf8&) const = default;
};

} // namespace command_line_error

// Why text was not accepted as a `CommandLine`.
using CommandLineError =
    std::variant<command_line_error::Empty, command_line_error::WhitespaceOnly, command_line_error::TooLong,
                 command_line_error::ProhibitedCharacter, command_line_error::InvalidUtf8>;

// A sentence naming the rule the text broke.
[[nodiscard]] std::string to_string(const CommandLineError& error);

// Command text that has passed validation, ready to be placed on bash's command line.
class CommandLine
{
public:
    // Validates `text` and copies it into a `CommandLine`. Returns the first rule the text
    // breaks, checked in this order: empty, too long, prohibited character (or invalid
    // UTF-8, whichever comes first in the text), only whitespace.
    [[nodiscard]] static std::expected<CommandLine, CommandLineError> create(std::string_view text);

    [[nodiscard]] const std::string& text() const
    {
        return text_;
    }

    bool operator==(const CommandLine&) const = default;

private:
    explicit CommandLine(std::string text) : text_(std::move(text))
    {
    }

    std::string text_;
};

} // namespace ben::shell
