// Helpers for tests that run bash in a PTY. Test-only.
//
// Every bash started here gets a home directory of its own, inside a temporary session
// directory, so it never reads the user's startup files or writes their history, however
// the tests are run.

#pragma once

#include "child_command.hpp"
#include "readline/filter.hpp"
#include "readline/line_access.hpp"
#include "readline/message.hpp"
#include "readline/prompt.hpp"
#include "session_dir.hpp"
#include "session_token.hpp"
#include "shell_session.hpp"

#include <chrono>
#include <deque>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell::testing
{

// How long a test waits for bash before it fails.
inline constexpr std::chrono::seconds kWaitLimit{10};

using Clock = std::chrono::steady_clock;

// The time left until `deadline`, never negative.
std::chrono::milliseconds until(Clock::time_point deadline);

// Creates `home` in `dir`, with a `.bashrc` holding `bashrc` if one is given, and returns
// its path.
std::filesystem::path make_home(const SessionDir& dir, const std::optional<std::string>& bashrc);

// `bash` with this process's environment and `HOME` set to `home`.
ChildCommand bash_in(const std::filesystem::path& home);

// Writes all of `bytes` to the non-blocking descriptor `descriptor`.
void write_all(int descriptor, std::string_view bytes);

// Reads a non-blocking descriptor, keeping everything read.
class OutputReader
{
public:
    explicit OutputReader(int descriptor) : descriptor_(descriptor)
    {
    }

    // Reads until `text` has appeared in the output, or `limit` passes.
    bool wait_for(std::string_view text, std::chrono::milliseconds limit = kWaitLimit);

    // Reads until the output ends (end of file or EIO), or `limit` passes.
    bool wait_for_end(std::chrono::milliseconds limit = kWaitLimit);

    // Reads whatever arrives within `duration`.
    void collect_for(std::chrono::milliseconds duration);

    [[nodiscard]] const std::string& output() const
    {
        return output_;
    }

private:
    // Reads what is available within `remaining`. Returns false once the output has ended.
    bool read_some(std::chrono::milliseconds remaining);

    int descriptor_;
    std::string output_;
    bool ended_ = false;
};

// The contents of `path`, a file written by bash.
std::string read_file(const std::filesystem::path& path);

// Decides what bash is given in place of a correctly delivered token: it may deliver the
// token and break something else, or deliver nothing.
using Delivery = std::function<void(const SessionToken&, const SessionDir&, ChildCommand&)>;

// Delivers the token as Ben does.
void deliver_token(const SessionToken& token, const SessionDir& dir, ChildCommand& command);

// What `IntegratedBash::collect` received.
struct Collected
{
    // Authenticated prompt messages, in order.
    std::vector<readline::ShellMessage> messages;
    // The fields of other authenticated payloads, in order.
    std::vector<std::string> other;
    // Payloads that failed authentication.
    std::size_t forged = 0;
};

// Whether bash is asked to bind the activation key, as `BEN_CHAT_PREVIEW=1` asks.
enum class Activation
{
    NotRequested,
    Requested,
};

// Bash started with the integration script and a session token, as Ben starts it, with its
// output filtered as Ben filters it. Destroying it stops bash and removes its session
// directory, home directory included.
class IntegratedBash
{
public:
    // Starts bash and waits for its first prompt. The prompt appears only after the
    // integration script has run, so the command pipe is open by then. With `hint_style`,
    // bash gets it in `BEN_HINT_SGR` and shows Ben's prompt mark; without, no mark.
    explicit IntegratedBash(
        const std::optional<std::string>& bashrc,
        const Delivery& delivery = deliver_token,
        Activation activation = Activation::NotRequested,
        const std::optional<std::string>& hint_style = std::nullopt);

    // Waits until `text` has been displayed.
    bool wait_for(std::string_view text, std::chrono::milliseconds limit = kWaitLimit);
    // Waits until `bytes` appear in the raw output, with Ben's messages still in place.
    bool wait_for_raw(std::string_view bytes);
    // Collects output for `duration`.
    void collect_for(std::chrono::milliseconds duration);

    void type(std::string_view text);

    // Reads or replaces the line through `LineAccess`, as the core does, waiting for the
    // reply. Nothing if the request timed out or bash's output ended.
    std::expected<std::optional<readline::BashLineMessage>, readline::LineError> read_line(
        std::chrono::milliseconds timeout);
    std::expected<std::optional<readline::BashLineMessage>, readline::LineError> replace_line(
        const CommandLine& line,
        std::chrono::milliseconds timeout);

    // Places `command` through `LineAccess`, as the core does, over the line `expected`,
    // waiting for bash's reply. Nothing if the request timed out or bash's output ended.
    std::expected<std::optional<readline::PlacementMessage>, readline::LineError> place_line(
        std::string_view expected,
        const CommandLine& command,
        std::chrono::milliseconds timeout);

    // Collects payloads for `duration`, authenticated as the core authenticates them.
    Collected collect(std::chrono::milliseconds duration);

    // The fields of the next authenticated payload, of any kind, waiting up to `limit`.
    // Payloads that fail authentication are skipped.
    std::optional<std::string> next_fields(std::chrono::milliseconds limit = kWaitLimit);

    // Writes Ben's answer to an activation through `LineAccess`, as the core writes it.
    void send_answer(const readline::Answer& answer) const;

    // Writes `line` to the command pipe, as Ben writes its commands.
    void write_to_pipe(std::string_view line) const;

    // A file written by bash into its home directory.
    [[nodiscard]] std::string read_home_file(std::string_view name) const;

    [[nodiscard]] const std::string& shown() const
    {
        return shown_;
    }
    [[nodiscard]] const std::string& raw() const
    {
        return raw_;
    }
    [[nodiscard]] const std::string& token_hex() const
    {
        return token_hex_;
    }
    [[nodiscard]] const SessionDir& session_dir() const
    {
        return dir_;
    }
    [[nodiscard]] const std::filesystem::path& fifo() const
    {
        return fifo_;
    }
    [[nodiscard]] const std::filesystem::path& home() const
    {
        return home_;
    }
    [[nodiscard]] std::filesystem::path token_file() const
    {
        return dir_.path() / std::string(kTokenFileName);
    }
    [[nodiscard]] pid_t pid() const
    {
        return session_->pid();
    }

private:
    // Reads what bash prints within `remaining`, filters it, and keeps the results. Returns
    // false once the output has ended.
    bool pump(std::chrono::milliseconds remaining);
    // Feeds payloads to the pending line request until it ends.
    std::optional<readline::BashLineMessage> wait_for_reply();
    // Feeds payloads to the pending placement until it ends.
    std::optional<readline::PlacementMessage> wait_for_placement();

    SessionDir dir_;
    std::filesystem::path fifo_;
    std::filesystem::path home_;
    SessionToken token_;
    std::string token_hex_;
    readline::LineAccess line_access_;
    // Declared after the directory, so bash is stopped before the directory is removed.
    std::optional<ShellSession> session_;
    readline::MessageFilter filter_;
    std::string shown_;
    std::string raw_;
    std::deque<std::string> payloads_;
    bool ended_ = false;
};

} // namespace ben::shell::testing
