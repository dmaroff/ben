#include "suggestions.hpp"

#include <algorithm>
#include <array>
#include <expected>
#include <format>
#include <utility>
#include <variant>

namespace ben::shell
{

std::vector<Suggestion> placeable_suggestions(const ai::command_reply::Success& success)
{
    std::vector<Suggestion> suggestions;
    for (const ai::CommandSuggestion& entry : success.commands)
    {
        std::expected<CommandLine, CommandLineError> command = CommandLine::create(entry.command);
        if (command)
        {
            suggestions.push_back(Suggestion{.command = std::move(*command), .description = entry.description});
        }
    }
    return suggestions;
}

std::optional<CommandLineError> first_rejection(const ai::command_reply::Success& success)
{
    for (const ai::CommandSuggestion& entry : success.commands)
    {
        std::expected<CommandLine, CommandLineError> command = CommandLine::create(entry.command);
        if (!command)
        {
            return command.error();
        }
    }
    return std::nullopt;
}

std::string_view rejection_reason(const CommandLineError& error)
{
    if (std::holds_alternative<command_line_error::Empty>(error) ||
        std::holds_alternative<command_line_error::WhitespaceOnly>(error))
    {
        return "is empty";
    }
    if (std::holds_alternative<command_line_error::TooLong>(error))
    {
        return "is too long for the command line";
    }
    if (const auto* prohibited = std::get_if<command_line_error::ProhibitedCharacter>(&error))
    {
        const char32_t c = prohibited->character;
        // Line feed, carriage return, next line, and the line and paragraph separators.
        if (c == U'\n' || c == U'\r' || c == 0x0085 || c == 0x2028 || c == 0x2029)
        {
            return "is split over several lines";
        }
        if (c <= 0x001F || (c >= 0x007F && c <= 0x009F))
        {
            return "contains a control character";
        }
        return "contains an invisible formatting character";
    }
    return "is not valid text";
}

bool is_execution_key(char byte, readline::EditingMode mode)
{
    // Ctrl+O, operate-and-get-next.
    constexpr char kCtrlO = '\x0f';
    return byte == '\r' || byte == '\n' || (byte == kCtrlO && mode == readline::EditingMode::Emacs);
}

bool has_execution_key(std::string_view bytes, readline::EditingMode mode)
{
    return std::ranges::any_of(
        bytes,
        [mode](char byte)
        {
            return is_execution_key(byte, mode);
        });
}

std::string without_execution_keys(std::string_view bytes, readline::PasteTracker paste, readline::EditingMode mode)
{
    std::string kept;
    for (const char byte : bytes)
    {
        paste.observe(std::string_view(&byte, 1));
        if (is_execution_key(byte, mode) && !paste.in_paste())
        {
            continue;
        }
        kept.push_back(byte);
    }
    return kept;
}

namespace
{

// The keys that only move the cursor in every editing mode: Left, Right, Ctrl+Left,
// Ctrl+Right, Home and End.
constexpr std::array<std::string_view, 14> kMovementKeys = {
    "\x1b[D", "\x1bOD",  "\x1b[C",  "\x1bOC", "\x1b[1;5D", "\x1b[1;5C", "\x1b[H",
    "\x1bOH", "\x1b[1~", "\x1b[7~", "\x1b[F", "\x1bOF",    "\x1b[4~",   "\x1b[8~",
};

// The keys that only move the cursor in emacs mode: `C-a`, `C-e`, `C-b`, `C-f`, `M-b` and
// `M-f`. ESC is written `\033` before a letter: `\x1b` would take a hex digit such as `b` or
// `f` into the escape.
constexpr std::array<std::string_view, 6> kEmacsMovementKeys = {"\x01", "\x05", "\x02", "\x06", "\033b", "\033f"};

// The length of the movement key that `bytes` start with, or 0.
std::size_t movement_key_at(std::string_view bytes, readline::EditingMode mode)
{
    for (const std::string_view key : kMovementKeys)
    {
        if (bytes.starts_with(key))
        {
            return key.size();
        }
    }
    if (mode == readline::EditingMode::Emacs)
    {
        for (const std::string_view key : kEmacsMovementKeys)
        {
            if (bytes.starts_with(key))
            {
                return key.size();
            }
        }
    }
    return 0;
}

} // namespace

std::optional<CycleDirection> cycle_direction(std::string_view bytes)
{
    if (bytes == kCtrlDown)
    {
        return CycleDirection::Next;
    }
    if (bytes == kCtrlUp)
    {
        return CycleDirection::Previous;
    }
    return std::nullopt;
}

std::size_t cycled(std::size_t selected, std::size_t count, CycleDirection direction)
{
    if (direction == CycleDirection::Next)
    {
        return (selected + 1) % count;
    }
    return selected == 0 ? count - 1 : selected - 1;
}

bool only_cursor_movement(std::string_view bytes, readline::EditingMode mode)
{
    if (bytes.empty())
    {
        return false;
    }
    while (!bytes.empty())
    {
        const std::size_t length = movement_key_at(bytes, mode);
        if (length == 0)
        {
            return false;
        }
        bytes.remove_prefix(length);
    }
    return true;
}

std::string indicator_text(std::size_t selected, std::size_t count, Charset charset)
{
    std::string text = std::format("Suggestion {} of {}", selected + 1, count);
    if (count > 1)
    {
        text += charset == Charset::Utf8 ? " \u00b7 Ctrl+\u2191/\u2193 to cycle" : " - Ctrl+Up/Down to cycle";
    }
    return text;
}

} // namespace ben::shell
