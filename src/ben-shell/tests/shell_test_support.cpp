#include "shell_test_support.hpp"

#include "integration_script.hpp"

#include <gtest/gtest.h>

#include <poll.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <fstream>
#include <iterator>

namespace ben::shell::testing
{

std::chrono::milliseconds until(Clock::time_point deadline)
{
    return std::max(
        std::chrono::milliseconds(0), std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()));
}

std::filesystem::path make_home(const SessionDir& dir, const std::optional<std::string>& bashrc)
{
    const std::filesystem::path home = dir.path() / "home";
    std::filesystem::create_directory(home);
    if (bashrc)
    {
        std::ofstream(home / ".bashrc", std::ios::binary) << *bashrc;
    }
    return home;
}

ChildCommand bash_in(const std::filesystem::path& home)
{
    ChildCommand command = ChildCommand::inherit("bash");
    command.environment.insert_or_assign("HOME", home.string());
    return command;
}

void write_all(int descriptor, std::string_view bytes)
{
    const Clock::time_point deadline = Clock::now() + kWaitLimit;
    while (!bytes.empty())
    {
        const ssize_t count = ::write(descriptor, bytes.data(), bytes.size());
        if (count > 0)
        {
            bytes.remove_prefix(static_cast<std::size_t>(count));
            continue;
        }
        ASSERT_TRUE(count < 0 && (errno == EAGAIN || errno == EINTR)) << "write failed: " << errno;
        ASSERT_LT(Clock::now(), deadline) << "bash did not read its input";
        pollfd entry{.fd = descriptor, .events = POLLOUT, .revents = 0};
        ::poll(&entry, 1, 100);
    }
}

bool OutputReader::read_some(std::chrono::milliseconds remaining)
{
    if (ended_)
    {
        return false;
    }
    pollfd entry{.fd = descriptor_, .events = POLLIN, .revents = 0};
    if (::poll(&entry, 1, static_cast<int>(remaining.count())) <= 0)
    {
        return true;
    }
    std::array<char, 4096> buffer{};
    while (true)
    {
        const ssize_t count = ::read(descriptor_, buffer.data(), buffer.size());
        if (count > 0)
        {
            output_.append(buffer.data(), static_cast<std::size_t>(count));
            continue;
        }
        if (count < 0 && (errno == EAGAIN || errno == EINTR))
        {
            return true;
        }
        // End of file, or EIO: bash's side of the PTY is closed.
        ended_ = true;
        return false;
    }
}

bool OutputReader::wait_for(std::string_view text, std::chrono::milliseconds limit)
{
    const Clock::time_point deadline = Clock::now() + limit;
    while (output_.find(text) == std::string::npos)
    {
        if (Clock::now() >= deadline || !read_some(until(deadline)))
        {
            return output_.find(text) != std::string::npos;
        }
    }
    return true;
}

bool OutputReader::wait_for_end(std::chrono::milliseconds limit)
{
    const Clock::time_point deadline = Clock::now() + limit;
    while (read_some(until(deadline)))
    {
        if (Clock::now() >= deadline)
        {
            return false;
        }
    }
    return true;
}

void OutputReader::collect_for(std::chrono::milliseconds duration)
{
    const Clock::time_point deadline = Clock::now() + duration;
    while (Clock::now() < deadline && read_some(until(deadline)))
    {
    }
}

