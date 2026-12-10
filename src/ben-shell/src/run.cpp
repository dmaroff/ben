#include "ben/shell/run.hpp"

#include "bash_startup.hpp"
#include "bash_version.hpp"
#include "event_loop.hpp"
#include "integration_script.hpp"
#include "pty_writer.hpp"
#include "readline/line_access.hpp"
#include "session_dir.hpp"
#include "session_token.hpp"
#include "shell_session.hpp"
#include "signal_watcher.hpp"
#include "stop_signal.hpp"
#include "terminal.hpp"

#include <unistd.h>

#include <exception>
#include <iostream>
#include <optional>
#include <system_error>
#include <thread>

namespace ben::shell
{

namespace
{

// Ends the event queue and stops the reader threads. Declared after the threads, so it is
// destroyed before them, on every path: the threads, joined when destroyed, are then
// already on their way out, and none is left waiting on a full queue.
class ReaderShutdown
{
public:
    ReaderShutdown(EventQueue& events, const StopSignal& stop) : events_(events), stop_(stop)
    {
    }
    ReaderShutdown(const ReaderShutdown&) = delete;
    ReaderShutdown& operator=(const ReaderShutdown&) = delete;
    ~ReaderShutdown()
    {
        events_.close();
        stop_.raise();
    }

private:
    EventQueue& events_;
    const StopSignal& stop_;
};

// Writes `text` to standard output. The terminal may already be gone (SIGHUP), so failure
// is ignored.
void print(std::string_view text)
{
    while (!text.empty())
    {
        const ssize_t count = ::write(STDOUT_FILENO, text.data(), text.size());
        if (count <= 0)
        {
            return;
        }
        text.remove_prefix(static_cast<std::size_t>(count));
    }
}

// The core's part of the session: from the started bash to the end of its output. Returns
// whether the core left the cursor at the start of a line.
std::expected<bool, std::string> relay(const ShellSession& session, SessionToken token,
                                       const std::filesystem::path& pipe)
{
    std::expected<PtyWriter, IoError> pty_input = PtyWriter::start(session.master());
    if (!pty_input)
    {
        return std::unexpected(pty_input.error().message);
    }
    std::expected<StopSignal, IoError> stop = StopSignal::create();
    if (!stop)
    {
        return std::unexpected(stop.error().message);
    }
    EventQueue events(kEventCapacity);
    // The token now lives only in the core, inside `LineAccess`'s requests.
    Core core(std::move(*pty_input), STDOUT_FILENO, std::move(token), readline::LineAccess(pipe));

    std::jthread keyboard;
    std::jthread output;
    const ReaderShutdown shutdown(events, *stop);
    try
    {
        keyboard = start_keyboard_reader(STDIN_FILENO, events, stop->descriptor());
        output = start_output_reader(session.master(), events, stop->descriptor());
    }
    catch (const std::system_error& error)
    {
        return std::unexpected(std::string(error.what()));
    }

    // The core ends when bash's output ends: bash exited, or a shutdown signal stopped it.
    std::expected<void, IoError> result = core.run(events);
    if (!result)
    {
        return std::unexpected(result.error().message);
    }
    return core.at_line_start();
}

std::expected<void, std::string> run_session(const ChatSettings& settings)
{
    // First, so an unsupported bash leaves no session directory or token file behind, and
    // the terminal is never changed (PLAT-3).
    std::expected<BashVersion, BashVersionError> version = check_bash_version(std::string(kBash));
    if (!version)
    {
        return std::unexpected(to_string(version.error()));
    }

    std::expected<WindowSize, IoError> size = terminal_size();
    if (!size)
    {
        return std::unexpected(size.error().message);
    }

    // Holds the integration script, the command pipe and, until bash reads it, the token
    // file. Removed when this function returns, which is after bash has been stopped.
    std::expected<SessionDir, IoError> session_dir = SessionDir::create();
    if (!session_dir)
    {
        return std::unexpected(session_dir.error().message);
    }
    // Created new with mode 0600, never through an existing file or link (TMP-6).
    std::expected<std::filesystem::path, IoError> script =
        session_dir->create_private_file("readline-integration.bash", kIntegrationScript);
    if (!script)
    {
        return std::unexpected(script.error().message);
    }
    std::expected<std::filesystem::path, IoError> pipe = session_dir->create_pipe();
    if (!pipe)
    {
        return std::unexpected(pipe.error().message);
    }

    // A new secret for each session, so command output cannot imitate bash's messages. If it
    // cannot be generated or delivered, Ben stops here: bash is never started without it.
    std::expected<SessionToken, IoError> token = SessionToken::generate();
    if (!token)
    {
        return std::unexpected(token.error().message);
    }
    std::expected<std::filesystem::path, IoError> token_file = token->deliver(*session_dir);
    if (!token_file)
    {
        return std::unexpected(token_file.error().message);
    }

    const ChildCommand command = bash_command(*script, *pipe, *token_file, settings);
    // Declared after the session directory, so bash is stopped before the directory is
    // removed.
    std::expected<ShellSession, std::string> session = ShellSession::spawn(*size, command);
    if (!session)
    {
        return std::unexpected(session.error());
    }

    // Held until the core has ended, or until this function returns early, so the terminal
    // is restored either way.
    std::expected<RawModeGuard, IoError> enabled = RawModeGuard::enable();
    if (!enabled)
    {
        return std::unexpected(enabled.error().message);
    }
    std::optional<RawModeGuard> raw_mode(std::move(*enabled));

    std::optional<SignalWatcher> signals;
    if (std::expected<SignalWatcher, IoError> watcher = SignalWatcher::start(*session); watcher)
    {
        signals.emplace(std::move(*watcher));
    }
    else
    {
        std::cerr << "ben: window resizing is unavailable: " << watcher.error().message << std::endl;
    }

    std::expected<bool, std::string> at_line_start = relay(*session, std::move(*token), *pipe);
    if (!at_line_start)
    {
        return std::unexpected(at_line_start.error());
    }

    signals.reset();
    session->terminate();
    // After the terminal's mode is restored, so the message stays visible.
    raw_mode.reset();
    print(*at_line_start ? "Exiting Ben...\n" : "\nExiting Ben...\n");
    return {};
}

} // namespace

std::expected<void, std::string> run(const ChatSettings& settings)
{
    // Every resource is released by its destructor, so catching here, at the outermost
    // level, restores the terminal and stops bash even after an unexpected exception, such
    // as running out of memory.
    try
    {
        return run_session(settings);
    }
    catch (const std::exception& error)
    {
        return std::unexpected(std::string(error.what()));
    }
}

} // namespace ben::shell
