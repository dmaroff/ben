#include "bash_version.hpp"

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <cstring>
#include <format>
#include <optional>
#include <vector>

#include "file_descriptor.hpp"
#include "utf8.hpp"

extern char** environ;

namespace ben::shell
{

namespace
{

// Prints the major and minor version numbers, then the full version string.
constexpr const char* kPrintVersion =
    R"(printf '%s %s %s' "${BASH_VERSINFO[0]}" "${BASH_VERSINFO[1]}" "$BASH_VERSION")";

// The file actions of one posix_spawn call, destroyed on every path.
class SpawnFileActions
{
public:
    SpawnFileActions()
    {
        posix_spawn_file_actions_init(&actions_);
    }
    SpawnFileActions(const SpawnFileActions&) = delete;
    SpawnFileActions& operator=(const SpawnFileActions&) = delete;
    ~SpawnFileActions()
    {
        posix_spawn_file_actions_destroy(&actions_);
    }

    [[nodiscard]] posix_spawn_file_actions_t* get()
    {
        return &actions_;
    }

private:
    posix_spawn_file_actions_t actions_;
};

// The system's description of `error`, with its number: `No such file or directory (os error 2)`.
std::string describe(int error)
{
    return std::format("{} (os error {})", std::strerror(error), error);
}

// A decimal number: an optional `+`, then one or more
// digits, and nothing else; values above the maximum are refused.
std::optional<std::uint32_t> parse_number(std::string_view text)
{
    if (text.starts_with('+'))
    {
        text.remove_prefix(1);
    }
    if (text.empty())
    {
        return std::nullopt;
    }
    std::uint32_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size())
    {
        return std::nullopt;
    }
    return value;
}

} // namespace

std::string to_string(BashVersion version)
{
    return std::format("{}.{}", version.major, version.minor);
}

std::string to_string(const BashVersionError& error)
{
    if (std::holds_alternative<bash_version_error::NotFound>(error))
    {
        return std::format("bash was not found. Ben needs bash {} or later on PATH.", to_string(kMinimumBash));
    }
    if (const auto* could_not_run = std::get_if<bash_version_error::CouldNotRun>(&error))
    {
        return std::format("bash could not be started: {}", could_not_run->reason);
    }
    if (std::holds_alternative<bash_version_error::Unrecognized>(error))
    {
        return "could not determine the version of bash";
    }
    const auto& too_old = std::get<bash_version_error::TooOld>(error);
    return std::format("bash {} is too old. Ben needs bash {} or later. Install a newer bash and put it first on PATH.",
                       too_old.found, to_string(kMinimumBash));
}

std::expected<BashVersion, BashVersionError> check_bash_version(const std::string& program)
{
    int pipe_ends[2];
    // Close-on-exec, so bash inherits only the copy made for its standard output.
    if (pipe2(pipe_ends, O_CLOEXEC) != 0)
    {
        return std::unexpected(bash_version_error::CouldNotRun{.reason = describe(errno)});
    }
    FileDescriptor read_end{pipe_ends[0]};
    FileDescriptor write_end{pipe_ends[1]};

    SpawnFileActions actions;
    posix_spawn_file_actions_addopen(actions.get(), STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(actions.get(), write_end.get(), STDOUT_FILENO);
    posix_spawn_file_actions_addopen(actions.get(), STDERR_FILENO, "/dev/null", O_WRONLY, 0);

    // The environment, without BASH_ENV.
    std::vector<char*> environment;
    for (char** entry = environ; *entry != nullptr; ++entry)
    {
        if (!std::string_view(*entry).starts_with("BASH_ENV="))
        {
            environment.push_back(*entry);
        }
    }
    environment.push_back(nullptr);

    std::vector<std::string> arguments = {program, "--norc", "--noprofile", "-c", kPrintVersion};
    std::vector<char*> argv;
    for (std::string& argument : arguments)
    {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);

    pid_t child = 0;
    const int spawned = posix_spawnp(&child, program.c_str(), actions.get(), nullptr, argv.data(), environment.data());
    if (spawned == ENOENT)
    {
        return std::unexpected(bash_version_error::NotFound{});
    }
    if (spawned != 0)
    {
        return std::unexpected(bash_version_error::CouldNotRun{.reason = describe(spawned)});
    }
    // Only bash holds the write end now, so reading ends when bash exits.
    write_end.reset();

    std::string output;
    int read_error = 0;
    char buffer[4096];
    while (true)
    {
        const ssize_t count = ::read(read_end.get(), buffer, sizeof buffer);
        if (count > 0)
        {
            output.append(buffer, static_cast<std::size_t>(count));
        }
        else if (count == 0)
        {
            break;
        }
        else if (errno != EINTR)
        {
            read_error = errno;
            break;
        }
    }
    // Always wait, even after a read error, so bash never stays a zombie. Closing the read
    // end first means bash cannot block on a full pipe that nobody reads.
    read_end.reset();
    int status = 0;
    pid_t waited = 0;
    do
    {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited < 0)
    {
        return std::unexpected(bash_version_error::CouldNotRun{.reason = describe(errno)});
    }
    if (read_error != 0)
    {
        return std::unexpected(bash_version_error::CouldNotRun{.reason = describe(read_error)});
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
    {
        return std::unexpected(bash_version_error::Unrecognized{});
    }
    return evaluate_bash_version(to_utf8_lossy(output));
}

std::expected<BashVersion, BashVersionError> evaluate_bash_version(std::string_view output)
{
    // Three fields at most: the first two spaces split, the rest is the full version.
    const std::size_t first_space = output.find(' ');
    if (first_space == std::string_view::npos)
    {
        return std::unexpected(bash_version_error::Unrecognized{});
    }
    const std::size_t second_space = output.find(' ', first_space + 1);
    if (second_space == std::string_view::npos)
    {
        return std::unexpected(bash_version_error::Unrecognized{});
    }
    const std::optional<std::uint32_t> major = parse_number(output.substr(0, first_space));
    const std::optional<std::uint32_t> minor =
        parse_number(output.substr(first_space + 1, second_space - first_space - 1));
    if (!major || !minor)
    {
        return std::unexpected(bash_version_error::Unrecognized{});
    }
    const BashVersion version{.major = *major, .minor = *minor};
    if (version < kMinimumBash)
    {
        return std::unexpected(bash_version_error::TooOld{.found = std::string(output.substr(second_space + 1))});
    }
    return version;
}

} // namespace ben::shell
