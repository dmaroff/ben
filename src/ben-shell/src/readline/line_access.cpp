#include "readline/line_access.hpp"

#include "file_descriptor.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>

namespace ben::shell::readline
{

namespace
{

std::string encode_hex(std::string_view text)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(text.size() * 2);
    for (const char character : text)
    {
        const auto byte = static_cast<unsigned char>(character);
        hex.push_back(kDigits[byte >> 4]);
        hex.push_back(kDigits[byte & 0x0f]);
    }
    return hex;
}

} // namespace

std::string to_string(const LineError& error)
{
    if (std::holds_alternative<line_error::Busy>(error))
    {
        return "another line request is pending";
    }
    if (const auto* not_sent = std::get_if<line_error::CommandNotSent>(&error))
    {
        return "the shell integration is unavailable: " + not_sent->error.message;
    }
    if (std::holds_alternative<line_error::KeyNotSent>(error))
    {
        return "the key could not be sent: bash's input is closed";
    }
    return "line requests are suspended for this session, after a request timed out";
}

std::expected<void, LineError> LineAccess::start_read(
    const SessionToken& token,
    const KeySender& keys,
    Clock::time_point now,
    Clock::duration timeout)
{
    return start(
        token,
        [](std::uint64_t request)
        {
            return "read " + std::to_string(request);
        },
        kReadTrigger, keys, now, timeout);
}

std::expected<void, LineError> LineAccess::start_replace(
    const SessionToken& token,
    const CommandLine& line,
    const KeySender& keys,
    Clock::time_point now,
    Clock::duration timeout)
{
    const std::string hex = encode_hex(line.text());
    return start(
        token,
        [&hex](std::uint64_t request)
        {
            return "replace " + std::to_string(request) + " " + hex;
        },
        kReplaceTrigger, keys, now, timeout);
}

std::expected<void, LineError> LineAccess::start_place(
    const SessionToken& token,
    std::string_view expected,
    const CommandLine& command,
    const KeySender& keys,
    Clock::time_point now,
    Clock::duration timeout,
    bool refinement)
{
    // Bash has no steady clock, so the expiry is on the system clock. Both are read now.
    const auto expiry = std::chrono::duration_cast<std::chrono::microseconds>(
        (std::chrono::system_clock::now() + timeout).time_since_epoch());
    const std::string fields =
        std::to_string(expiry.count()) + " " + encode_hex(expected) + " " + encode_hex(command.text());
    return start(
        token,
        [&fields, refinement](std::uint64_t request)
        {
            return std::string(refinement ? "refine " : "place ") + std::to_string(request) + " " + fields;
        },
        kReplaceTrigger, keys, now, timeout, true);
}

std::expected<void, LineError> LineAccess::start_shelf_place(
    const SessionToken& token,
    std::string_view expected,
    const CommandLine& command,
    std::string_view previous,
    const KeySender& keys,
    Clock::time_point now,
    Clock::duration timeout)
{
    const auto expiry = std::chrono::duration_cast<std::chrono::microseconds>(
        (std::chrono::system_clock::now() + timeout).time_since_epoch());
    std::string fields = std::to_string(expiry.count()) + " " + encode_hex(expected) + " " + encode_hex(command.text());
    if (!previous.empty())
    {
        fields += " " + encode_hex(previous);
    }
    return start(
        token,
        [&fields](std::uint64_t request)
        {
            return "shelf " + std::to_string(request) + " " + fields;
        },
        kReplaceTrigger, keys, now, timeout, true);
}

