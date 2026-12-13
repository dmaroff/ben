// The parts of `collect_platform_facts` that do not touch the system, so tests can give
// them any input. Private to ben-shell.
//
// Only the fields the fingerprint needs are ever copied out of `uname(2)`'s result and the
// os-release file: never the host name (`nodename`) or any other os-release key (FP-2).

#pragma once

#include "ben/fingerprint.hpp"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ben::shell
{

// The os-release file's name and version, as `NAME` and `VERSION_ID` give them, with their
// quoting removed. A key that is missing, or whose value is malformed, is empty.
struct OsRelease
{
    std::optional<std::string> name = std::nullopt;
    std::optional<std::string> version_id = std::nullopt;

    bool operator==(const OsRelease&) const = default;
};

// Reads `NAME` and `VERSION_ID` from the text of an os-release file, as the format
// (os-release(5)) defines it: one `KEY=value` per line; blank lines and lines starting with
// `#` ignored; a value unquoted, or in double quotes, where a backslash escapes `$`, `"`,
// `\` and `` ` ``, or in single quotes, where nothing is escaped. The last assignment of a
// key counts. A malformed value leaves its key empty: an unterminated quote, text after the
// closing quote, or an unquoted value holding a space, a quote, a backslash, `$` or `` ` ``.
// The file is data: nothing in it is expanded or run.
[[nodiscard]] OsRelease parse_os_release(std::string_view text);

// The distribution as the fingerprint shows it: the name, then a space and the version if
// there is one. Empty without a name.
[[nodiscard]] std::optional<std::string> distribution_of(const OsRelease& release);

// The operating system's name for `uname`'s `sysname`: `Darwin` is shown as `macOS`, and
// other names as they are.
[[nodiscard]] std::string operating_system_of(std::string_view sysname);

// The three `uname(2)` fields the fingerprint uses. The host name is not among them.
struct UnameFacts
{
    std::string sysname;
    std::string release;
    std::string machine;
};

// The facts from `uname` (empty if the call failed) and the os-release text (empty if no
// file could be read). The Bash version is left empty.
[[nodiscard]] ai::MachineFacts platform_facts(
    const std::optional<UnameFacts>& uname,
    const std::optional<std::string>& os_release);

// The largest os-release file read. A larger file is not read at all.
inline constexpr std::size_t kMaxOsReleaseBytes = 64 * 1024;

// The text of the os-release file: `primary` if it exists, or else `fallback`. Empty if the
// file that should be read cannot be: it is not a regular file, cannot be opened or read, or
// is larger than `kMaxOsReleaseBytes`. `fallback` is read only when `primary` does not exist
// at all. Opening never blocks and never makes the file a controlling terminal.
[[nodiscard]] std::optional<std::string> read_os_release(
    const std::filesystem::path& primary,
    const std::filesystem::path& fallback);

} // namespace ben::shell
