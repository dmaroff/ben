// Strict UTF-8 decoding (RFC 3629): no overlong forms, no surrogates, nothing
// above U+10FFFF. Private to ben-shell.

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace ben::shell
{

struct DecodedCharacter
{
    char32_t character = 0;
    // Its length in bytes, 1 to 4.
    std::size_t size = 0;
};

// The character that starts at `offset`, or `std::nullopt` if the bytes there are not
// valid UTF-8.
[[nodiscard]] std::optional<DecodedCharacter> decode_utf8(std::string_view text, std::size_t offset);

// `bytes` as UTF-8, with each maximal invalid sequence replaced by U+FFFD (the Unicode
// standard's "substitution of maximal subparts").
[[nodiscard]] std::string to_utf8_lossy(std::string_view bytes);

// Unicode's White_Space property.
[[nodiscard]] bool is_whitespace(char32_t character);

} // namespace ben::shell
