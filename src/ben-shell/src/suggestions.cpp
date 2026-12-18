#include "suggestions.hpp"

#include <algorithm>
#include <array>
#include <expected>
#include <format>
#include <utility>
#include <variant>

namespace ben::shell
{

std::expected<Suggestion, CommandLineError> placeable_suggestion(const ai::command_reply::Success& success)
{
    std::expected<CommandLine, CommandLineError> command = CommandLine::create(success.suggestion.command);
    if (!command)
    {
        return std::unexpected(command.error());
    }
    return Suggestion{.command = std::move(*command), .description = success.suggestion.description};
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

std::optional<std::string> correction_of(std::string_view line, std::string_view command)
{
    if (command.empty() || line.size() <= command.size() || !line.starts_with(command) || line[command.size()] != ' ')
    {
        return std::nullopt;
    }
    const std::string_view correction = line.substr(command.size() + 1);
    if (correction.find_first_not_of(' ') == std::string_view::npos)
    {
        return std::nullopt;
    }
    return std::string(correction);
}

bool leaves_the_line(std::string_view bytes, readline::PasteTracker paste)
{
    std::string typed;
    for (const char byte : bytes)
    {
        paste.observe(std::string_view(&byte, 1));
        if (!paste.in_paste())
        {
            typed.push_back(byte);
        }
    }
    // Up and Down in both forms, Page Up and Page Down, then M-p, M-n, M-< and M->.
    static constexpr std::array<std::string_view, 10> kSequences{"\x1b[A",  "\x1bOA", "\x1b[B", "\x1bOB", "\x1b[5~",
                                                                 "\x1b[6~", "\x1bp",  "\x1bn",  "\x1b<",  "\x1b>"};
    // C-k, C-n, C-p, C-r, C-s and C-u.
    static constexpr std::string_view kControls = "\x0b\x0e\x10\x12\x13\x15";
    return typed.find_first_of(kControls) != std::string::npos || std::ranges::any_of(
                                                                      kSequences,
                                                                      [&typed](std::string_view sequence)
                                                                      {
                                                                          return typed.contains(sequence);
                                                                      });
}

std::string indicator_text(std::string_view shortcut, Charset charset)
{
    return std::format(
        "{0} shows your request {1} or add a correction, then {0}", shortcut,
        charset == Charset::Utf8 ? "\u00b7" : "-");
}

std::string explanation_hint_text(std::string_view focus_shortcut)
{
    return std::format("Press {} to view AI explanation", focus_shortcut);
}

} // namespace ben::shell
