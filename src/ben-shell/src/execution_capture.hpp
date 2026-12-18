// Execution capture (D-48, D-49, D-57; ARCHITECTURE.md, "Capture design"). Private to
// ben-shell.
//
// `ExecutionCapture` follows bash's authenticated reports, in the order they arrive with the
// output around them, and decides what Execution History records. It has no I/O: the core
// feeds it, and records what it returns.
//
//   prompt     closes the open execution with the status it reports, and takes the history
//              as it stands as the baseline for the next line.
//   submitted  the line the user ran, reported by the execution keys at that prompt.
//   start      a line was accepted. Bash's history decides whether it is recorded: if the
//              last entry changed since the baseline, Bash added the line, and that entry is
//              the command. If it is unchanged, the line is recorded only as a repeat Bash
//              folded: the submitted line equals the last entry, history is on, `HISTCONTROL`
//              folds duplicates, and `HISTCONTROL` and `HISTIGNORE` are what they were at the
//              last recorded execution. Otherwise nothing of the execution is kept, not even
//              its output (HIST-13, HIST-14).
//
// Capture fails closed. Without a baseline from the prompt the start belongs to (by the prompt
// number every report carries), or when the history could not be reported, or when something
// in `PROMPT_COMMAND` runs after Ben's hook and could change the history after the baseline,
// the execution is omitted. The exit status is recorded only when the closing prompt is the
// next one and its report says the status was captured reliably; otherwise it is unknown.

#pragma once

#include "output_capture.hpp"
#include "readline/prompt.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ben::shell
{

using SystemTime = std::chrono::system_clock::time_point;

// Whether an execution's output is its own (D-57).
enum class Attribution
{
    // Nothing else could have written to the terminal while it ran.
    Certain,
    // A background job, the user's prompt hooks, or a missed boundary could have added to it.
    Uncertain,
    // The execution never reached a boundary that ends it, such as when bash exited.
    Unattributable,
};

// An execution to record in Execution History (HIST-2).
struct FinishedExecution
{
    // As Bash added it to its history.
    std::string command{};
    // Bytes, as bash reported them; empty when too long to report.
    std::string working_directory{};
    std::optional<std::string> final_working_directory{};
    SystemTime started_at{};
    std::optional<SystemTime> completed_at{};
    std::optional<int> exit_code{};
    // Empty when the exit status is unknown.
    std::vector<int> pipe_status{};
    bool used_full_screen = false;

    struct Output
    {
        std::string text{};
        bool truncated = false;
        std::uint64_t original_size = 0;
        Attribution attribution = Attribution::Unattributable;
    };
    // Nothing when the command wrote nothing.
    std::optional<Output> output{};
};

class ExecutionCapture
{
public:
    // `token`: the session token, redacted from every output kept.
    explicit ExecutionCapture(std::string token, std::size_t output_limit = kMaxExecutionOutput);

    // A `prompt` message, with its report, or nothing when it had no valid report. Returns the
    // execution it closed, if one is to be recorded.
    [[nodiscard]] std::optional<FinishedExecution> prompt(
        const std::optional<readline::PromptReport>& report,
        SystemTime now);
    void submitted(readline::SubmittedLine line);
    // A `start` message, with its report, or nothing when it had no valid report. Returns the
    // execution it closed, when a line followed another without a prompt between (a paste).
    [[nodiscard]] std::optional<FinishedExecution> start(
        const std::optional<readline::StartReport>& report,
        SystemTime now);
    // Output that bash wrote after the last message.
    void output(std::string_view bytes);
    // Bash's output ended. Returns the open execution, if it is to be recorded.
    [[nodiscard]] std::optional<FinishedExecution> end();

    // Whether output is being kept now: an execution is open and to be recorded.
    [[nodiscard]] bool capturing() const
    {
        return open_ && open_->output;
    }

private:
    struct Baseline
    {
        std::uint64_t prompt = 0;
        readline::HistoryState history{};
        // Whether nothing could change the history after it was reported.
        bool reliable = false;
        std::uint64_t jobs = 0;
        bool hooks_before = false;
    };

    struct Open
    {
        std::uint64_t prompt = 0;
        std::string command{};
        std::string working_directory{};
        SystemTime started_at{};
        // Set when something other than the command could have written to the terminal.
        bool uncertain = false;
        // Nothing for an execution that is not recorded: its output is dropped as it arrives.
        std::optional<CapturedOutput> output{};
    };

    struct Ending
    {
        std::optional<int> exit_code{};
        std::vector<int> pipe_status{};
        std::optional<std::string> final_working_directory{};
        std::optional<SystemTime> completed_at{};
        Attribution attribution = Attribution::Unattributable;
    };

    // The command to record for a line accepted after `baseline`, or nothing to omit it.
    [[nodiscard]] std::optional<std::string> recorded_command(
        const Baseline& baseline,
        const readline::StartReport& report,
        const std::optional<readline::SubmittedLine>& line) const;
    // Ends the open execution.
    [[nodiscard]] std::optional<FinishedExecution> close(Ending ending);

    std::string token_;
    std::size_t output_limit_;
    std::optional<Baseline> baseline_;
    std::optional<readline::SubmittedLine> line_;
    std::optional<Open> open_;
    // `HISTCONTROL` and `HISTIGNORE` when the last execution was recorded.
    std::optional<std::pair<std::string, std::string>> recorded_settings_;
};

} // namespace ben::shell
