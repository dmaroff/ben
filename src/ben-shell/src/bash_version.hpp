// The minimum bash version, checked before Ben starts anything (PLAT-3). Private to
// ben-shell.
//
// The integration needs bash 4.4: `READLINE_LINE` and `READLINE_POINT` need 4.0, `{var}<>`
// file descriptor allocation needs 4.1, and `local -` (used to keep tracing and automatic
// export off while the token is handled) and `PS0` need 4.4. The integration script checks
// the same minimum, in case a different bash is started than the one checked here.

#pragma once

#include <compare>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <variant>

namespace ben::shell
{

// A bash release. The defaulted comparison compares `major`, then `minor`, because that is
// the order in which the members are declared.
struct BashVersion
{
    std::uint32_t major = 0;
    std::uint32_t minor = 0;

    auto operator<=>(const BashVersion&) const = default;
};

// The oldest bash Ben supports.
inline constexpr BashVersion kMinimumBash{.major = 4, .minor = 4};

[[nodiscard]] std::string to_string(BashVersion version);

// The alternatives of `BashVersionError`.
namespace bash_version_error
{

struct NotFound
{
};

// `reason` is the system's description of the error.
struct CouldNotRun
{
    std::string reason;
};

struct Unrecognized
{
};

// `found` is bash's full version string, such as `3.2.57(1)-release`.
struct TooOld
{
    std::string found;
};

} // namespace bash_version_error

// Why bash cannot be used.
using BashVersionError = std::variant<bash_version_error::NotFound, bash_version_error::CouldNotRun,
                                      bash_version_error::Unrecognized, bash_version_error::TooOld>;

[[nodiscard]] std::string to_string(const BashVersionError& error);

// Runs `program` as bash, without startup files, and checks that its version is at least
// `kMinimumBash`. `program` is looked up on PATH unless it contains a slash. `BASH_ENV` is
// removed, because a non-interactive bash runs the file it names.
[[nodiscard]] std::expected<BashVersion, BashVersionError> check_bash_version(const std::string& program);

// Parses bash's answer, `<major> <minor> <full version>`, and compares it with
// `kMinimumBash`. Exposed for testing.
[[nodiscard]] std::expected<BashVersion, BashVersionError> evaluate_bash_version(std::string_view output);

} // namespace ben::shell
