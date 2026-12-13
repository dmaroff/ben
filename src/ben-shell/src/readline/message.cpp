#include "readline/message.hpp"

#include "ben/ai.hpp"

#include <charconv>

namespace ben::shell::readline
{

namespace
{

// The value of one hex digit, or -1.
int hex_digit(char character)
{
    if (character >= '0' && character <= '9')
    {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f')
    {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F')
    {
        return character - 'A' + 10;
    }
    return -1;
}

// One byte from a pair of characters: two hex digits, or `+` and one hex digit.
std::optional<char> decode_pair(char first, char second)
{
    const int low = hex_digit(second);
    if (low < 0)
    {
        return std::nullopt;
    }
    if (first == '+')
    {
        return static_cast<char>(low);
    }
    const int high = hex_digit(first);
    if (high < 0)
    {
        return std::nullopt;
    }
    return static_cast<char>(high * 16 + low);
}

// The bytes that `hex` encodes, two characters each, if they are valid UTF-8.
std::optional<std::string> decode_hex(std::string_view hex)
{
    std::optional<std::string> bytes = decode_hex_bytes(hex);
    if (!bytes || !ben::ai::is_valid_utf8(*bytes))
    {
        return std::nullopt;
    }
    return bytes;
}

} // namespace

std::optional<std::string> decode_hex_bytes(std::string_view hex)
{
    if (hex.size() % 2 != 0)
    {
        return std::nullopt;
    }
    std::string bytes;
    bytes.reserve(hex.size() / 2);
    for (std::size_t index = 0; index < hex.size(); index += 2)
    {
        const std::optional<char> byte = decode_pair(hex[index], hex[index + 1]);
        if (!byte)
        {
            return std::nullopt;
        }
        bytes.push_back(*byte);
    }
    return bytes;
}

std::optional<std::uint64_t> parse_decimal(std::string_view text)
{
    if (text.starts_with('+'))
    {
        text.remove_prefix(1);
    }
    if (text.empty() || text.front() < '0' || text.front() > '9')
    {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size())
    {
        return std::nullopt;
    }
    return value;
}

std::optional<BashLineMessage> parse_bash_line_message(const AuthenticatedPayload& payload)
{
    const std::string_view text = payload.fields();
    if (!ben::ai::is_valid_utf8(text))
    {
        return std::nullopt;
    }

    constexpr std::string_view kRequest = "request=";
    if (!text.starts_with(kRequest))
    {
        return std::nullopt;
    }
    const std::string_view after_request = text.substr(kRequest.size());
    const std::size_t request_end = after_request.find(';');
    if (request_end == std::string_view::npos)
    {
        return std::nullopt;
    }
    const std::string_view request = after_request.substr(0, request_end);
    const std::string_view rest = after_request.substr(request_end + 1);

    constexpr std::string_view kLine = "line=";
    constexpr std::string_view kPoint = ";point=";
    if (!rest.starts_with(kLine))
    {
        return std::nullopt;
    }
    const std::string_view after_line = rest.substr(kLine.size());
    const std::size_t line_end = after_line.find(kPoint);
    if (line_end == std::string_view::npos)
    {
        return std::nullopt;
    }

    const std::optional<std::uint64_t> request_number = parse_decimal(request);
    std::optional<std::string> line = decode_hex(after_line.substr(0, line_end));
    const std::optional<std::uint64_t> cursor = parse_decimal(after_line.substr(line_end + kPoint.size()));
    if (!request_number || !line || !cursor)
    {
        return std::nullopt;
    }
    return BashLineMessage{
        .request = *request_number,
        .line = std::move(*line),
        .cursor = static_cast<std::size_t>(*cursor),
    };
}

std::optional<std::string> parse_bash_version_message(const AuthenticatedPayload& payload)
{
    constexpr std::string_view kVersion = "version=";
    const std::string_view fields = payload.fields();
    if (!fields.starts_with(kVersion) || fields.size() == kVersion.size())
    {
        return std::nullopt;
    }
    return std::string(fields.substr(kVersion.size()));
}

} // namespace ben::shell::readline
