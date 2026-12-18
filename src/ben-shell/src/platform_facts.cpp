#include "platform_facts.hpp"

#include "ben/shell/fingerprint.hpp"
#include "file_descriptor.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>

namespace ben::shell
{

namespace
{

bool is_blank(char character)
{
    return character == ' ' || character == '\t';
}

bool only_blanks(std::string_view text)
{
    return std::ranges::all_of(text, is_blank);
}

bool is_key_character(char character)
{
    return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z') ||
           (character >= '0' && character <= '9') || character == '_';
}

// A double-quoted value, from its opening quote. A backslash escapes `$`, `"`, `\` and `` ` ``,
// as in the shell; before any other character it stays, as the shell keeps it.
std::optional<std::string> double_quoted(std::string_view text)
{
    std::string value;
    for (std::size_t index = 1; index < text.size(); ++index)
    {
        const char character = text[index];
        if (character == '\\' && index + 1 < text.size())
        {
            const char next = text[index + 1];
            if (next == '$' || next == '"' || next == '\\' || next == '`')
            {
                value.push_back(next);
                ++index;
                continue;
            }
        }
        if (character == '"')
        {
            if (!only_blanks(text.substr(index + 1)))
            {
                return std::nullopt;
            }
            return value;
        }
        value.push_back(character);
    }
    // No closing quote.
    return std::nullopt;
}

// A single-quoted value, from its opening quote. Nothing inside is escaped.
std::optional<std::string> single_quoted(std::string_view text)
{
    const std::size_t end = text.find('\'', 1);
    if (end == std::string_view::npos || !only_blanks(text.substr(end + 1)))
    {
        return std::nullopt;
    }
    return std::string(text.substr(1, end - 1));
}

// The value after `=`, with its quoting removed, or nothing if it is malformed.
std::optional<std::string> parse_value(std::string_view text)
{
    if (text.starts_with('"'))
    {
        return double_quoted(text);
    }
    if (text.starts_with('\''))
    {
        return single_quoted(text);
    }
    while (!text.empty() && is_blank(text.back()))
    {
        text.remove_suffix(1);
    }
    // Characters the shell would treat specially must be quoted.
    if (text.find_first_of(" \t'\"\\$`") != std::string_view::npos)
    {
        return std::nullopt;
    }
    return std::string(text);
}

// Reads the regular file at `path`, if it is no larger than `kMaxOsReleaseBytes`. Sets
// `missing` when the file does not exist.
std::optional<std::string> read_small_file(const std::filesystem::path& path, bool& missing)
{
    missing = false;
    const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY);
    if (descriptor < 0)
    {
        missing = errno == ENOENT;
        return std::nullopt;
    }
    const FileDescriptor file(descriptor);
    struct stat info{};
    if (::fstat(file.get(), &info) != 0 || !S_ISREG(info.st_mode) ||
        static_cast<std::size_t>(info.st_size) > kMaxOsReleaseBytes)
    {
        return std::nullopt;
    }
    // Read one byte more than allowed, to notice a file that grew after `fstat`.
    std::string text(kMaxOsReleaseBytes + 1, '\0');
    std::size_t total = 0;
    while (total < text.size())
    {
        const ssize_t count = ::read(file.get(), text.data() + total, text.size() - total);
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0)
        {
            return std::nullopt;
        }
        if (count == 0)
        {
            break;
        }
        total += static_cast<std::size_t>(count);
    }
    if (total > kMaxOsReleaseBytes)
    {
        return std::nullopt;
    }
    text.resize(total);
    return text;
}

} // namespace

OsRelease parse_os_release(std::string_view text)
{
    OsRelease release;
    while (!text.empty())
    {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);

        if (line.ends_with('\r'))
        {
            line.remove_suffix(1);
        }
        while (!line.empty() && is_blank(line.front()))
        {
            line.remove_prefix(1);
        }
        if (line.empty() || line.front() == '#')
        {
            continue;
        }
        const std::size_t equals = line.find('=');
        if (equals == 0 || equals == std::string_view::npos ||
            !std::ranges::all_of(line.substr(0, equals), is_key_character))
        {
            continue;
        }
        const std::string_view key = line.substr(0, equals);
        // Only the two keys the fingerprint uses are ever kept.
        if (key == "NAME")
        {
            release.name = parse_value(line.substr(equals + 1));
        }
        else if (key == "VERSION_ID")
        {
            release.version_id = parse_value(line.substr(equals + 1));
        }
    }
    return release;
}

std::optional<std::string> distribution_of(const OsRelease& release)
{
    if (!release.name)
    {
        return std::nullopt;
    }
    if (!release.version_id || release.version_id->empty())
    {
        return release.name;
    }
    return *release.name + " " + *release.version_id;
}

std::string operating_system_of(std::string_view sysname)
{
    if (sysname == "Darwin")
    {
        return "macOS";
    }
    return std::string(sysname);
}

ai::MachineFacts platform_facts(const std::optional<UnameFacts>& uname, const std::optional<std::string>& os_release)
{
    ai::MachineFacts facts;
    if (uname)
    {
        facts.operating_system = operating_system_of(uname->sysname);
        facts.kernel = uname->release;
        facts.architecture = uname->machine;
    }
    if (os_release)
    {
        facts.distribution = distribution_of(parse_os_release(*os_release));
    }
    return facts;
}

std::optional<std::string> read_os_release(const std::filesystem::path& primary, const std::filesystem::path& fallback)
{
    bool missing = false;
    std::optional<std::string> text = read_small_file(primary, missing);
    if (text || !missing)
    {
        return text;
    }
    return read_small_file(fallback, missing);
}

ai::MachineFacts collect_platform_facts()
{
    std::optional<UnameFacts> uname;
    struct utsname names{};
    if (::uname(&names) == 0)
    {
        // `names.nodename`, the host name, is never copied.
        uname = UnameFacts{.sysname = names.sysname, .release = names.release, .machine = names.machine};
    }
    return platform_facts(uname, read_os_release("/etc/os-release", "/usr/lib/os-release"));
}

} // namespace ben::shell
