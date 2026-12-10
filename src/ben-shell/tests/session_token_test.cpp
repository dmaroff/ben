#include "session_token.hpp"

#include <gtest/gtest.h>

#include <sys/stat.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <utility>

namespace
{

using ben::shell::AuthenticatedPayload;
using ben::shell::SessionDir;
using ben::shell::SessionToken;
namespace fs = std::filesystem;

SessionToken token()
{
    std::expected<SessionToken, ben::shell::IoError> token = SessionToken::generate();
    EXPECT_TRUE(token.has_value()) << "the random number generator should work";
    return std::move(token.value());
}

std::string message(std::string_view token, std::string_view fields)
{
    return "token=" + std::string(token) + ";" + std::string(fields);
}

std::string read_file(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

TEST(SessionToken, Is128BitsAsLowercaseHex)
{
    const SessionToken token = ::token();
    EXPECT_EQ(token.as_hex().size(), 32u);
    EXPECT_EQ(token.as_hex().find_first_not_of("0123456789abcdef"), std::string_view::npos);
}

TEST(SessionToken, EachSessionGetsADifferentToken)
{
    EXPECT_NE(token().as_hex(), token().as_hex());
}

TEST(SessionToken, PrintingHidesTheValue)
{
    const SessionToken token = ::token();
    std::ostringstream stream;
    stream << token;
    EXPECT_EQ(stream.str(), "SessionToken(<hidden>)");
    EXPECT_EQ(stream.str().find(token.as_hex()), std::string::npos);
}

TEST(SessionToken, DeliverWritesAPrivateFileAndReturnsOnlyItsPath)
{
    const SessionDir dir = SessionDir::create().value();
    const SessionToken token = ::token();
    const auto path = token.deliver(dir);
    ASSERT_TRUE(path.has_value());

    EXPECT_EQ(*path, dir.path() / "session-token");
    EXPECT_EQ(path->string().find(token.as_hex()), std::string::npos);
    EXPECT_EQ(read_file(*path), std::string(token.as_hex()) + "\n");
    struct stat status{};
    ASSERT_EQ(::lstat(path->c_str(), &status), 0);
    EXPECT_EQ(status.st_mode & 0777, 0600u);
}

TEST(SessionToken, DeliverFailsIfTheFileAlreadyExists)
{
    const SessionDir dir = SessionDir::create().value();
    const SessionToken first = token();
    ASSERT_TRUE(first.deliver(dir).has_value());

    const SessionToken second = token();
    const auto error = second.deliver(dir);
    ASSERT_FALSE(error.has_value()) << "an existing token file should not be replaced";
    EXPECT_EQ(error.error().code, std::errc::file_exists);
    EXPECT_EQ(error.error().message.find(second.as_hex()), std::string::npos);

    EXPECT_EQ(read_file(dir.path() / "session-token"), std::string(first.as_hex()) + "\n");
}

TEST(SessionToken, AcceptsTheCorrectTokenAndReturnsTheOtherFields)
{
    const SessionToken token = ::token();
    const auto payload = token.authenticate(message(token.as_hex(), "request=1;line=6c73;point=2"));
    ASSERT_TRUE(payload.has_value());
    EXPECT_EQ(payload->fields(), "request=1;line=6c73;point=2");
}

TEST(SessionToken, RejectsAMissingToken)
{
    const SessionToken token = ::token();
    EXPECT_FALSE(token.authenticate("request=1;line=6c73;point=2").has_value());
    EXPECT_FALSE(token.authenticate("").has_value());
    EXPECT_FALSE(token.authenticate("token=").has_value());
}

TEST(SessionToken, RejectsAnEmptyToken)
{
    EXPECT_FALSE(token().authenticate(message("", "request=1")).has_value());
}

TEST(SessionToken, RejectsADifferentToken)
{
    const SessionToken token = ::token();
    const SessionToken other = ::token();
    EXPECT_FALSE(token.authenticate(message(other.as_hex(), "request=1")).has_value());
    EXPECT_FALSE(token.authenticate(message(std::string(32, '0'), "request=1")).has_value());
}

TEST(SessionToken, RejectsAShortenedOrExtendedToken)
{
    const SessionToken token = ::token();
    const std::string hex(token.as_hex());
    EXPECT_FALSE(token.authenticate(message(hex.substr(0, 31), "request=1")).has_value());
    EXPECT_FALSE(token.authenticate(message(hex + "0", "request=1")).has_value());
}

TEST(SessionToken, RejectsATokenInUppercase)
{
    const SessionToken token = ::token();
    std::string upper(token.as_hex());
    for (char& character : upper)
    {
        character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
    }
    if (upper != token.as_hex())
    {
        EXPECT_FALSE(token.authenticate(message(upper, "request=1")).has_value());
    }
}

TEST(SessionToken, RejectsATokenThatIsNotTheFirstField)
{
    const SessionToken token = ::token();
    EXPECT_FALSE(token.authenticate("request=1;token=" + std::string(token.as_hex()) + ";point=2").has_value());
}

TEST(SessionToken, RejectsATokenWithoutAFieldSeparator)
{
    const SessionToken token = ::token();
    EXPECT_FALSE(token.authenticate("token=" + std::string(token.as_hex())).has_value());
}

TEST(SessionToken, AMovedFromTokenAuthenticatesNothing)
{
    SessionToken token = ::token();
    const SessionToken moved = std::move(token);
    EXPECT_TRUE(moved.authenticate(message(moved.as_hex(), "request=1")).has_value());
    // NOLINTNEXTLINE(bugprone-use-after-move): checking the moved-from state on purpose.
    EXPECT_FALSE(token.authenticate(message("", "request=1")).has_value());
    EXPECT_EQ(token.redact("text"), "text");
}

TEST(SessionToken, RedactReplacesEveryOccurrence)
{
    const SessionToken token = ::token();
    const std::string hex(token.as_hex());
    const std::string redacted = token.redact("__ben_session_token=" + hex + "\nagain " + hex + " end");
    EXPECT_EQ(redacted.find(hex), std::string::npos);
    EXPECT_EQ(redacted, "__ben_session_token=[ben-session-token]\nagain [ben-session-token] end");
}

TEST(SessionToken, RedactLeavesOtherTextUnchanged)
{
    EXPECT_EQ(token().redact("ls -l"), "ls -l");
}

TEST(SessionToken, ConstantTimeEqualComparesContentsAndLengths)
{
    using ben::shell::constant_time_equal;
    EXPECT_TRUE(constant_time_equal("abc", "abc"));
    EXPECT_FALSE(constant_time_equal("abc", "abd"));
    EXPECT_FALSE(constant_time_equal("abc", "ab"));
    EXPECT_TRUE(constant_time_equal("", ""));
}

} // namespace
