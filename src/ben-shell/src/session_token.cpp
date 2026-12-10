#include "session_token.hpp"

#include "random_hex.hpp"

#include <ostream>

namespace ben::shell
{

namespace
{

// Number of random bytes: 128 bits.
constexpr std::size_t kTokenBytes = 16;

// Prefix of every authenticated message.
constexpr std::string_view kTokenField = "token=";

// Replaces the token in text that is stored or sent elsewhere.
constexpr std::string_view kPlaceholder = "[ben-session-token]";

} // namespace

std::expected<SessionToken, IoError> SessionToken::generate()
{
    std::expected<std::string, IoError> hex = random_hex(kTokenBytes);
    if (!hex)
    {
        return std::unexpected(std::move(hex.error()));
    }
    return SessionToken(std::move(*hex));
}

std::expected<std::filesystem::path, IoError> SessionToken::deliver(const SessionDir& dir) const
{
    return dir.create_private_file(kTokenFileName, hex_ + "\n");
}

std::optional<AuthenticatedPayload> SessionToken::authenticate(std::string_view payload) const
{
    // A moved-from token is empty and authenticates nothing.
    if (hex_.empty() || !payload.starts_with(kTokenField))
    {
        return std::nullopt;
    }
    std::string_view rest = payload.substr(kTokenField.size());
    const std::size_t separator = rest.find(';');
    if (separator == std::string_view::npos)
    {
        return std::nullopt;
    }
    if (!constant_time_equal(rest.substr(0, separator), hex_))
    {
        return std::nullopt;
    }
    return AuthenticatedPayload(std::string(rest.substr(separator + 1)));
}

std::string SessionToken::redact(std::string_view text) const
{
    if (hex_.empty())
    {
        return std::string(text);
    }
    std::string result;
    result.reserve(text.size());
    std::size_t start = 0;
    for (std::size_t found = text.find(hex_); found != std::string_view::npos; found = text.find(hex_, start))
    {
        result.append(text.substr(start, found - start));
        result.append(kPlaceholder);
        start = found + hex_.size();
    }
    result.append(text.substr(start));
    return result;
}

std::ostream& operator<<(std::ostream& stream, const SessionToken&)
{
    return stream << "SessionToken(<hidden>)";
}

bool constant_time_equal(std::string_view left, std::string_view right)
{
    if (left.size() != right.size())
    {
        return false;
    }
    unsigned char difference = 0;
    for (std::size_t index = 0; index < left.size(); ++index)
    {
        difference |= static_cast<unsigned char>(left[index] ^ right[index]);
    }
    return difference == 0;
}

} // namespace ben::shell
