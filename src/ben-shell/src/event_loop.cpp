#include "event_loop.hpp"

#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>

namespace ben::shell
{

namespace
{

// How a wait for input ended.
enum class Readiness
{
    Readable,
    Stopped,
};

// Waits until `descriptor` can be read, or `stop` is raised.
Readiness wait_readable(int descriptor, int stop)
{
    std::array<pollfd, 2> entries{
        pollfd{.fd = descriptor, .events = POLLIN, .revents = 0},
        pollfd{.fd = stop, .events = POLLIN, .revents = 0},
    };
    while (::poll(entries.data(), entries.size(), -1) < 0)
    {
        if (errno != EINTR)
        {
            return Readiness::Stopped;
        }
    }
    return (entries[1].revents & POLLIN) != 0 ? Readiness::Stopped : Readiness::Readable;
}

// How a read ended.
enum class ReadResult
{
    Data,
    // Nothing yet: wait and read again.
    Again,
    // End of input, or an error such as EIO, which a PTY reports once bash's side is closed.
    Ended,
};

ReadResult read_some(int descriptor, std::string& bytes, std::size_t limit)
{
    bytes.resize(limit);
    const ssize_t count = ::read(descriptor, bytes.data(), limit);
    if (count > 0)
    {
        bytes.resize(static_cast<std::size_t>(count));
        return ReadResult::Data;
    }
    bytes.clear();
    if (count < 0 && (errno == EINTR || errno == EAGAIN))
    {
        return ReadResult::Again;
    }
    return ReadResult::Ended;
}

void read_keyboard(int keyboard, EventQueue& events, int stop)
{
    std::string bytes;
    while (wait_readable(keyboard, stop) == Readiness::Readable)
    {
        const ReadResult result = read_some(keyboard, bytes, 1024);
        if (result == ReadResult::Ended)
        {
            return;
        }
        if (result == ReadResult::Data && !events.push(event::Input{.bytes = std::move(bytes)}))
        {
            return;
        }
    }
}

void read_output(int output, EventQueue& events, int stop)
{
    readline::MessageFilter filter;
    std::string bytes;
    while (true)
    {
        if (wait_readable(output, stop) == Readiness::Stopped)
        {
            return;
        }
        const ReadResult result = read_some(output, bytes, 4096);
        if (result == ReadResult::Ended)
        {
            break;
        }
        if (result == ReadResult::Data && !events.push(event::Output{.output = filter.push(bytes)}))
        {
            return;
        }
    }
    std::string rest = filter.finish();
    if (!rest.empty())
    {
        events.push(event::Output{.output = readline::FilterOutput{.display = std::move(rest), .payloads = {}}});
    }
    events.push(event::OutputClosed{});
}

} // namespace

std::jthread start_keyboard_reader(int keyboard, EventQueue& events, int stop)
{
    return std::jthread(read_keyboard, keyboard, std::ref(events), stop);
}

std::jthread start_output_reader(int output, EventQueue& events, int stop)
{
    return std::jthread(read_output, output, std::ref(events), stop);
}

Core::Core(PtyWriter pty, int screen, SessionToken token, readline::LineAccess line_access)
    : pty_(std::move(pty)), screen_(screen), token_(std::move(token)), line_access_(std::move(line_access))
{
}

std::expected<void, readline::LineError> Core::start_read(readline::Clock::duration timeout)
{
    return line_access_.start_read(
        token_,
        [this](std::string_view keys)
        {
            return pty_.send(keys);
        },
        readline::Clock::now(), timeout);
}

std::expected<void, IoError> Core::run(EventQueue& events)
{
    while (true)
    {
        // While a request is pending, wait no longer than its deadline.
        Event event;
        const PopStatus status = events.pop(event, line_access_.deadline());
        if (status == PopStatus::Closed)
        {
            break;
        }
        if (status == PopStatus::Value)
        {
            if (const auto* input = std::get_if<event::Input>(&event))
            {
                handle_input(input->bytes);
            }
            else if (const auto* output = std::get_if<event::Output>(&event))
            {
                std::expected<void, IoError> shown = display(output->output.display);
                if (!shown)
                {
                    return shown;
                }
                for (const std::string& payload : output->output.payloads)
                {
                    handle_payload(payload);
                }
            }
            else
            {
                if (line_access_.deadline())
                {
                    outcome_ = line_outcome::ShellExited{};
                }
                break;
            }
        }
        // After every event, not only when the wait times out: continuous output must not
        // postpone a timeout.
        if (line_access_.check_timeout(readline::Clock::now()))
        {
            outcome_ = line_outcome::TimedOut{};
        }
    }
    return {};
}

void Core::handle_input(const std::string& bytes)
{
    paste_.observe(bytes);
    if (!bytes.empty())
    {
        // Fails only once bash's input is closed, when its output is about to end too.
        pty_.send(bytes);
    }
}

std::expected<void, IoError> Core::display(const std::string& output)
{
    if (!output.empty())
    {
        last_displayed_ = output.back();
    }
    std::string_view rest = output;
    while (!rest.empty())
    {
        const ssize_t count = ::write(screen_, rest.data(), rest.size());
        if (count > 0)
        {
            rest.remove_prefix(static_cast<std::size_t>(count));
            continue;
        }
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0 && errno == EAGAIN)
        {
            pollfd entry{.fd = screen_, .events = POLLOUT, .revents = 0};
            ::poll(&entry, 1, -1);
            continue;
        }
        return std::unexpected(last_os_error());
    }
    return {};
}

bool Core::at_line_start() const
{
    return !last_displayed_ || *last_displayed_ == '\n';
}

void Core::handle_payload(const std::string& payload)
{
    const std::optional<AuthenticatedPayload> authenticated = token_.authenticate(payload);
    if (!authenticated)
    {
        return;
    }
    if (const std::optional<readline::ShellMessage> message = readline::parse_shell_message(*authenticated))
    {
        prompt_state_ = readline::state_after(*message);
    }
    else if (std::optional<readline::BashLineMessage> reply =
                 line_access_.handle_reply(*authenticated, readline::Clock::now()))
    {
        outcome_ = line_outcome::Line{.message = std::move(*reply)};
    }
}

} // namespace ben::shell
