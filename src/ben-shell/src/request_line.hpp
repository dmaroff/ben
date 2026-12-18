// What may be sent as a command-generation request: the Bash line as the user typed it
// (ARCHITECTURE.md, "Inline assistance", "What may be sent"; ASK-4). Private to ben-shell.
//
// The line is sent unchanged or not at all. It is refused when it is empty or only
// whitespace, is not valid UTF-8, holds more than `kMaxRequestCharacters` characters, or
// holds a character a `CommandLine` may not hold: a control character (tab included), DEL,
// a C1 control, bidirectional formatting, a line or paragraph separator, or the byte order
// mark. An escape sequence starts with ESC, a control character, so it is refused too.

#pragma once

#include <cstddef>
#include <expected>
#include <string_view>

namespace ben::shell
{

// The most characters (Unicode code points) a request may hold.
inline constexpr std::size_t kMaxRequestCharacters = 2000;

// Why a line cannot be sent.
enum class RequestLineError
{
    // Empty, or only whitespace.
    Blank,
    // Not valid UTF-8.
    InvalidUtf8,
    // More than `kMaxRequestCharacters` characters.
    TooLong,
    // A character a `CommandLine` may not hold.
    ProhibitedCharacter,
};

// Whether `line` may be sent as it is.
[[nodiscard]] std::expected<void, RequestLineError> check_request_line(std::string_view line);

// A short description of `error`, for the status below the prompt.
[[nodiscard]] std::string_view to_string(RequestLineError error);

} // namespace ben::shell
