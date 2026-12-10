#include "stop_signal.hpp"

#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cstdint>

namespace ben::shell
{

std::expected<StopSignal, IoError> StopSignal::create()
{
    const int descriptor = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (descriptor < 0)
    {
        return std::unexpected(last_os_error());
    }
    return StopSignal(FileDescriptor(descriptor));
}

void StopSignal::raise() const
{
    // Adds 1 to the counter. It can fail only if the counter would overflow, which would
    // take 2^64 calls, and the descriptor is readable either way.
    const std::uint64_t one = 1;
    [[maybe_unused]] const ssize_t written = ::write(descriptor_.get(), &one, sizeof one);
}

bool StopSignal::is_raised() const
{
    pollfd entry{.fd = descriptor_.get(), .events = POLLIN, .revents = 0};
    return ::poll(&entry, 1, 0) > 0 && (entry.revents & POLLIN) != 0;
}

} // namespace ben::shell
