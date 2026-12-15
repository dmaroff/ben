#include "readline/prompt.hpp"

#include "readline/message.hpp"

#include <utility>

namespace ben::shell::readline
{

namespace
{

// Marks the start of a bracketed paste, sent by the terminal around pasted text.
constexpr std::string_view kPasteStart = "\x1b[200~";
// Marks the end of a bracketed paste.
constexpr std::string_view kPasteEnd = "\x1b[201~";

// Whether `fields` is `kind` alone, or `kind` followed by `;` and its report's fields.
bool is_kind(std::string_view fields, std::string_view kind)
{
    return fields == kind || (fields.starts_with(kind) && fields.size() > kind.size() && fields[kind.size()] == ';');
}

std::optional<bool> parse_flag(std::string_view value)
{
    if (value == "0" || value == "1")
    {
        return value == "1";
    }
    return std::nullopt;
}

// An exit status, 0 to 255.
std::optional<int> parse_status(std::string_view value)
{
    const std::optional<std::uint64_t> number = parse_decimal(value);
    if (!number || *number > 255)
    {
        return std::nullopt;
    }
    return static_cast<int>(*number);
}

// A part of a report that is either hex-encoded bytes or `-` for one too long to report.
// Nothing if it is neither; otherwise the bytes, or an empty optional for `-`.
std::optional<std::optional<std::string>> parse_part(std::string_view value)
{
    if (value == "-")
    {
        return std::optional<std::string>{};
    }
    std::optional<std::string> bytes = decode_hex_bytes(value);
    if (!bytes)
    {
        return std::nullopt;
    }
    return std::optional<std::string>(std::move(*bytes));
}

// The last entry in the output of `history 1`, `%5d%c %s` and a line break, where `%c` is `*`
// for an entry that was edited. Nothing if the output has another form.
std::optional<HistoryEntry> parse_history_line(std::string_view output)
{
    if (!output.ends_with('\n'))
    {
        return std::nullopt;
    }
    output.remove_suffix(1);
    const std::size_t digits = output.find_first_not_of(' ');
    if (digits == std::string_view::npos)
    {
        return std::nullopt;
    }
    output.remove_prefix(digits);
    const std::size_t end = output.find_first_not_of("0123456789");
    if (end == 0 || end == std::string_view::npos || end + 2 > output.size() ||
        (output[end] != ' ' && output[end] != '*') || output[end + 1] != ' ')
    {
        return std::nullopt;
    }
    const std::optional<std::uint64_t> number = parse_decimal(output.substr(0, end));
    if (!number)
    {
        return std::nullopt;
    }
    return HistoryEntry{.number = *number, .text = std::string(output.substr(end + 2))};
}

struct ReportState
{
    std::optional<std::string> working_directory;
    HistoryState history;
};

// The `on` and `state` fields that prompt and start reports share.
std::optional<ReportState> parse_state(std::string_view on, std::string_view state)
{
    const std::optional<bool> history_on = parse_flag(on);
    std::vector<std::optional<std::string>> parts;
    while (true)
    {
        const std::size_t comma = state.find(',');
        std::optional<std::optional<std::string>> part = parse_part(state.substr(0, comma));
        if (!part)
        {
            return std::nullopt;
        }
        parts.push_back(std::move(*part));
        if (comma == std::string_view::npos)
        {
            break;
        }
        state.remove_prefix(comma + 1);
    }
    if (!history_on || parts.size() != 4)
    {
        return std::nullopt;
    }
    ReportState result{
        .working_directory = std::move(parts[0]),
        .history = HistoryState{.on = *history_on, .control = std::move(parts[1]), .ignore = std::move(parts[2])},
    };
    if (parts[3])
    {
        if (parts[3]->empty())
        {
            result.history.last_known = true;
        }
        else if (std::optional<HistoryEntry> entry = parse_history_line(*parts[3]))
        {
            result.history.last_known = true;
            result.history.last = std::move(*entry);
        }
    }
    return result;
}

} // namespace

std::optional<ShellMessage> parse_shell_message(const AuthenticatedPayload& payload)
{
    if (is_kind(payload.fields(), "prompt"))
    {
        return ShellMessage::Prompt;
    }
    if (is_kind(payload.fields(), "start"))
    {
        return ShellMessage::Start;
    }
    return std::nullopt;
}

std::optional<PromptReport> parse_prompt_report(const AuthenticatedPayload& payload)
{
    constexpr std::string_view kPrompt = "prompt;";
    std::string_view rest = payload.fields();
    if (!rest.starts_with(kPrompt))
    {
        return std::nullopt;
    }
    rest.remove_prefix(kPrompt.size());
    const std::optional<std::string_view> n = take_field(rest, "n");
    const std::optional<std::string_view> status = take_field(rest, "status");
    const std::optional<std::string_view> pipe = take_field(rest, "pipe");
    const std::optional<std::string_view> last = take_field(rest, "last");
    const std::optional<std::string_view> hooks = take_field(rest, "hooks");
    const std::optional<std::string_view> jobs = take_field(rest, "jobs");
    const std::optional<std::string_view> on = take_field(rest, "on");
    const std::optional<std::string_view> state = take_field(rest, "state");
    if (!n || !status || !pipe || !last || !hooks || !jobs || !on || !state || !rest.empty())
    {
        return std::nullopt;
    }
    const std::optional<std::uint64_t> prompt = parse_decimal(*n);
    const std::optional<bool> hook_last = parse_flag(*last);
    const std::optional<bool> hooks_before = parse_flag(*hooks);
    const std::optional<std::uint64_t> job_count = parse_decimal(*jobs);
    std::optional<ReportState> report_state = parse_state(*on, *state);
    if (!prompt || !hook_last || !hooks_before || !job_count || !report_state)
    {
        return std::nullopt;
    }
    PromptReport report{
        .prompt = *prompt,
        .hook_last = *hook_last,
        .hooks_before = *hooks_before,
        .jobs = *job_count,
        .working_directory = std::move(report_state->working_directory),
        .history = std::move(report_state->history),
    };
    // Both known or both unknown.
    if (*status == "-" || *pipe == "-")
    {
        if (*status != *pipe)
        {
            return std::nullopt;
        }
        return report;
    }
    report.status = parse_status(*status);
    std::string_view statuses = *pipe;
    while (report.status)
    {
        const std::size_t comma = statuses.find(',');
        const std::optional<int> element = parse_status(statuses.substr(0, comma));
        if (!element)
        {
            return std::nullopt;
        }
        report.pipe_status.push_back(*element);
        if (comma == std::string_view::npos)
        {
            return report;
        }
        statuses.remove_prefix(comma + 1);
    }
    return std::nullopt;
}

std::optional<StartReport> parse_start_report(const AuthenticatedPayload& payload)
{
    constexpr std::string_view kStart = "start;";
    std::string_view rest = payload.fields();
    if (!rest.starts_with(kStart))
    {
        return std::nullopt;
    }
    rest.remove_prefix(kStart.size());
    const std::optional<std::string_view> n = take_field(rest, "n");
    const std::optional<std::string_view> on = take_field(rest, "on");
    const std::optional<std::string_view> state = take_field(rest, "state");
    if (!n || !on || !state || !rest.empty())
    {
        return std::nullopt;
    }
    const std::optional<std::uint64_t> prompt = parse_decimal(*n);
    std::optional<ReportState> report_state = parse_state(*on, *state);
    if (!prompt || !report_state)
    {
        return std::nullopt;
    }
    return StartReport{
        .prompt = *prompt,
        .working_directory = std::move(report_state->working_directory),
        .history = std::move(report_state->history),
    };
}

std::optional<SubmittedLine> parse_submitted_line(const AuthenticatedPayload& payload)
{
    constexpr std::string_view kSubmitted = "submitted;";
    std::string_view rest = payload.fields();
    if (!rest.starts_with(kSubmitted))
    {
        return std::nullopt;
    }
    rest.remove_prefix(kSubmitted.size());
    const std::optional<std::string_view> n = take_field(rest, "n");
    const std::optional<std::string_view> line = take_field(rest, "line");
    if (!n || !line || !rest.empty())
    {
        return std::nullopt;
    }
    const std::optional<std::uint64_t> prompt = parse_decimal(*n);
    std::optional<std::optional<std::string>> bytes = parse_part(*line);
    if (!prompt || !bytes)
    {
        return std::nullopt;
    }
    return SubmittedLine{.prompt = *prompt, .line = std::move(*bytes)};
}

PromptState state_after(ShellMessage message)
{
    return message == ShellMessage::Prompt ? PromptState::AtPrompt : PromptState::Executing;
}

void PasteTracker::observe(std::string_view bytes)
{
    for (const char byte : bytes)
    {
        partial_.push_back(byte);
        if (partial_ == kPasteStart)
        {
            in_paste_ = true;
            partial_.clear();
        }
        else if (partial_ == kPasteEnd)
        {
            in_paste_ = false;
            partial_.clear();
        }
        else if (!kPasteStart.starts_with(partial_) && !kPasteEnd.starts_with(partial_))
        {
            // Not a marker. A marker starts with ESC, so an ESC may begin the next one.
            partial_.clear();
            if (byte == '\x1b')
            {
                partial_.push_back(byte);
            }
        }
    }
}

} // namespace ben::shell::readline
