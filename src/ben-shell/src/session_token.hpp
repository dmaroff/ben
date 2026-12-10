// The session token: a secret shared by Ben and the bash it starts, so that Ben can tell
// bash's integration messages apart from command output that imitates them (TEST-23).
// Private to ben-shell.
//
// Threat model: anything printed to the terminal (a file shown with `cat`, a commit
// message, output from `ssh`) can contain bytes that look like a Ben message. Such output
// cannot know the token. Processes running as the user are out of scope. See
// ARCHITECTURE.md, "Session token".
//
// The token reaches bash through a one-time file (D-16): `deliver` writes it to a new,
// private file in the session directory, and bash is passed only the file's path. Bash
// reads the token into an unexported, read-only shell variable and deletes the file before
// it reads `~/.bashrc`. The token is never in an environment variable or a command-line
// argument.
//
// The token leaves `SessionToken` only for bash: through `deliver` when bash starts, and
// through `as_hex` for the protocol. It is move-only, so it is not copied by accident, and
// printing it shows `SessionToken(<hidden>)`. C++ cannot stop code from calling `as_hex`
// and logging the result; the guard is that `as_hex` has few callers, all in the protocol.

#pragma once

#include "io_error.hpp"
#include "session_dir.hpp"

#include <expected>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>

namespace ben::shell
{

// The environment variable that tells bash where the token file is. It carries the path,
// never the token. The integration script unsets it before reading `~/.bashrc`.
inline constexpr std::string_view kTokenFileEnvVar = "BEN_SESSION_TOKEN_FILE";

// The token file's name in the session directory.
inline constexpr std::string_view kTokenFileName = "session-token";

class SessionToken;

// The fields of a message whose token was correct, without the token itself. Only
// `SessionToken::authenticate` can create one, so a message parser that takes this type
// cannot be given unauthenticated output.
class AuthenticatedPayload
{
public:
    // The bytes after `token=<hex>;`.
    [[nodiscard]] std::string_view fields() const
    {
        return fields_;
    }

    bool operator==(const AuthenticatedPayload&) const = default;

private:
    friend class SessionToken;

    explicit AuthenticatedPayload(std::string fields) : fields_(std::move(fields))
    {
    }

    std::string fields_;
};

class SessionToken
{
public:
    // Generates a new 128-bit token from the operating system's secure random number
    // generator.
    [[nodiscard]] static std::expected<SessionToken, IoError> generate();

    SessionToken(const SessionToken&) = delete;
    SessionToken& operator=(const SessionToken&) = delete;
    SessionToken(SessionToken&&) noexcept = default;
    SessionToken& operator=(SessionToken&&) noexcept = default;
    ~SessionToken() = default;

    // Writes the token and a newline to a new file in `dir` that only the user can read,
    // and returns the file's path, for `kTokenFileEnvVar`. Fails if the file cannot be
    // created, or already exists; bash must then not be started, because it could not
    // authenticate its messages.
    [[nodiscard]] std::expected<std::filesystem::path, IoError> deliver(const SessionDir& dir) const;

    // The token as it appears in the protocol: 32 lowercase hex characters. Only for
    // messages exchanged with bash.
    [[nodiscard]] std::string_view as_hex() const
    {
        return hex_;
    }

    // Checks that `payload` starts with `token=<this token>;` and returns the rest.
    // Returns nothing if the token is missing, different, or not the first field.
    [[nodiscard]] std::optional<AuthenticatedPayload> authenticate(std::string_view payload) const;

    // `text` with every occurrence of the token replaced by `[ben-session-token]`.
    // Captured output must pass through this before it is stored or sent (HIST-9): `set`
    // and `declare -p` print the token, because bash holds it in a shell variable.
    [[nodiscard]] std::string redact(std::string_view text) const;

private:
    explicit SessionToken(std::string hex) : hex_(std::move(hex))
    {
    }

    std::string hex_;
};

// Prints `SessionToken(<hidden>)`, never the value. Also what test failures show.
std::ostream& operator<<(std::ostream& stream, const SessionToken& token);

// Compares two byte strings in time that depends only on their lengths, not on where they
// first differ. Output-only attackers cannot measure timing, so this is a precaution.
[[nodiscard]] bool constant_time_equal(std::string_view left, std::string_view right);

} // namespace ben::shell
