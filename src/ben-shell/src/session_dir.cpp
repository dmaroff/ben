#include "session_dir.hpp"

#include "random_hex.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <utility>

namespace ben::shell
{

namespace
{

// The number of random bytes in a directory name: 32 hex characters.
constexpr std::size_t kRandomNameBytes = 16;

// `TMPDIR` if set, otherwise `/tmp`.
std::filesystem::path temporary_directory()
{
    const char* value = std::getenv("TMPDIR");
    return value != nullptr ? std::filesystem::path(value) : std::filesystem::path("/tmp");
}

// Writes all of `contents` to `descriptor`, retrying after interruptions and short writes.
// Returns 0, or the `errno` of the write that failed.
int write_all(int descriptor, std::string_view contents)
{
    while (!contents.empty())
    {
        const ssize_t count = ::write(descriptor, contents.data(), contents.size());
        if (count < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return errno;
        }
        contents.remove_prefix(static_cast<std::size_t>(count));
    }
    return 0;
}

} // namespace

std::expected<SessionDir, IoError> SessionDir::create()
{
    std::expected<std::string, IoError> random = random_hex(kRandomNameBytes);
    if (!random)
    {
        return std::unexpected(IoError{
            .code = random.error().code,
            .message = "could not generate a name for the session directory: " + random.error().message,
        });
    }
    const std::string name = "ben-" + std::to_string(::getpid()) + "-" + *random;
    return create_in(temporary_directory(), name);
}

std::expected<SessionDir, IoError> SessionDir::create_in(const std::filesystem::path& parent, std::string_view name)
{
    std::filesystem::path path = parent / name;
    // `mkdir` never follows a link at the last component: an existing link fails with EEXIST.
    if (::mkdir(path.c_str(), 0700) != 0)
    {
        const IoError error = last_os_error();
        return std::unexpected(IoError{
            .code = error.code,
            .message = "could not create the private session directory " + path.string() + ": " + error.message,
        });
    }
    return SessionDir(std::move(path));
}

SessionDir::SessionDir(SessionDir&& other) noexcept : path_(std::exchange(other.path_, {}))
{
}

SessionDir& SessionDir::operator=(SessionDir&& other) noexcept
{
    if (this != &other)
    {
        remove();
        path_ = std::exchange(other.path_, {});
    }
    return *this;
}

SessionDir::~SessionDir()
{
    remove();
}

void SessionDir::remove()
{
    if (!path_.empty())
    {
        // `remove_all` removes links themselves, never what they point to. Failure is
        // ignored: there is nobody left to tell.
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
        path_.clear();
    }
}

std::expected<std::filesystem::path, IoError> SessionDir::create_private_file(std::string_view name,
                                                                              std::string_view contents) const
{
    std::filesystem::path path = path_ / name;
    // O_EXCL: fails if anything exists at the path, including a link, which is not followed.
    const int descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (descriptor < 0)
    {
        return std::unexpected(last_os_error());
    }
    const int write_error = write_all(descriptor, contents);
    ::close(descriptor);
    if (write_error != 0)
    {
        ::unlink(path.c_str());
        return std::unexpected(os_error(write_error));
    }
    return path;
}

std::expected<std::filesystem::path, IoError> SessionDir::create_pipe() const
{
    std::filesystem::path pipe = path_ / "commands.fifo";
    if (::mkfifo(pipe.c_str(), 0600) != 0)
    {
        return std::unexpected(last_os_error());
    }
    return pipe;
}

} // namespace ben::shell
