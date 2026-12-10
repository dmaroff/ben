#include "pty_writer.hpp"

#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <system_error>

namespace ben::shell
{

namespace
{

// The thread: writes each queued string to `descriptor` until the queue is closed, a write
// fails, or `stop` is raised.
void write_queued(int descriptor, int stop, Queue<std::string>& queue)
{
    std::array<pollfd, 2> entries{
        pollfd{.fd = descriptor, .events = POLLOUT, .revents = 0},
        pollfd{.fd = stop, .events = POLLIN, .revents = 0},
    };
    std::string bytes;
    while (queue.pop(bytes) == PopStatus::Value)
    {
        std::string_view rest = bytes;
        while (!rest.empty())
        {
            const ssize_t count = ::write(descriptor, rest.data(), rest.size());
            if (count > 0)
            {
                rest.remove_prefix(static_cast<std::size_t>(count));
                continue;
            }
            if (count < 0 && errno == EINTR)
            {
                continue;
            }
            if (count < 0 && errno != EAGAIN)
            {
                // Bash's input is gone. Later sends fail, so callers can tell.
                queue.close();
                return;
            }
            // Full: wait until bash reads, or until the writer is stopped.
            if (::poll(entries.data(), entries.size(), -1) < 0 && errno != EINTR)
            {
                queue.close();
                return;
            }
            if ((entries[1].revents & POLLIN) != 0)
            {
                return;
            }
        }
    }
}

} // namespace

std::expected<PtyWriter, IoError> PtyWriter::start(int descriptor)
{
    std::expected<StopSignal, IoError> stop = StopSignal::create();
    if (!stop)
    {
        return std::unexpected(stop.error());
    }
    PtyWriter writer(std::move(*stop));
    try
    {
        writer.thread_ = std::jthread(write_queued, descriptor, writer.stop_.descriptor(), std::ref(*writer.queue_));
    }
    catch (const std::system_error& error)
    {
        return std::unexpected(IoError{.code = error.code(), .message = error.what()});
    }
    return writer;
}

PtyWriter::~PtyWriter()
{
    if (thread_.joinable())
    {
        queue_->close();
        stop_.raise();
        thread_.join();
    }
}

bool PtyWriter::send(std::string_view bytes)
{
    return queue_ != nullptr && queue_->push(std::string(bytes));
}

} // namespace ben::shell
