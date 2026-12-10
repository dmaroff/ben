#include "ben/shell/command_line.hpp"

#include <cstdint>
#include <format>
#include <optional>

#include "utf8.hpp"

namespace ben::shell
{

namespace
{

// Characters that could submit, hide or visually disguise part of a command line.
// Everything else, including text in any script, is allowed.
bool is_prohibited(char32_t c)
{
    // C0 controls: newline, carriage return, tab, escape and the rest.
    return c <= 0x001F ||
           // DEL, then C1 controls, including NEL (U+0085) and the single-byte CSI (U+009B).
           (c >= 0x007F && c <= 0x009F) ||
           // Bidirectional formatting, which can reorder how text is displayed.
           c == 0x061C || c == 0x200E || c == 0x200F || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) ||
           // Line and paragraph separators.
           c == 0x2028 || c == 0x2029 ||
           // Byte order mark (zero-width no-break space).
           c == 0xFEFF;
}

} // namespace

std::expected<CommandLine, CommandLineError> CommandLine::create(std::string_view text)
{
    if (text.empty())
    {
        return std::unexpected(command_line_error::Empty{});
    }
    if (text.size() > kMaxCommandLineBytes)
    {
        return std::unexpected(command_line_error::TooLong{.length = text.size(), .maximum = kMaxCommandLineBytes});
    }
    bool only_whitespace = true;
    for (std::size_t offset = 0; offset < text.size();)
    {
        const std::optional<DecodedCharacter> decoded = decode_utf8(text, offset);
        if (!decoded)
        {
            return std::unexpected(command_line_error::InvalidUtf8{.offset = offset});
        }
        if (is_prohibited(decoded->character))
        {
            return std::unexpected(
                command_line_error::ProhibitedCharacter{.character = decoded->character, .offset = offset});
        }
        only_whitespace = only_whitespace && is_whitespace(decoded->character);
        offset += decoded->size;
    }
    if (only_whitespace)
    {
        return std::unexpected(command_line_error::WhitespaceOnly{});
    }
    return CommandLine{std::string(text)};
}

std::string to_string(const CommandLineError& error)
{
    if (std::holds_alternative<command_line_error::Empty>(error))
    {
        return "the command is empty";
    }
    if (std::holds_alternative<command_line_error::WhitespaceOnly>(error))
    {
        return "the command contains only whitespace";
    }
    if (const auto* too_long = std::get_if<command_line_error::TooLong>(&error))
    {
        return std::format("the command is {} bytes long, more than the maximum of {} bytes", too_long->length,
                           too_long->maximum);
    }
    if (const auto* prohibited = std::get_if<command_line_error::ProhibitedCharacter>(&error))
    {
        return std::format("the command contains the prohibited character U+{:04X} at byte {}",
                           static_cast<std::uint32_t>(prohibited->character), prohibited->offset);
    }
    const auto& invalid = std::get<command_line_error::InvalidUtf8>(error);
    return std::format("the command is not valid UTF-8 at byte {}", invalid.offset);
}

} // namespace ben::shell