std::expected<void, LineError> LineAccess::start_recall(
    const SessionToken& token,
    std::string_view expected,
    const std::optional<CommandLine>& request,
    const KeySender& keys,
    Clock::time_point now,
    Clock::duration timeout)
{
    // An empty field would vanish between spaces, so `-` stands for it.
    const auto field = [](std::string_view text)
    {
        return text.empty() ? std::string("-") : encode_hex(text);
    };
    const auto expiry = std::chrono::duration_cast<std::chrono::microseconds>(
        (std::chrono::system_clock::now() + timeout).time_since_epoch());
    const std::string fields = std::to_string(expiry.count()) + " " + field(expected) + " " +
                               field(request ? request->text() : std::string_view{});
    return start(
        token,
        [&fields](std::uint64_t number)
        {
            return "recall " + std::to_string(number) + " " + fields;
        },
        kReplaceTrigger, keys, now, timeout, true);
}

std::optional<PlacementMessage> LineAccess::handle_placement(const AuthenticatedPayload& payload, Clock::time_point now)
{
    check_timeout(now);
    if (!pending_ || !pending_->placement)
    {
        return std::nullopt;
    }
    std::optional<PlacementMessage> message = parse_placement_message(payload);
    if (!message || message->request != pending_->request)
    {
        return std::nullopt;
    }
    pending_.reset();
    return message;
}

std::optional<BashLineMessage> LineAccess::handle_reply(const AuthenticatedPayload& payload, Clock::time_point now)
{
    check_timeout(now);
    if (!pending_ || pending_->placement)
    {
        return std::nullopt;
    }
    std::optional<BashLineMessage> message = parse_bash_line_message(payload);
    if (!message || message->request != pending_->request)
    {
        return std::nullopt;
    }
    pending_.reset();
    return message;
}

bool LineAccess::check_timeout(Clock::time_point now)
{
    if (pending_ && now >= pending_->deadline)
    {
        pending_.reset();
        suspended_ = true;
        return true;
    }
    return false;
}

std::optional<Clock::time_point> LineAccess::deadline() const
{
    if (!pending_)
    {
        return std::nullopt;
    }
    return pending_->deadline;
}

std::expected<void, LineError> LineAccess::start(
    const SessionToken& token,
    const std::function<std::string(std::uint64_t)>& command,
    std::string_view trigger,
    const KeySender& keys,
    Clock::time_point now,
    Clock::duration timeout,
    bool placement)
{
    if (suspended_)
    {
        return std::unexpected(line_error::Suspended{});
    }
    if (pending_)
    {
        return std::unexpected(line_error::Busy{});
    }
    ++last_request_;
    const std::uint64_t request = last_request_;
    std::expected<void, IoError> sent = send_command(token, command(request));
    if (!sent)
    {
        return std::unexpected(line_error::CommandNotSent{.error = std::move(sent.error())});
    }
    if (!keys(trigger))
    {
        suspended_ = true;
        return std::unexpected(line_error::KeyNotSent{});
    }
    pending_ = Pending{.request = request, .deadline = now + timeout, .placement = placement};
    return {};
}

std::expected<void, IoError> LineAccess::send_answer(const SessionToken& token, const Answer& answer) const
{
    return send_command(token, answer.command());
}

std::expected<void, IoError> LineAccess::send_command(const SessionToken& token, std::string_view command) const
{
    // Non-blocking: if bash is not reading the pipe, opening fails at once (ENXIO) instead
    // of waiting forever.
    const FileDescriptor pipe(::open(commands_.c_str(), O_WRONLY | O_APPEND | O_NONBLOCK | O_CLOEXEC));
    if (!pipe.is_open())
    {
        return std::unexpected(last_os_error());
    }
    // One write, so the line reaches the pipe whole: a pipe write of up to 4096 bytes is
    // never split or interleaved. A placement can be longer, up to about 24 KiB, but the core
    // is the pipe's only writer, and writes the whole line before it sends the key.
    const std::string line = std::string(token.as_hex()) + " " + std::string(command) + "\n";
    std::string_view rest = line;
    while (!rest.empty())
    {
        const ssize_t count = ::write(pipe.get(), rest.data(), rest.size());
        if (count < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return std::unexpected(last_os_error());
        }
        rest.remove_prefix(static_cast<std::size_t>(count));
    }
    return {};
}

} // namespace ben::shell::readline
