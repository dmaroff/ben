#include "request_line.hpp"

#include "prohibited_characters.hpp"
#include "utf8.hpp"

#include <optional>
#include <utility>

namespace ben::shell
{

std::expected<void, RequestLineError> check_request_line(std::string_view line)
{
    // Every character is checked, even past the limit, so a line that is too long and also
    // not UTF-8 is reported as not UTF-8.
    std::size_t characters = 0;
    bool blank = true;
    std::optional<RequestLineError> prohibited;
    for (std::size_t offset = 0; offset < line.size();)
    {
        const std::optional<DecodedCharacter> decoded = decode_utf8(line, offset);
        if (!decoded)
        {
            return std::unexpected(RequestLineError::InvalidUtf8);
        }
        if (is_prohibited(decoded->character))
        {
            prohibited = RequestLineError::ProhibitedCharacter;
        }
        if (!is_whitespace(decoded->character))
        {
            blank = false;
        }
        ++characters;
        offset += decoded->size;
    }
    if (prohibited)
    {
        return std::unexpected(*prohibited);
    }
    if (blank)
    {
        return std::unexpected(RequestLineError::Blank);
    }
    if (characters > kMaxRequestCharacters)
    {
        return std::unexpected(RequestLineError::TooLong);
    }
    return {};
}

std::string_view to_string(RequestLineError error)
{
    switch (error)
    {
        case RequestLineError::Blank:
            return "Type a request first";
        case RequestLineError::InvalidUtf8:
            return "The request is not valid UTF-8";
        case RequestLineError::TooLong:
            return "The request is longer than 2,000 characters";
        case RequestLineError::ProhibitedCharacter:
            return "The request holds a control or formatting character";
    }
    std::unreachable();
}

} // namespace ben::shell
