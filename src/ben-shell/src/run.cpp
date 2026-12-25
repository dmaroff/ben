#include "ben/shell/run.hpp"

#include "ben/shell/fingerprint.hpp"

#include "bash_startup.hpp"
#include "bash_version.hpp"
#include "event_loop.hpp"
#include "integration_script.hpp"
#include "pty_writer.hpp"
#include "readline/line_access.hpp"
#include "review_editor.hpp"
#include "session_dir.hpp"
#include "session_token.hpp"
#include "shell_session.hpp"
#include "signal_watcher.hpp"
#include "stop_signal.hpp"
#include "terminal.hpp"

#include "ben/ai.hpp"
#include "ben/anthropic.hpp"

#include <unistd.h>

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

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

// Who answers the AI shortcut's requests: the provider the settings name. It is created
// before the event queue and the core, so it outlives both, and the core's workers with them.
//
// A model chosen in the model dialog gets a provider of its own. The ones it replaces are
// kept until the session ends, so a question sent before the change finishes with the
// provider, and the model, it was sent to.
class SessionProvider
{
public:
    explicit SessionProvider(const ChatSettings& settings) : api_key_(settings.api_key)
    {
        if (settings.provider == ChatProvider::Local)
        {
            local_.emplace();
        }
        else
        {
            anthropic_.push_back(
                std::make_unique<ai::AnthropicProvider>(settings.api_key, settings.model, ai::kDefaultMaxTokens));
        }
    }
    SessionProvider(const SessionProvider&) = delete;
    SessionProvider& operator=(const SessionProvider&) = delete;

    // The current provider.
    [[nodiscard]] const ai::Provider* get() const
    {
        if (!anthropic_.empty())
        {
            return anthropic_.back().get();
        }
        if (local_)
        {
            return &*local_;
        }
        return nullptr;
    }

    // Ends a request in progress, so the core's workers return promptly. The local stand-in
    // has nothing to stop: it answers after its one-second pause.
    void stop()
    {
        for (const std::unique_ptr<ai::AnthropicProvider>& provider : anthropic_)
        {
            provider->stop();
        }
    }

    // A provider for `model`, which answers from now on; null for the local stand-in, which
    // has no model.
    [[nodiscard]] const ai::Provider* use_model(const std::string& model)
    {
        if (anthropic_.empty())
        {
            return nullptr;
        }
        anthropic_.push_back(std::make_unique<ai::AnthropicProvider>(api_key_, model, ai::kDefaultMaxTokens));
        return anthropic_.back().get();
    }

private:
    std::optional<ai::ApiKey> api_key_;
    std::optional<ai::LocalStandIn> local_;
    // The current provider last. Not moved, as the core's workers may be using any of them.
    std::vector<std::unique_ptr<ai::AnthropicProvider>> anthropic_;
};

// Stops the provider's requests. Declared after the core, so it is destroyed just before
// the core, on every path: the core then restores the screen and joins a worker that is
// already returning, instead of waiting up to two minutes for Anthropic.
class ProviderShutdown
{
public:
    explicit ProviderShutdown(SessionProvider& provider) : provider_(provider)
    {
    }
    ProviderShutdown(const ProviderShutdown&) = delete;
    ProviderShutdown& operator=(const ProviderShutdown&) = delete;
    ~ProviderShutdown()
    {
        provider_.stop();
    }

private:
    SessionProvider& provider_;
};

