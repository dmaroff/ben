#include "child_command.hpp"

#include "ben/ai.hpp"

#include <pwd.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <format>
#include <system_error>

extern char** environ;

namespace ben::shell
{

namespace
{

// The account's passwd entry, or null.
const passwd* account()
{
    return ::getpwuid(::getuid());
}

// The user's login shell if it is executable, otherwise `/bin/sh`.
std::string login_shell()
{
    const passwd* entry = account();
    if (entry != nullptr && entry->pw_shell != nullptr)
    {
        const std::string shell = entry->pw_shell;
        if (ben::ai::is_valid_utf8(shell) && ::access(shell.c_str(), X_OK) == 0)
        {
            return shell;
        }
    }
    return "/bin/sh";
}

bool is_existing_directory(const std::filesystem::path& path)
{
    std::error_code ignored;
    return std::filesystem::is_directory(path, ignored);
}

// Whether `path` starts with `.` or `..`, so it names a file relative to the directory
// rather than a program to look up.
bool is_directory_relative(const std::filesystem::path& path)
{
    const auto first = path.begin();
    return first != path.end() && (*first == "." || *first == "..");
}

#if !defined(__GLIBC__)
// The name of each error `access` can report, where the C library has no
// `strerrorname_np` (glibc's), or `nullptr`.
const char* error_name(int error)
{
    switch (error)
    {
        case EACCES:
            return "EACCES";
        case EFAULT:
            return "EFAULT";
        case EINVAL:
            return "EINVAL";
        case EIO:
            return "EIO";
        case ELOOP:
            return "ELOOP";
        case ENAMETOOLONG:
            return "ENAMETOOLONG";
        case ENOENT:
            return "ENOENT";
        case ENOMEM:
            return "ENOMEM";
        case ENOTDIR:
            return "ENOTDIR";
        case EPERM:
            return "EPERM";
        case EROFS:
            return "EROFS";
        case ETXTBSY:
            return "ETXTBSY";
        default:
            return nullptr;
    }
}
#endif

// `ENOENT: No such file or directory`.
std::string describe_errno(int error)
{
#if defined(__GLIBC__)
    const char* name = ::strerrorname_np(error);
#else
    const char* name = error_name(error);
#endif
    return std::format("{}: {}", name != nullptr ? name : "UnknownErrno", std::strerror(error));
}

// `value` in double quotes, with quotes and backslashes escaped.
std::string quoted(std::string_view value)
{
    std::string result = "\"";
    for (const char character : value)
    {
        if (character == '"' || character == '\\')
        {
            result.push_back('\\');
        }
        result.push_back(character);
    }
    result.push_back('"');
    return result;
}

} // namespace

ChildCommand ChildCommand::inherit(std::string program)
{
    ChildCommand command;
    command.program = std::move(program);
    for (char** entry = environ; *entry != nullptr; ++entry)
    {
        const std::string_view variable(*entry);
        // A name is never empty, so the separator is searched for after the first byte.
        const std::size_t separator = variable.find('=', 1);
        if (separator == std::string_view::npos)
        {
            continue;
        }
        command.environment.insert_or_assign(
            std::string(variable.substr(0, separator)), std::string(variable.substr(separator + 1)));
    }
    if (!command.environment.contains("SHELL"))
    {
        command.environment.emplace("SHELL", login_shell());
    }
    return command;
}

std::optional<std::string_view> ChildCommand::environment_value(std::string_view name) const
{
    const auto found = environment.find(name);
    if (found == environment.end())
    {
        return std::nullopt;
    }
    return found->second;
}

std::filesystem::path resolve_directory(const ChildCommand& command)
{
    if (command.directory && is_existing_directory(*command.directory))
    {
        return *command.directory;
    }
    const std::optional<std::string_view> home = command.environment_value("HOME");
    if (home && ben::ai::is_valid_utf8(*home))
    {
        return std::filesystem::path(*home);
    }
    const passwd* entry = account();
    if (entry == nullptr || entry->pw_dir == nullptr)
    {
        return "/";
    }
    return entry->pw_dir;
}

std::expected<std::filesystem::path, std::string> resolve_executable(
    const ChildCommand& command,
    const std::filesystem::path& directory)
{
    const std::filesystem::path program(command.program);
    if (program.is_absolute())
    {
        if (is_existing_directory(program))
        {
            return std::unexpected(std::format("Unable to spawn {} because it is a directory", program.string()));
        }
        if (::access(program.c_str(), X_OK) != 0)
        {
            const std::string reason = describe_errno(errno);
            if (::access(program.c_str(), F_OK) == 0)
            {
                return std::unexpected(
                    std::format("Unable to spawn {} because it is not executable ({})", program.string(), reason));
            }
            return std::unexpected(
                std::format(
                    "Unable to spawn {} because it doesn't exist on the filesystem ({})", program.string(), reason));
        }
        return program;
    }

    if (is_directory_relative(program))
    {
        const std::filesystem::path candidate = directory / program;
        if (is_existing_directory(candidate))
        {
            return std::unexpected(std::format("Unable to spawn {} because it is a directory", candidate.string()));
        }
        if (::access(candidate.c_str(), X_OK) == 0)
        {
            return candidate;
        }
        if (::access(candidate.c_str(), F_OK) == 0)
        {
            return std::unexpected(std::format("Unable to spawn {} because it is not executable", candidate.string()));
        }
        return std::unexpected(std::format("Unable to spawn {} because it does not exist", candidate.string()));
    }

    std::vector<std::string> errors;
    const std::optional<std::string_view> path = command.environment_value("PATH");
    if (path)
    {
        std::size_t start = 0;
        while (true)
        {
            const std::size_t end = path->find(':', start);
            const std::string_view entry = path->substr(start, end == std::string_view::npos ? end : end - start);
            const std::filesystem::path candidate = directory / std::filesystem::path(entry) / program;
            if (is_existing_directory(candidate))
            {
                errors.push_back(std::format("{} exists but is a directory", candidate.string()));
            }
            else if (::access(candidate.c_str(), X_OK) == 0)
            {
                return candidate;
            }
            else if (::access(candidate.c_str(), F_OK) == 0)
            {
                errors.push_back(std::format("{} exists but is not executable", candidate.string()));
            }
            if (end == std::string_view::npos)
            {
                break;
            }
            start = end + 1;
        }
        errors.push_back("No viable candidates found in PATH " + quoted(*path));
    }
    else
    {
        errors.emplace_back("Unable to resolve the PATH");
    }
    std::string message = std::format("Unable to spawn {} because:\n", program.string());
    for (std::size_t index = 0; index < errors.size(); ++index)
    {
        message += index == 0 ? errors[index] : ".\n" + errors[index];
    }
    return std::unexpected(message);
}

} // namespace ben::shell
