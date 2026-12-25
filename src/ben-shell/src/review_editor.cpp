#include "review_editor.hpp"

#include "ben/shell/chat_settings.hpp"

#include "file_descriptor.hpp"
#include "io_error.hpp"
#include "prepared_context.hpp"
#include "random_hex.hpp"
#include "sensitive_data.hpp"
#include "session_dir.hpp"
#include "utf8.hpp"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <format>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

extern char** environ; // NOLINT(readability-redundant-declaration)

namespace ben::shell
{

namespace
{

using namespace std::chrono_literals;

constexpr std::chrono::milliseconds kPollInterval = 20ms;
// How long an editor that was asked to end may take before it is killed.
constexpr std::chrono::milliseconds kEndingGrace = 300ms;
// How many times a stopped editor is continued before it is ended: one that stops itself again
// and again is not an editor the user is using.
constexpr int kMaxStops = 50;

bool is_blank(std::string_view text)
{
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

bool executable_in(std::string_view path, std::string_view name)
{
    std::size_t begin = 0;
    while (begin <= path.size())
    {
        const std::size_t end = std::min(path.find(':', begin), path.size());
        const std::string_view directory = path.substr(begin, end - begin);
        begin = end + 1;
        if (directory.empty())
        {
            continue;
        }
        const std::filesystem::path candidate = std::filesystem::path(directory) / name;
        std::error_code ignored;
        if (std::filesystem::is_regular_file(candidate, ignored) && ::access(candidate.c_str(), X_OK) == 0)
        {
            return true;
        }
    }
    return false;
}

// Blocks SIGTTOU in this thread for as long as it lives. A process in the background of its
// terminal is stopped by SIGTTOU when it changes the foreground group, unless it blocks it.
class TerminalSignalsBlocked
{
public:
    TerminalSignalsBlocked()
    {
        sigset_t blocked;
        sigemptyset(&blocked);
        sigaddset(&blocked, SIGTTOU);
        pthread_sigmask(SIG_BLOCK, &blocked, &previous_);
    }
    TerminalSignalsBlocked(const TerminalSignalsBlocked&) = delete;
    TerminalSignalsBlocked& operator=(const TerminalSignalsBlocked&) = delete;
    ~TerminalSignalsBlocked()
    {
        pthread_sigmask(SIG_SETMASK, &previous_, nullptr);
    }

private:
    sigset_t previous_{};
};

bool give_terminal(int terminal, pid_t group)
{
    const TerminalSignalsBlocked blocked;
    return ::tcsetpgrp(terminal, group) == 0;
}

// How the terminal is lent to the editor: its original settings and foreground group while the
// editor runs, Ben's raw mode and foreground group again when this ends, on every path.
class TerminalLoan
{
public:
    // Fails if the terminal is Ben's controlling terminal but Ben is not in front of it.
    [[nodiscard]] static std::expected<TerminalLoan, std::string> start(const EditorTerminal& terminal)
    {
        TerminalLoan loan(terminal);
        const pid_t foreground = ::tcgetpgrp(terminal.input);
        if (foreground > 0)
        {
            if (foreground != ::getpgrp())
            {
                return std::unexpected("Not in front of the terminal: no editor");
            }
            loan.controlled_ = true;
        }
        if (terminal.modes != nullptr)
        {
            terminal.modes->use_original();
        }
        loan.active_ = true;
        return loan;
    }

    TerminalLoan(const TerminalLoan&) = delete;
    TerminalLoan& operator=(const TerminalLoan&) = delete;
    TerminalLoan(TerminalLoan&& other) noexcept
        : terminal_(other.terminal_), controlled_(other.controlled_), active_(std::exchange(other.active_, false))
    {
    }
    TerminalLoan& operator=(TerminalLoan&&) = delete;

    ~TerminalLoan()
    {
        if (!active_)
        {
            return;
        }
        if (controlled_)
        {
            give_terminal(terminal_.input, ::getpgrp());
        }
        if (terminal_.modes != nullptr)
        {
            terminal_.modes->use_raw();
        }
    }

    // Puts the editor's group in front of the terminal; true where there is no terminal to do it on.
    bool give_to(pid_t group) const
    {
        return !controlled_ || give_terminal(terminal_.input, group);
    }

private:
    explicit TerminalLoan(const EditorTerminal& terminal) : terminal_(terminal)
    {
    }

    EditorTerminal terminal_;
    bool controlled_ = false;
    bool active_ = false;
};

// The editor process and its group. Ended and collected when destroyed, so none is left behind.
class EditorProcess
{
public:
    explicit EditorProcess(pid_t pid) : pid_(pid)
    {
    }
    EditorProcess(const EditorProcess&) = delete;
    EditorProcess& operator=(const EditorProcess&) = delete;

    ~EditorProcess()
    {
        if (!collected_)
        {
            // A stopped process takes SIGHUP only once it is continued.
            ::kill(-pid_, SIGHUP);
            ::kill(-pid_, SIGCONT);
            const auto deadline = std::chrono::steady_clock::now() + kEndingGrace;
            int status = 0;
            while (::waitpid(pid_, &status, WNOHANG) == 0 && std::chrono::steady_clock::now() < deadline)
            {
                std::this_thread::sleep_for(5ms);
            }
            ::kill(-pid_, SIGKILL);
            while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR)
            {
            }
        }
    }

    [[nodiscard]] pid_t pid() const
    {
        return pid_;
    }

    void collected()
    {
        collected_ = true;
    }

private:
    pid_t pid_;
    bool collected_ = false;
};

class SpawnAttributes
{
public:
    SpawnAttributes()
    {
        posix_spawnattr_init(&attributes_);
    }
    SpawnAttributes(const SpawnAttributes&) = delete;
    SpawnAttributes& operator=(const SpawnAttributes&) = delete;
    ~SpawnAttributes()
    {
        posix_spawnattr_destroy(&attributes_);
    }
    posix_spawnattr_t* get()
    {
        return &attributes_;
    }

private:
    posix_spawnattr_t attributes_;
};

class SpawnActions
{
public:
    SpawnActions()
    {
        posix_spawn_file_actions_init(&actions_);
    }
    SpawnActions(const SpawnActions&) = delete;
    SpawnActions& operator=(const SpawnActions&) = delete;
    ~SpawnActions()
    {
        posix_spawn_file_actions_destroy(&actions_);
    }
    posix_spawn_file_actions_t* get()
    {
        return &actions_;
    }

private:
    posix_spawn_file_actions_t actions_;
};

// What a failure message calls the editor. The setting is named when the user chose the editor there.
// The shelf shows a message on one line of about 39 columns, so these are short: the ending, `not used`,
// must not be cut off.
std::string_view subject(const EditorRun& run)
{
    return run.configured ? "review-editor" : "Editor";
}

// Starts the editor in a group of its own, with the terminal as its standard streams and nothing
// else of Ben's descriptors. The program is started directly, found on PATH as a shell would find it,
// and the file is its last argument. No shell reads the command.
std::expected<pid_t, std::string> start_editor(const EditorRun& run, const std::filesystem::path& file)
{
    const EditorTerminal& terminal = run.terminal;
    std::expected<std::vector<std::string>, std::string> words = split_editor_command(run.command);
    if (!words)
    {
        return std::unexpected(std::format("{} is not a valid command: not used", subject(run)));
    }
    std::vector<std::string> arguments = std::move(*words);
    arguments.push_back(file.string());
    std::vector<char*> argv;
    for (std::string& argument : arguments)
    {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);

    // Default handling of every signal Ben or its terminal may have changed, nothing blocked.
    SpawnAttributes attributes;
    sigset_t defaults;
    sigemptyset(&defaults);
    for (const int signal : {SIGCHLD, SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGALRM, SIGPIPE, SIGTSTP, SIGTTIN, SIGTTOU})
    {
        sigaddset(&defaults, signal);
    }
    sigset_t nothing;
    sigemptyset(&nothing);
    posix_spawnattr_setsigdefault(attributes.get(), &defaults);
    posix_spawnattr_setsigmask(attributes.get(), &nothing);
    posix_spawnattr_setpgroup(attributes.get(), 0);
#if defined(__APPLE__)
    // macOS has no `addclosefrom_np`: with this flag every descriptor the file actions below
    // do not name is closed instead, so the editor gets only 0, 1 and 2, as on Linux.
    posix_spawnattr_setflags(
        attributes.get(),
        POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_CLOEXEC_DEFAULT);
#else
    posix_spawnattr_setflags(attributes.get(), POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
#endif

    SpawnActions actions;
    posix_spawn_file_actions_adddup2(actions.get(), terminal.input, STDIN_FILENO);
    posix_spawn_file_actions_adddup2(actions.get(), terminal.output, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(actions.get(), terminal.output, STDERR_FILENO);
#if !defined(__APPLE__)
    posix_spawn_file_actions_addclosefrom_np(actions.get(), STDERR_FILENO + 1);
#endif

    pid_t pid = -1;
    const int spawned = ::posix_spawnp(&pid, argv.front(), actions.get(), attributes.get(), argv.data(), environ);
    if (spawned == ENOENT || spawned == ENOTDIR)
    {
        return std::unexpected(std::format("{} not found: not used", subject(run)));
    }
    if (spawned == EACCES)
    {
        return std::unexpected(std::format("{} not executable: not used", subject(run)));
    }
    if (spawned != 0)
    {
        return std::unexpected(std::format("{} could not be started: not used", subject(run)));
    }
    return pid;
}

std::string describe_end(int status, const EditorRun& run)
{
    const std::string_view who = subject(run);
    if (WIFSIGNALED(status))
    {
        return run.configured ? std::format("{} signal {}: not used", who, WTERMSIG(status))
                              : std::format("{} ended by signal {}: not used", who, WTERMSIG(status));
    }
    const int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (code == 127)
    {
        return std::format("{} not found: not used", who);
    }
    if (code == 126)
    {
        return std::format("{} not executable: not used", who);
    }
    return run.configured ? std::format("{} exit {}: not used", who, code)
                          : std::format("{} failed (status {}): not used", who, code);
}

// Runs the editor on `file` until it ends. Stopped, it is continued at once.
std::expected<void, std::string> run_editor(const EditorRun& run, const std::filesystem::path& file)
{
    std::expected<TerminalLoan, std::string> loan = TerminalLoan::start(run.terminal);
    if (!loan)
    {
        return std::unexpected(loan.error());
    }
    std::expected<pid_t, std::string> started = start_editor(run, file);
    if (!started)
    {
        return std::unexpected(started.error());
    }
    EditorProcess editor(*started);
    // Both sides set the group, so it exists whichever runs first.
    ::setpgid(editor.pid(), editor.pid());
    loan->give_to(editor.pid());

    int stops = 0;
    bool ending = false;
    std::chrono::steady_clock::time_point kill_at{};
    while (true)
    {
        int status = 0;
        const pid_t result = ::waitpid(editor.pid(), &status, WNOHANG | WUNTRACED);
        if (result == editor.pid())
        {
            if (WIFSTOPPED(status))
            {
                // Ctrl+Z, or a read before the editor was in front. Ben's shell has no job to go back
                // to, so the editor is continued in front of the terminal at once.
                if (++stops > kMaxStops)
                {
                    ending = true;
                }
                loan->give_to(editor.pid());
                ::kill(-editor.pid(), SIGCONT);
                continue;
            }
            editor.collected();
            if (ending)
            {
                return std::unexpected(std::format("{} was ended: not used", subject(run)));
            }
            if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
            {
                return {};
            }
            return std::unexpected(describe_end(status, run));
        }
        if (result < 0 && errno != EINTR)
        {
            return std::unexpected(std::format("{} could not be waited for: not used", subject(run)));
        }
        if (!ending && run.should_stop && run.should_stop())
        {
            ending = true;
        }
        if (ending && kill_at == std::chrono::steady_clock::time_point{})
        {
            ::kill(-editor.pid(), SIGHUP);
            ::kill(-editor.pid(), SIGCONT);
            kill_at = std::chrono::steady_clock::now() + kEndingGrace;
        }
        else if (ending && std::chrono::steady_clock::now() >= kill_at)
        {
            ::kill(-editor.pid(), SIGKILL);
        }
        std::this_thread::sleep_for(kPollInterval);
    }
}

// The file's bytes, if it is a regular file of at most `kMaxEditedBytes`.
std::expected<std::string, std::string> read_saved(const std::filesystem::path& file)
{
    // Never through a link, and never blocking on something that is not a file.
    const FileDescriptor descriptor(::open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK));
    if (!descriptor.is_open())
    {
        return std::unexpected("Saved text could not be read: not used");
    }
    struct stat info{};
    if (::fstat(descriptor.get(), &info) != 0 || !S_ISREG(info.st_mode))
    {
        return std::unexpected("Saved text is not a file: not used");
    }
    const auto too_large = []
    {
        return std::unexpected(std::format("Text is over {} KiB: not used", kMaxEditedBytes / 1024));
    };
    if (info.st_size < 0 || static_cast<std::size_t>(info.st_size) > kMaxEditedBytes)
    {
        return too_large();
    }
    std::string bytes;
    char buffer[4096];
    while (true)
    {
        const ssize_t count = ::read(descriptor.get(), buffer, sizeof buffer);
        if (count < 0 && errno == EINTR)
        {
            continue;
        }
        if (count < 0)
        {
            return std::unexpected("Saved text could not be read: not used");
        }
        if (count == 0)
        {
            break;
        }
        bytes.append(buffer, static_cast<std::size_t>(count));
        if (bytes.size() > kMaxEditedBytes)
        {
            return too_large();
        }
    }
    return bytes;
}

} // namespace

EditorChoice choose_editor(
    std::string_view configured,
    std::string_view visual,
    std::string_view editor,
    std::string_view path)
{
    if (!is_blank(configured))
    {
        return {.command = std::string(configured), .configured = true};
    }
    if (!is_blank(visual))
    {
        return {.command = std::string(visual)};
    }
    if (!is_blank(editor))
    {
        return {.command = std::string(editor)};
    }
    return {.command = executable_in(path, "nano") ? "nano" : "vi"};
}

std::expected<std::string, std::string> edit_text(const EditorRun& run, std::string_view text)
{
    if (run.command.empty())
    {
        return std::unexpected("Editor is not set up: not used");
    }
    std::expected<std::string, IoError> suffix = random_hex(8);
    if (!suffix)
    {
        return std::unexpected("Editor file could not be named: not used");
    }
    // Everything the editor leaves beside the file goes with the directory, when this returns.
    std::expected<SessionDir, IoError> directory = SessionDir::create_in(run.directory, "review-" + *suffix);
    if (!directory)
    {
        return std::unexpected("Editor directory not made: not used");
    }
    std::expected<std::filesystem::path, IoError> file = directory->create_private_file("context.txt", text);
    if (!file)
    {
        return std::unexpected("Editor file not made: not used");
    }
    if (std::expected<void, std::string> ran = run_editor(run, *file); !ran)
    {
        return std::unexpected(ran.error());
    }
    return read_saved(*file);
}

std::expected<EditedText, std::string> prepare_edited_text(std::string_view saved)
{
    const std::string limit = std::format("{} KiB", kMaxEditedBytes / 1024);
    if (saved.size() > kMaxEditedBytes)
    {
        return std::unexpected(std::format("Text is over {}: not used", limit));
    }
    // Strictly: a byte that is not UTF-8 is never guessed at or replaced, as the context is sent as is.
    for (std::size_t offset = 0; offset < saved.size();)
    {
        const std::optional<DecodedCharacter> character = decode_utf8(saved, offset);
        if (!character)
        {
            return std::unexpected("Text is not valid UTF-8: not used");
        }
        offset += character->size;
    }
    EditedText edited;
    const std::string cleaned = clean_for_context(saved, edited.removed_characters);
    Redaction redacted = redact_sensitive(cleaned);
    edited.redactions = redacted.count;
    edited.text = std::move(redacted.text);
    if (edited.text.size() > kMaxEditedBytes)
    {
        return std::unexpected(std::format("Prepared text is over {}: not used", limit));
    }
    if (is_blank(edited.text))
    {
        return std::unexpected("Text is empty: not used");
    }
    return edited;
}

} // namespace ben::shell