// What the model dialog's border is drawn with, from Ben's locale, which bash inherits.
Charset dialog_charset()
{
    const auto variable = [](const char* name)
    {
        const char* value = std::getenv(name);
        return std::string_view(value != nullptr ? value : "");
    };
    return locale_charset(variable("LC_ALL"), variable("LC_CTYPE"), variable("LANG"));
}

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
//
// The order of the declarations is the order of shutdown, in reverse: the reader threads stop
// and the queue closes, then the provider is stopped, then the core restores the screen and
// joins its worker, and only then are the queue and the provider destroyed.
std::expected<bool, std::string> relay(
    const ShellSession& session,
    SessionToken token,
    const std::filesystem::path& pipe,
    const ChatSettings& settings,
    const ModelEditing& editing,
    EventQueue& events,
    const std::optional<ShelfAppearance>& shelf,
    const std::filesystem::path& session_directory,
    const RawModeGuard& raw_mode)
{
    SessionProvider provider(settings);
    // Declared before the core and the reader thread, which use it, and so destroyed after both.
    KeyboardGate keyboard_gate;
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
    // The token now lives only in the core, inside `LineAccess`'s requests.
    Core core(std::move(*pty_input), STDOUT_FILENO, std::move(token), readline::LineAccess(pipe));
    // The AI shortcut's requests are answered by the chosen provider, on the core's workers. Its replies come back
    // through the same queue as everything else.
    if (const ai::Provider* chosen = provider.get())
    {
        core.set_assistant(Assistant{.provider = chosen, .replies = events});
    }
    core.set_ai_shortcut(settings.ai_shortcut);
    core.set_command_insert_delay(settings.command_insert_delay);
    core.set_charset(dialog_charset());
    core.set_model_session(
        ModelSession{
            .settings = settings,
            .editing = editing,
            .use_model =
                [&provider](const std::string& model)
            {
                return provider.use_model(model);
            },
            .events = events,
            .charset = dialog_charset(),
        });
    // The platform facts, read once for the session (FP-4). Set before the core runs, so
    // Bash's version report, which reaches the core through the event queue, completes it.
    core.set_machine_fingerprint(ai::MachineFingerprint(collect_platform_facts()));
    // The session's in-memory history (D-44). Without it the shell works as before: nothing is
    // recorded (SH-9).
    if (std::expected<SessionHistory, std::string> history = SessionHistory::open(); history)
    {
        core.set_session_history(std::move(*history));
    }
    core.set_pty_resize(
        [&session](WindowSize size)
        {
            session.resize(size);
        });
    if (shelf)
    {
        core.enable_shelf(
            *shelf, ShelfOptions{
                        .focus_shortcut = settings.focus_shortcut,
                        .dismiss_key = settings.shelf_dismiss_key,
                        .rows = settings.shelf_height});
    }
    core.set_conversation_limit(settings.conversation_limit);
    // Review in the user's editor (S6e): the editor is lent the terminal, and the keyboard reader is held.
    const auto variable = [](const char* name)
    {
        const char* value = std::getenv(name);
        return std::string_view(value != nullptr ? value : "");
    };
    // The `review-editor` setting comes before the environment, and nothing replaces it if it fails.
    const EditorChoice editor =
        choose_editor(settings.review_editor.value_or(""), variable("VISUAL"), variable("EDITOR"), variable("PATH"));
    core.set_review_editor(
        ReviewEditorSetup{
            .command = editor.command,
            .configured = editor.configured,
            .directory = session_directory,
            .terminal = EditorTerminal{.input = raw_mode.descriptor(), .output = STDOUT_FILENO, .modes = &raw_mode},
            .keyboard = &keyboard_gate,
            .shell_gone = [&session]
            {
                return session.has_exited();
            }});
    const ProviderShutdown provider_shutdown(provider);

    std::jthread keyboard;
    std::jthread output;
    const ReaderShutdown shutdown(events, *stop);
    try
    {
        keyboard = start_keyboard_reader(STDIN_FILENO, events, stop->descriptor(), &keyboard_gate);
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

std::expected<void, std::string> run_session(const ChatSettings& settings, const ModelEditing& editing)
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

    // A dumb terminal cannot show the AI shelf. Whether another can is found at the first
    // prompt (SHF-14).
    const char* terminal = std::getenv("TERM");
    const bool shelf =
        terminal != nullptr && !std::string_view(terminal).empty() && std::string_view(terminal) != "dumb";
    const ChildCommand command = bash_command(*script, *pipe, *token_file, settings, shelf);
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

    if (shelf)
    {
        install_terminal_reset(STDOUT_FILENO);
    }
    // Declared before the watcher, which posts to it until it is destroyed.
    EventQueue events(kEventCapacity);
    std::optional<SignalWatcher> signals;
    if (std::expected<SignalWatcher, IoError> watcher = SignalWatcher::start(
            *session,
            [&events]
            {
                events.push(event::Resized{});
            });
        watcher)
    {
        signals.emplace(std::move(*watcher));
    }
    else
    {
        std::cerr << "ben: window resizing is unavailable: " << watcher.error().message << std::endl;
    }

    std::expected<bool, std::string> at_line_start = relay(
        *session, std::move(*token), *pipe, settings, editing, events,
        shelf ? std::optional(ShelfAppearance{.colors = separator_colors(settings.shelf_focus_color, command)})
              : std::nullopt,
        session_dir->path(), *raw_mode);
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

std::expected<void, std::string> check_bash()
{
    std::expected<BashVersion, BashVersionError> version = check_bash_version(std::string(kBash));
    if (!version)
    {
        return std::unexpected(to_string(version.error()));
    }
    return {};
}

std::expected<void, std::string> run(const ChatSettings& settings, const ModelEditing& editing)
{
    // Every resource is released by its destructor, so catching here, at the outermost
    // level, restores the terminal and stops bash even after an unexpected exception, such
    // as running out of memory.
    try
    {
        return run_session(settings, editing);
    }
    catch (const std::exception& error)
    {
        return std::unexpected(std::string(error.what()));
    }
}

} // namespace ben::shell