std::string read_file(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    EXPECT_TRUE(file.good()) << path << " should have been written";
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

namespace
{

constexpr WindowSize kTestSize{.rows = 24, .columns = 80};

} // namespace

void deliver_token(const SessionToken& token, const SessionDir& dir, ChildCommand& command)
{
    const std::expected<std::filesystem::path, IoError> path = token.deliver(dir);
    ASSERT_TRUE(path.has_value()) << "the token should be delivered";
    command.environment.insert_or_assign(std::string(kTokenFileEnvVar), path->string());
}

IntegratedBash::IntegratedBash(
    const std::optional<std::string>& bashrc,
    const Delivery& delivery,
    const std::optional<std::string>& hint_style)
    : dir_(SessionDir::create().value()), fifo_(dir_.create_pipe().value()), home_(make_home(dir_, bashrc)),
      token_(SessionToken::generate().value()), token_hex_(token_.as_hex()), line_access_(fifo_)
{
    const std::filesystem::path script =
        dir_.create_private_file("readline-integration.bash", kIntegrationScript).value();
    ChildCommand command = bash_in(home_);
    command.arguments = {"--init-file", script.string()};
    command.environment.insert_or_assign("BEN_COMMAND_FIFO", fifo_.string());
    command.environment.insert_or_assign("BEN_TEST_SESSION_DIR", dir_.path().string());
    command.environment.erase("BEN_HINT_SGR");
    // The AI shortcut is bound only by the tests that ask for it, through the core.
    command.environment.erase("BEN_AI_SHORTCUT");
    command.environment.erase("BEN_AI_SHORTCUT_NAME");
    if (hint_style)
    {
        command.environment.insert_or_assign("BEN_HINT_SGR", *hint_style);
    }
    delivery(token_, dir_, command);
    std::expected<ShellSession, std::string> session = ShellSession::spawn(kTestSize, command);
    if (!session)
    {
        ADD_FAILURE() << "bash should start: " << session.error();
        return;
    }
    session_.emplace(std::move(*session));
    EXPECT_TRUE(wait_for("$ ")) << "bash should show its prompt: " << shown_;
}

bool IntegratedBash::pump(std::chrono::milliseconds remaining)
{
    if (ended_ || !session_)
    {
        return false;
    }
    pollfd entry{.fd = session_->master(), .events = POLLIN, .revents = 0};
    if (::poll(&entry, 1, static_cast<int>(remaining.count())) <= 0)
    {
        return true;
    }
    std::array<char, 4096> buffer{};
    while (true)
    {
        const ssize_t count = ::read(session_->master(), buffer.data(), buffer.size());
        if (count > 0)
        {
            const std::string_view chunk(buffer.data(), static_cast<std::size_t>(count));
            raw_.append(chunk);
            readline::FilterOutput filtered = filter_.push(chunk);
            shown_ += filtered.display;
            for (std::string& payload : filtered.payloads)
            {
                payloads_.push_back(std::move(payload));
            }
            continue;
        }
        if (count < 0 && (errno == EAGAIN || errno == EINTR))
        {
            return true;
        }
        ended_ = true;
        return false;
    }
}

bool IntegratedBash::wait_for(std::string_view text, std::chrono::milliseconds limit)
{
    const Clock::time_point deadline = Clock::now() + limit;
    while (shown_.find(text) == std::string::npos)
    {
        if (Clock::now() >= deadline || !pump(until(deadline)))
        {
            return shown_.find(text) != std::string::npos;
        }
    }
    return true;
}

bool IntegratedBash::wait_for_raw(std::string_view bytes)
{
    const Clock::time_point deadline = Clock::now() + kWaitLimit;
    while (raw_.find(bytes) == std::string::npos)
    {
        if (Clock::now() >= deadline || !pump(until(deadline)))
        {
            return raw_.find(bytes) != std::string::npos;
        }
    }
    return true;
}

void IntegratedBash::collect_for(std::chrono::milliseconds duration)
{
    const Clock::time_point deadline = Clock::now() + duration;
    while (Clock::now() < deadline && pump(until(deadline)))
    {
    }
}

void IntegratedBash::type(std::string_view text)
{
    ASSERT_TRUE(session_.has_value());
    write_all(session_->master(), text);
}

std::optional<readline::BashLineMessage> IntegratedBash::wait_for_reply()
{
    while (const std::optional<readline::Clock::time_point> deadline = line_access_.deadline())
    {
        if (!payloads_.empty())
        {
            const std::string payload = std::move(payloads_.front());
            payloads_.pop_front();
            const std::optional<AuthenticatedPayload> authenticated = token_.authenticate(payload);
            if (authenticated)
            {
                std::optional<readline::BashLineMessage> reply =
                    line_access_.handle_reply(*authenticated, readline::Clock::now());
                if (reply)
                {
                    return reply;
                }
            }
            continue;
        }
        if (readline::Clock::now() >= *deadline || !pump(until(*deadline)))
        {
            // Timed out, or the output ended: either way the request is over.
            line_access_.check_timeout(*deadline);
        }
    }
    return std::nullopt;
}

std::optional<readline::PlacementMessage> IntegratedBash::wait_for_placement()
{
    while (const std::optional<readline::Clock::time_point> deadline = line_access_.deadline())
    {
        if (!payloads_.empty())
        {
            const std::string payload = std::move(payloads_.front());
            payloads_.pop_front();
            const std::optional<AuthenticatedPayload> authenticated = token_.authenticate(payload);
            if (authenticated)
            {
                std::optional<readline::PlacementMessage> reply =
                    line_access_.handle_placement(*authenticated, readline::Clock::now());
                if (reply)
                {
                    return reply;
                }
            }
            continue;
        }
        if (readline::Clock::now() >= *deadline || !pump(until(*deadline)))
        {
            line_access_.check_timeout(*deadline);
        }
    }
    return std::nullopt;
}

std::expected<std::optional<readline::PlacementMessage>, readline::LineError> IntegratedBash::place_line(
    std::string_view expected,
    const CommandLine& command,
    std::chrono::milliseconds timeout)
{
    const readline::KeySender keys = [this](std::string_view bytes)
    {
        type(bytes);
        return true;
    };
    std::expected<void, readline::LineError> started =
        line_access_.start_place(token_, expected, command, keys, readline::Clock::now(), timeout);
    if (!started)
    {
        return std::unexpected(started.error());
    }
    return wait_for_placement();
}

std::expected<std::optional<readline::BashLineMessage>, readline::LineError> IntegratedBash::read_line(
    std::chrono::milliseconds timeout)
{
    const readline::KeySender keys = [this](std::string_view bytes)
    {
        type(bytes);
        return true;
    };
    std::expected<void, readline::LineError> started =
        line_access_.start_read(token_, keys, readline::Clock::now(), timeout);
    if (!started)
    {
        return std::unexpected(started.error());
    }
    return wait_for_reply();
}

std::expected<std::optional<readline::BashLineMessage>, readline::LineError> IntegratedBash::replace_line(
    const CommandLine& line,
    std::chrono::milliseconds timeout)
{
    const readline::KeySender keys = [this](std::string_view bytes)
    {
        type(bytes);
        return true;
    };
    std::expected<void, readline::LineError> started =
        line_access_.start_replace(token_, line, keys, readline::Clock::now(), timeout);
    if (!started)
    {
        return std::unexpected(started.error());
    }
    return wait_for_reply();
}

Collected IntegratedBash::collect(std::chrono::milliseconds duration)
{
    collect_for(duration);
    Collected collected;
    while (!payloads_.empty())
    {
        const std::string payload = std::move(payloads_.front());
        payloads_.pop_front();
        const std::optional<AuthenticatedPayload> authenticated = token_.authenticate(payload);
        if (!authenticated)
        {
            ++collected.forged;
        }
        else if (const std::optional<readline::ShellMessage> message = readline::parse_shell_message(*authenticated))
        {
            collected.messages.push_back(*message);
        }
        else if (authenticated->fields().starts_with("submitted;"))
        {
            collected.lines.emplace_back(authenticated->fields());
        }
        else
        {
            collected.other.emplace_back(authenticated->fields());
        }
    }
    return collected;
}

std::optional<std::string> IntegratedBash::next_fields(std::chrono::milliseconds limit)
{
    const Clock::time_point deadline = Clock::now() + limit;
    while (true)
    {
        while (!payloads_.empty())
        {
            const std::string payload = std::move(payloads_.front());
            payloads_.pop_front();
            if (const std::optional<AuthenticatedPayload> authenticated = token_.authenticate(payload))
            {
                return std::string(authenticated->fields());
            }
        }
        if (Clock::now() >= deadline || !pump(until(deadline)))
        {
            if (payloads_.empty())
            {
                return std::nullopt;
            }
        }
    }
}

void IntegratedBash::send_answer(const readline::Answer& answer) const
{
    EXPECT_TRUE(line_access_.send_answer(token_, answer).has_value()) << "the answer should be written";
}

void IntegratedBash::write_to_pipe(std::string_view line) const
{
    // Bash holds the pipe open, so opening it does not block.
    std::ofstream pipe(fifo_, std::ios::app | std::ios::binary);
    pipe << line << '\n';
    EXPECT_TRUE(pipe.flush().good()) << "the line should fit in the pipe";
}

std::string IntegratedBash::read_home_file(std::string_view name) const
{
    return read_file(home_ / name);
}

} // namespace ben::shell::testing
