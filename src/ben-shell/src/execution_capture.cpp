#include "execution_capture.hpp"

#include <algorithm>
#include <utility>

namespace ben::shell
{

namespace
{

// Whether `HISTCONTROL` makes Bash fold a line equal to the last entry into it.
bool folds_duplicates(std::string_view control)
{
    while (true)
    {
        const std::size_t colon = control.find(':');
        const std::string_view value = control.substr(0, colon);
        if (value == "ignoredups" || value == "ignoreboth" || value == "erasedups")
        {
            return true;
        }
        if (colon == std::string_view::npos)
        {
            return false;
        }
        control.remove_prefix(colon + 1);
    }
}

} // namespace

ExecutionCapture::ExecutionCapture(std::string token, std::size_t output_limit)
    : token_(std::move(token)), output_limit_(output_limit)
{
}

std::optional<FinishedExecution> ExecutionCapture::prompt(
    const std::optional<readline::PromptReport>& report,
    SystemTime now)
{
    std::optional<FinishedExecution> closed;
    if (open_)
    {
        Ending ending{.completed_at = now, .attribution = Attribution::Uncertain};
        // Only the prompt that directly follows the line reports its command's status.
        if (report && report->prompt == open_->prompt + 1)
        {
            ending.exit_code = report->status;
            ending.pipe_status = report->pipe_status;
            if (!open_->uncertain && report->jobs == 0 && !report->hooks_before)
            {
                ending.attribution = Attribution::Certain;
            }
        }
        if (report)
        {
            ending.final_working_directory = report->working_directory;
        }
        closed = close(std::move(ending));
    }
    line_.reset();
    baseline_.reset();
    if (report)
    {
        baseline_ = Baseline{
            .prompt = report->prompt,
            .history = report->history,
            .reliable = report->hook_last,
            .jobs = report->jobs,
            .hooks_before = report->hooks_before,
        };
    }
    return closed;
}

void ExecutionCapture::submitted(readline::SubmittedLine line)
{
    if (baseline_ && line.prompt == baseline_->prompt && !open_)
    {
        line_ = std::move(line);
    }
}

std::optional<FinishedExecution> ExecutionCapture::start(
    const std::optional<readline::StartReport>& report,
    SystemTime now)
{
    std::optional<FinishedExecution> closed;
    const bool after_line = open_.has_value();
    if (open_)
    {
        // A line accepted without a prompt after the last one: its status is unknown, and the
        // boundary between their outputs is less certain.
        closed = close(
            Ending{
                .final_working_directory = report ? report->working_directory : std::nullopt,
                .completed_at = now,
                .attribution = Attribution::Uncertain,
            });
    }
    std::optional<Baseline> baseline = std::exchange(baseline_, std::nullopt);
    std::optional<readline::SubmittedLine> line = std::exchange(line_, std::nullopt);
    const bool decidable = report && baseline && baseline->prompt == report->prompt && baseline->reliable;
    std::optional<std::string> command = decidable ? recorded_command(*baseline, *report, line) : std::nullopt;
    open_ = Open{.prompt = report ? report->prompt : 0, .started_at = now};
    if (command)
    {
        open_->command = std::move(*command);
        open_->working_directory = report->working_directory.value_or(std::string());
        open_->uncertain = after_line || baseline->jobs > 0 || baseline->hooks_before;
        open_->output.emplace(token_, output_limit_);
        recorded_settings_.emplace(*report->history.control, *report->history.ignore);
    }
    if (decidable)
    {
        // The history after this line is the baseline for a line accepted before the next
        // prompt, as in a paste.
        baseline_ = Baseline{
            .prompt = report->prompt,
            .history = report->history,
            .reliable = true,
            .jobs = baseline->jobs,
            .hooks_before = baseline->hooks_before,
        };
    }
    return closed;
}

void ExecutionCapture::output(std::string_view bytes)
{
    if (open_ && open_->output)
    {
        open_->output->push(bytes);
    }
}

std::optional<FinishedExecution> ExecutionCapture::end()
{
    line_.reset();
    baseline_.reset();
    if (!open_)
    {
        return std::nullopt;
    }
    return close(Ending{.attribution = Attribution::Unattributable});
}

std::optional<std::string> ExecutionCapture::recorded_command(
    const Baseline& baseline,
    const readline::StartReport& report,
    const std::optional<readline::SubmittedLine>& line) const
{
    const readline::HistoryState& before = baseline.history;
    const readline::HistoryState& after = report.history;
    if (!before.last_known || !after.last_known || !after.control || !after.ignore)
    {
        return std::nullopt;
    }
    if (before.last != after.last)
    {
        // Bash added the line to its history, and this entry is the command.
        if (!after.last)
        {
            return std::nullopt;
        }
        return after.last->text;
    }
    // Unchanged: recorded only as a repeat Bash folded into the last entry (HIST-14).
    const bool repeat = after.last && line && line->prompt == report.prompt && line->line &&
                        *line->line == after.last->text && after.on && folds_duplicates(*after.control) &&
                        recorded_settings_ && recorded_settings_->first == *after.control &&
                        recorded_settings_->second == *after.ignore;
    if (!repeat)
    {
        return std::nullopt;
    }
    return after.last->text;
}

std::optional<FinishedExecution> ExecutionCapture::close(Ending ending)
{
    Open open = std::move(*open_);
    open_.reset();
    if (!open.output)
    {
        // Not recorded: nothing of it is kept.
        return std::nullopt;
    }
    CapturedOutput::Result output = open.output->finish();
    FinishedExecution finished{
        .command = std::move(open.command),
        .working_directory = std::move(open.working_directory),
        .final_working_directory = std::move(ending.final_working_directory),
        .started_at = open.started_at,
        .completed_at = ending.completed_at,
        .exit_code = ending.exit_code,
        .pipe_status = std::move(ending.pipe_status),
        .used_full_screen = output.used_alternate_screen,
    };
    if (output.original_size > 0)
    {
        finished.output = FinishedExecution::Output{
            .text = std::move(output.text),
            .truncated = output.truncated,
            .original_size = output.original_size,
            .attribution = ending.attribution,
        };
    }
    return finished;
}

} // namespace ben::shell
