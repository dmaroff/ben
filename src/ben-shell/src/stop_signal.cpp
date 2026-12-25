#include "stop_signal.hpp"

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/eventfd.h>
#endif

#include <cstdint>

namespace ben::shell
{

std::expected<StopSignal, IoError> StopSignal::create()
{
#if defined(__linux__)
    const int descriptor = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (descriptor < 0)
    {
        return std::unexpected(last_os_error());
    }
    return StopSignal(FileDescriptor(descriptor), FileDescriptor());
#else
    int ends[2] = {-1, -1};
    if (::pipe2(ends, O_CLOEXEC | O_NONBLOCK) != 0)
    {
        return std::unexpected(last_os_error());
    }
    return StopSignal(FileDescriptor(ends[0]), FileDescriptor(ends[1]));
#endif
}

void StopSignal::raise() const
{
#if defined(__linux__)
    // Adds 1 to the counter. It can fail only if the counter would overflow, which would
    // take 2^64 calls, and the descriptor is readable either way.
    const std::uint64_t one = 1;
    [[maybe_unused]] const ssize_t written = ::write(descriptor_.get(), &one, sizeof one);
#else
    // One byte into the pipe. It can fail only when the pipe is full, after thousands of
    // calls, and the read end is readable either way.
    const char one = 1;
    [[maybe_unused]] const ssize_t written = ::write(raise_end_.get(), &one, sizeof one);
#endif
}

bool StopSignal::is_raised() const
{
    pollfd entry{.fd = descriptor_.get(), .events = POLLIN, .revents = 0};
    return ::poll(&entry, 1, 0) > 0 && (entry.revents & POLLIN) != 0;
}

} // namespace ben::shell
