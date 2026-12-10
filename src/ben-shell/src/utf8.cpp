#include "utf8.hpp"

namespace ben::shell
{

std::optional<DecodedCharacter> decode_utf8(std::string_view text, std::size_t offset)
{
    const auto byte = [&](std::size_t index)
    {
        return static_cast<unsigned char>(text[offset + index]);
    };
    const std::size_t available = text.size() - offset;
    const unsigned char lead = byte(0);

    std::size_t size = 0;
    char32_t character = 0;
    char32_t minimum = 0;
    if (lead < 0x80)
    {
        return DecodedCharacter{.character = lead, .size = 1};
    }
    if (lead >= 0xC2 && lead <= 0xDF)
    {
        size = 2;
        character = lead & 0x1F;
        minimum = 0x80;
    }
    else if (lead >= 0xE0 && lead <= 0xEF)
    {
        size = 3;
        character = lead & 0x0F;
        minimum = 0x800;
    }
    else if (lead >= 0xF0 && lead <= 0xF4)
    {
        size = 4;
        character = lead & 0x07;
        minimum = 0x10000;
    }
    else
    {
        // A continuation byte, an overlong two-byte lead (C0, C1), or F5 to FF.
        return std::nullopt;
    }
    if (available < size)
    {
        return std::nullopt;
    }
    for (std::size_t index = 1; index < size; ++index)
    {
        if ((byte(index) & 0xC0) != 0x80)
        {
            return std::nullopt;
        }
        character = (character << 6) | (byte(index) & 0x3F);
    }
    if (character < minimum || character > 0x10FFFF || (character >= 0xD800 && character <= 0xDFFF))
    {
        return std::nullopt;
    }
    return DecodedCharacter{.character = character, .size = size};
}

std::string to_utf8_lossy(std::string_view bytes)
{
    std::string text;
    std::size_t offset = 0;
    while (offset < bytes.size())
    {
        if (const std::optional<DecodedCharacter> decoded = decode_utf8(bytes, offset))
        {
            text.append(bytes.substr(offset, decoded->size));
            offset += decoded->size;
            continue;
        }
        // Skip the longest prefix that could still have begun a valid character: the lead
        // byte, then each continuation byte allowed at its position. That prefix becomes one
        // replacement character.
        const auto lead = static_cast<unsigned char>(bytes[offset]);
        std::size_t size = 0;
        unsigned char second_low = 0x80;
        unsigned char second_high = 0xBF;
        if (lead >= 0xC2 && lead <= 0xDF)
        {
            size = 2;
        }
        else if (lead >= 0xE0 && lead <= 0xEF)
        {
            size = 3;
            second_low = lead == 0xE0 ? 0xA0 : 0x80;  // No overlong forms.
            second_high = lead == 0xED ? 0x9F : 0xBF; // No surrogates.
        }
        else if (lead >= 0xF0 && lead <= 0xF4)
        {
            size = 4;
            second_low = lead == 0xF0 ? 0x90 : 0x80;  // No overlong forms.
            second_high = lead == 0xF4 ? 0x8F : 0xBF; // Nothing above U+10FFFF.
        }
        std::size_t skipped = 1;
        while (skipped < size && offset + skipped < bytes.size())
        {
            const auto next = static_cast<unsigned char>(bytes[offset + skipped]);
            const bool allowed = skipped == 1 ? next >= second_low && next <= second_high : (next & 0xC0) == 0x80;
            if (!allowed)
            {
                break;
            }
            ++skipped;
        }
        text.append("\xEF\xBF\xBD"); // U+FFFD
        offset += skipped;
    }
    return text;
}

bool is_whitespace(char32_t c)
{
    return (c >= 0x09 && c <= 0x0D) || c == 0x20 || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

} // namespace ben::shell
