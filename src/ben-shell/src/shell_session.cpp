#include "shell_session.hpp"

#include <fcntl.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include <signal.h>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <thread>
#include <utility>
#include <vector>

namespace ben::shell
{

namespace
{

// How long bash has to exit after SIGHUP, checked every `kGracePeriodStep`.
constexpr int kGracePeriodChecks = 5;
constexpr std::chrono::milliseconds kGracePeriodStep{50};

// The attributes of one posix_spawn call, destroyed on every path.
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

    [[nodiscard]] posix_spawnattr_t* get()
    {
        return &attributes_;
    }

private:
    posix_spawnattr_t attributes_;
};

// The file actions of one posix_spawn call, destroyed on every path.
class SpawnFileActions
{
public:
    SpawnFileActions()
    {
        posix_spawn_file_actions_init(&actions_);
    }
    SpawnFileActions(const SpawnFileActions&) = delete;
    SpawnFileActions& operator=(const SpawnFileActions&) = delete;
    ~SpawnFileActions()
    {
        posix_spawn_file_actions_destroy(&actions_);
    }

    [[nodiscard]] posix_spawn_file_actions_t* get()
    {
        return &actions_;
    }

private:
    posix_spawn_file_actions_t actions_;
};

// Pointers to the strings in `strings`, ending with a null pointer, as `execve` takes them.
// The strings must outlive the result.
std::vector<char*> pointers(std::vector<std::string>& strings)
{
    std::vector<char*> result;
    result.reserve(strings.size() + 1);
    for (std::string& string : strings)
    {
        result.push_back(string.data());
    }
    result.push_back(nullptr);
    return result;
}

bool set_flag(int descriptor, int get, int set, int flag)
{
    const int flags = ::fcntl(descriptor, get);
    return flags != -1 && ::fcntl(descriptor, set, flags | flag) != -1;
}

} // namespace

std::expected<ShellSession, std::string> ShellSession::spawn(WindowSize size, const ChildCommand& command)
{
    int master_descriptor = -1;
    int slave_descriptor = -1;
    winsize window{.ws_row = size.rows, .ws_col = size.columns, .ws_xpixel = 0, .ws_ypixel = 0};
    if (::openpty(&master_descriptor, &slave_descriptor, nullptr, nullptr, &window) != 0)
    {
        return std::unexpected("failed to openpty: " + last_os_error().message);
    }
    FileDescriptor master(master_descriptor);
    // Ben's copy of bash's side. Bash opens its own by name; this one is closed on return,
    // so the PTY's output ends when bash, and every process it started, have closed theirs.
    const FileDescriptor slave(slave_descriptor);
    if (!set_flag(master.get(), F_GETFD, F_SETFD, FD_CLOEXEC) || !set_flag(slave.get(), F_GETFD, F_SETFD, FD_CLOEXEC))
    {
        return std::unexpected("failed to set close-on-exec: " + last_os_error().message);
    }
    char slave_name[256] = {};
    if (::ttyname_r(slave.get(), slave_name, sizeof slave_name) != 0)
    {
        return std::unexpected("failed to name the terminal: " + last_os_error().message);
    }

    const std::filesystem::path directory = resolve_directory(command);
    std::expected<std::filesystem::path, std::string> executable = resolve_executable(command, directory);
    if (!executable)
    {
        return std::unexpected(executable.error());
    }

    std::vector<std::string> arguments{command.program};
    arguments.insert(arguments.end(), command.arguments.begin(), command.arguments.end());
    std::vector<std::string> environment;
    for (const auto& [name, value] : command.environment)
    {
        environment.push_back(name + "=" + value);
    }
    std::vector<char*> argv = pointers(arguments);
    std::vector<char*> envp = pointers(environment);

    // Bash starts with default signal handling and nothing blocked, whatever Ben has set up,
    // in a new session.
    SpawnAttributes attributes;
    sigset_t defaults;
    sigemptyset(&defaults);
    for (const int signal : {SIGCHLD, SIGHUP, SIGINT, SIGQUIT, SIGTERM, SIGALRM, SIGPIPE})
    {
        sigaddset(&defaults, signal);
    }
    sigset_t nothing;
    sigemptyset(&nothing);
    posix_spawnattr_setsigdefault(attributes.get(), &defaults);
    posix_spawnattr_setsigmask(attributes.get(), &nothing);
#if defined(__APPLE__)
    // macOS has no `addclosefrom_np`: with this flag every descriptor the file actions below
    // do not name is closed instead, so bash gets only 0, 1 and 2, as on Linux.
    posix_spawnattr_setflags(
        attributes.get(),
        POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_CLOEXEC_DEFAULT);
#else
    posix_spawnattr_setflags(attributes.get(), POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
#endif

    // Opening the terminal by name in the new session, which has no controlling terminal
    // yet, makes it the controlling terminal. Every other descriptor is closed.
    SpawnFileActions actions;
#if defined(__APPLE__)
    // The POSIX name, which replaced `_np` in macOS 26.
    posix_spawn_file_actions_addchdir(actions.get(), directory.c_str());
#else
    posix_spawn_file_actions_addchdir_np(actions.get(), directory.c_str());
#endif
    posix_spawn_file_actions_addopen(actions.get(), STDIN_FILENO, slave_name, O_RDWR, 0);
    posix_spawn_file_actions_adddup2(actions.get(), STDIN_FILENO, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(actions.get(), STDIN_FILENO, STDERR_FILENO);
#if !defined(__APPLE__)
    posix_spawn_file_actions_addclosefrom_np(actions.get(), STDERR_FILENO + 1);
#endif

    pid_t pid = -1;
    const int spawned =
        ::posix_spawn(&pid, executable->c_str(), actions.get(), attributes.get(), argv.data(), envp.data());
    if (spawned != 0)
    {
        return std::unexpected(os_error(spawned).message);
    }
    ShellSession session(std::move(master), pid);
    if (!set_flag(session.master(), F_GETFL, F_SETFL, O_NONBLOCK))
    {
        return std::unexpected("failed to make the terminal non-blocking: " + last_os_error().message);
    }
    return session;
}

ShellSession::ShellSession(ShellSession&& other) noexcept
    : master_(std::move(other.master_)), pid_(std::exchange(other.pid_, -1))
{
}

ShellSession::~ShellSession()
{
    if (pid_ < 0)
    {
        return;
    }
    terminate();
    master_.reset();
    int status = 0;
    while (::waitpid(pid_, &status, 0) < 0 && errno == EINTR)
    {
    }
}

void ShellSession::resize(WindowSize size) const
{
    const winsize window{.ws_row = size.rows, .ws_col = size.columns, .ws_xpixel = 0, .ws_ypixel = 0};
    ::ioctl(master_.get(), TIOCSWINSZ, &window);
}

void ShellSession::terminate() const
{
    if (pid_ < 0 || ::kill(pid_, SIGHUP) != 0)
    {
        return;
    }
    for (int check = 0; check < kGracePeriodChecks; ++check)
    {
        if (check > 0)
        {
            std::this_thread::sleep_for(kGracePeriodStep);
        }
        if (has_exited())
        {
            return;
        }
    }
    ::kill(pid_, SIGKILL);
}

bool ShellSession::has_exited() const
{
    // WNOWAIT leaves the status to be collected by the destructor, so the process ID cannot
    // be reused by another process while this object may still signal it.
    siginfo_t info{};
    return ::waitid(P_PID, static_cast<id_t>(pid_), &info, WEXITED | WNOHANG | WNOWAIT) == 0 && info.si_pid == pid_;
}

} // namespace ben::shell
