#include "prepared_context.hpp"

#include "prohibited_characters.hpp"
#include "sensitive_data.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <vector>

namespace ben::shell
{

namespace
{

// The blank line that separates one execution from the next.
constexpr std::size_t kSeparatorReserve = 1;
// What the notes at the end may take: at most three lines of under 90 bytes each.
constexpr std::size_t kFooterReserve = 256;
// A cut moves to a line boundary when one lies this near (D-49).
constexpr std::size_t kLineSearch = 1024;
// Added to what an output must shrink by, to cover an omission line that grew.
constexpr std::size_t kShrinkMargin = 64;

// Characters that show nothing, and so can split a word the eye reads whole, or hide text: soft hyphen, the
// combining grapheme joiner, Hangul and Braille fillers, Mongolian free variation selectors, zero-width
// spaces and joiners, the word joiner and invisible operators, deprecated formatting controls, variation
// selectors, interlinear annotation marks and the tag characters. Control and bidirectional characters are
// `is_prohibited`'s.
bool is_invisible(char32_t c)
{
    return c == 0x00AD || c == 0x034F || c == 0x115F || c == 0x1160 || (c >= 0x180B && c <= 0x180F) ||
           (c >= 0x200B && c <= 0x200D) || (c >= 0x2060 && c <= 0x2064) || (c >= 0x206A && c <= 0x206F) ||
           c == 0x2800 || c == 0x3164 || (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFFA0 || (c >= 0xFFF9 && c <= 0xFFFB) ||
           (c >= 0xE0000 && c <= 0xE0FFF);
}

bool is_continuation(char c)
{
    return (static_cast<unsigned char>(c) & 0xC0U) == 0x80U;
}

// A path, on one line: a directory name may hold a newline, and the line after it would then look like a note
// of Ben's. The home directory is shown as `~`. A path may hold a secret as well as any other text.
std::string shown_path(std::string_view path, std::string_view home, std::size_t& removed, std::size_t& redactions)
{
    std::string cleaned = clean_for_context(path, removed);
    std::ranges::replace(cleaned, '\n', ' ');
    if (!home.empty() && home != "/" && cleaned.starts_with(home) &&
        (cleaned.size() == home.size() || cleaned[home.size()] == '/'))
    {
        cleaned = "~" + cleaned.substr(home.size());
    }
    Redaction redacted = redact_sensitive(cleaned);
    redactions += redacted.count;
    return std::move(redacted.text);
}

// `text` split at newlines, without them. A last line with no newline counts; the empty text has none.
std::vector<std::string_view> lines_of(std::string_view text)
{
    std::vector<std::string_view> lines;
    while (!text.empty())
    {
        const std::size_t end = text.find('\n');
        lines.push_back(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    }
    return lines;
}

// `text` at the start of each of its lines: blank lines keep no trailing spaces.
std::string indented(std::string_view text, std::size_t spaces)
{
    std::string result;
    for (const std::string_view line : lines_of(text))
    {
        if (!line.empty())
        {
            result.append(spaces, ' ');
            result += line;
        }
        result += '\n';
    }
    return result;
}

enum class OutputState
{
    None,
    Evicted,
    Withheld,
    Present,
};

// One execution, prepared but not yet fitted: what the text will say about it, whatever the room.
struct Prepared
{
    std::size_t index = 0;
    // From the `Command:` line to the last note before the output.
    std::string header{};
    OutputState state = OutputState::None;
    // The output, cleaned and redacted. Only for `Present`.
    std::string output{};
    // The notes after the output.
    std::string after{};
    bool recorded_in_part = false;
    std::uint64_t original_size = 0;
    // The bytes of the stored output, before cleaning.
    std::size_t raw_output_size = 0;
    std::size_t redactions = 0;
    std::size_t removed = 0;
};

Prepared prepare_execution(std::size_t index, const SelectableExecution& execution, std::string_view home)
{
    Prepared prepared{.index = index};
    const Redaction command = redact_sensitive(clean_for_context(execution.command, prepared.removed));
    prepared.redactions += command.count;
    // The lines of a command that has several are lined up under the first.
    constexpr std::string_view kCommandLabel = "Command:";
    bool first = true;
    for (const std::string_view line : lines_of(command.text))
    {
        if (first)
        {
            prepared.header += kCommandLabel;
            prepared.header += line.empty() ? "" : " ";
        }
        else
        {
            prepared.header.append(kCommandLabel.size() + 1, ' ');
        }
        prepared.header += line;
        prepared.header += '\n';
        first = false;
    }
    if (first)
    {
        prepared.header = std::string(kCommandLabel) + "\n";
    }
    prepared.header +=
        "Directory: " + shown_path(execution.working_directory, home, prepared.removed, prepared.redactions) + "\n";
    if (!execution.final_working_directory.empty() && execution.final_working_directory != execution.working_directory)
    {
        prepared.header += "Directory afterwards: " +
                           shown_path(execution.final_working_directory, home, prepared.removed, prepared.redactions) +
                           "\n";
    }
    prepared.header += "Exit status: " + (execution.exit_code ? std::to_string(*execution.exit_code) : "unknown");
    // The statuses of a pipeline, when they say more than the last one.
    std::string pipe;
    for (const char c : execution.pipe_status)
    {
        if ((c >= '0' && c <= '9') || c == ' ')
        {
            pipe += c;
        }
    }
    if (pipe.find(' ') != std::string::npos && pipe.find_first_not_of("0 ") != std::string::npos)
    {
        prepared.header += " (pipe status: " + pipe + ")";
    }
    prepared.header += '\n';
    if (execution.used_full_screen)
    {
        prepared.header += "[full-screen program: its screen is not included]\n";
    }

    if (execution.output_evicted)
    {
        prepared.state = OutputState::Evicted;
    }
    else if (!execution.output || execution.output->text.empty())
    {
        prepared.state = OutputState::None;
    }
    else if (withholds_output(execution.command))
    {
        prepared.state = OutputState::Withheld;
    }
    else
    {
        prepared.state = OutputState::Present;
        prepared.raw_output_size = execution.output->text.size();
        prepared.recorded_in_part = execution.output->is_truncated;
        prepared.original_size = static_cast<std::uint64_t>(std::max<std::int64_t>(execution.output->original_size, 0));
        if (execution.output->attribution == models::OutputAttribution::Uncertain)
        {
            prepared.after = "[output may include other output: a background job or a prompt hook]\n";
        }
        else if (execution.output->attribution == models::OutputAttribution::Unattributable)
        {
            prepared.after = "[output not attributable: the command did not end normally]\n";
        }
    }
    return prepared;
}

// Cleans and redacts the output of an execution that is to be shown. Whole, before anything is cut, so a
// secret never straddles the cut. It is the costly part, so it is done only for an execution there is room for.
void prepare_output(Prepared& prepared, const SelectableExecution& execution)
{
    const Redaction output = redact_sensitive(clean_for_context(execution.output->text, prepared.removed));
    prepared.output = output.text;
    prepared.redactions += output.count;
}

// The first `count` bytes of `text`, moved back to a character boundary, and to the end of a line when one lies near.
std::size_t head_end(std::string_view text, std::size_t count)
{
    std::size_t end = std::min(count, text.size());
    while (end > 0 && end < text.size() && is_continuation(text[end]))
    {
        --end;
    }
    const std::size_t floor = end > kLineSearch ? end - kLineSearch : 0;
    for (std::size_t at = end; at > floor; --at)
    {
        if (text[at - 1] == '\n')
        {
            return at;
        }
    }
    return end;
}

// Where the last `count` bytes of `text` start, moved forward to a character boundary, and to a line start when one
// lies near.
std::size_t tail_start(std::string_view text, std::size_t count)
{
    std::size_t start = text.size() - std::min(count, text.size());
    while (start < text.size() && is_continuation(text[start]))
    {
        ++start;
    }
    const std::size_t ceiling = std::min(text.size(), start + kLineSearch);
    for (std::size_t at = start; at < ceiling; ++at)
    {
        if (text[at] == '\n')
        {
            return at + 1;
        }
    }
    return start;
}

// The block of one execution, with `cap` bytes of its output kept: the first quarter and the last three quarters.
std::string block_of(const Prepared& prepared, std::size_t cap)
{
    std::string block = prepared.header;
    switch (prepared.state)
    {
        case OutputState::None:
            if (block.find("[full-screen program") == std::string::npos)
            {
                block += "Output: none\n";
            }
            return block;
        case OutputState::Evicted:
            block += "Output: [output removed to save memory]\n";
            return block;
        case OutputState::Withheld:
            block += "Output: [output withheld: the command may print credentials]\n";
            return block;
        case OutputState::Present:
            break;
    }
    const std::string_view output = prepared.output;
    std::string shown;
    bool cut = false;
    if (output.size() <= cap)
    {
        shown = output;
    }
    else
    {
        const std::size_t head = head_end(output, cap / 4);
        const std::size_t tail = std::max(tail_start(output, cap - cap / 4), head);
        shown = std::string(output.substr(0, head)) + (head > 0 && output[head - 1] != '\n' ? "\n" : "") +
                std::format("[... {} bytes omitted ...]\n", tail - head) + std::string(output.substr(tail));
        cut = true;
    }
    std::string label = std::format("{} line{}", lines_of(output).size(), lines_of(output).size() == 1 ? "" : "s");
    if (prepared.recorded_in_part)
    {
        label += std::format("; recorded in part: {} bytes were written", prepared.original_size);
    }
    if (cut)
    {
        label += "; shown in part";
    }
    block += "Output (" + label + "):\n" + indented(shown, 4) + prepared.after;
    return block;
}

} // namespace

std::string clean_for_context(std::string_view text, std::size_t& removed)
{
    const std::string valid = to_utf8_lossy(text);
    std::string clean;
    clean.reserve(valid.size());
    for (std::size_t offset = 0; offset < valid.size();)
    {
        const std::optional<DecodedCharacter> character = decode_utf8(valid, offset);
        const std::size_t size = character ? character->size : 1;
        if (character && character->character == U'\n')
        {
            clean += '\n';
        }
        else if (character && character->character == U'\t')
        {
            clean += "    ";
        }
        else if (!character || is_prohibited(character->character) || is_invisible(character->character))
        {
            ++removed;
        }
        else
        {
            clean.append(valid, offset, size);
        }
        offset += size;
    }
    return clean;
}

PreparedContext prepare_context(
    std::span<const SelectableExecution> executions,
    const Ranking& ranking,
    std::string_view home,
    std::size_t max_bytes)
{
    PreparedContext result{.relevance_found = ranking.relevance_found};
    if (ranking.candidates.empty() || max_bytes <= kFooterReserve + kSeparatorReserve)
    {
        return result;
    }
    std::size_t remaining = max_bytes - kFooterReserve;

    struct Chosen
    {
        Prepared prepared;
        std::string block;
    };
    std::vector<Chosen> chosen;
    std::vector<bool> used(executions.size(), false);
    for (const Candidate& candidate : ranking.candidates)
    {
        if (candidate.index >= executions.size() || used[candidate.index])
        {
            continue;
        }
        if (remaining <= kSeparatorReserve)
        {
            break;
        }
        const std::size_t available = remaining - kSeparatorReserve;
        // A command larger than the room is skipped before it is scanned; the scan is for what will be shown.
        if (executions[candidate.index].command.size() > available)
        {
            continue;
        }
        Prepared prepared = prepare_execution(candidate.index, executions[candidate.index], home);
        std::string block;
        if (prepared.state != OutputState::Present)
        {
            block = block_of(prepared, 0);
        }
        else if (
            prepared.header.size() + prepared.after.size() + std::min(prepared.raw_output_size, kMinContextOutput) <=
            available)
        {
            prepare_output(prepared, executions[candidate.index]);
            // Shrinks the output until the block fits, and gives up below the least worth showing.
            std::size_t cap = std::min(prepared.output.size(), kMaxContextOutputPerExecution);
            const std::size_t least = std::min(prepared.output.size(), kMinContextOutput);
            block = block_of(prepared, cap);
            while (block.size() > available && cap >= least)
            {
                const std::size_t overflow = block.size() - available + kShrinkMargin;
                cap = cap > overflow ? cap - overflow : 0;
                block = block_of(prepared, cap);
            }
            if (cap < least)
            {
                block.clear();
            }
        }
        if (block.empty() || block.size() > available)
        {
            continue;
        }
        remaining -= block.size() + kSeparatorReserve;
        used[candidate.index] = true;
        chosen.push_back({.prepared = std::move(prepared), .block = std::move(block)});
    }
    if (chosen.empty())
    {
        return result;
    }
    std::ranges::sort(
        chosen,
        [](const Chosen& left, const Chosen& right)
        {
            return left.prepared.index < right.prepared.index;
        });

    // The document is the executions and nothing before them: a blank line between one and the next.
    std::string body;
    for (const Chosen& entry : chosen)
    {
        if (!body.empty())
        {
            body += '\n';
        }
        body += entry.block;
        result.redactions += entry.prepared.redactions;
        result.removed_characters += entry.prepared.removed;
        result.withheld += entry.prepared.state == OutputState::Withheld ? 1U : 0U;
    }
    // A last look at everything that will be sent, as one text: a cut or a join may have left a piece of a secret
    // that no part showed whole. Nothing is found when each part was done right, and redacting what is found is
    // then cheap and safe.
    Redaction final_pass = redact_sensitive(body);
    result.redactions += final_pass.count;
    std::string text = std::move(final_pass.text);
    result.executions = chosen.size();
    result.left_out = ranking.candidates.size() - chosen.size();
    // Notes about the whole text come after a blank line, so they are not taken for part of the last output.
    if (result.left_out > 0 || result.redactions > 0 || result.removed_characters > 0)
    {
        text += '\n';
    }
    if (result.left_out > 0)
    {
        text += std::format(
            "[{} more command{} left out to keep this short]\n", result.left_out,
            result.left_out == 1 ? " was" : "s were");
    }
    if (result.redactions > 0)
    {
        text += std::format(
            "[{} value{} redacted as possible secrets]\n", result.redactions,
            result.redactions == 1 ? " was" : "s were");
    }
    if (result.removed_characters > 0)
    {
        text += std::format(
            "[{} control or invisible character{} removed]\n", result.removed_characters,
            result.removed_characters == 1 ? " was" : "s were");
    }
    if (text.size() > max_bytes || count_sensitive(text) != 0)
    {
        // Cannot happen with the reserves above, nor after the pass: if it ever did, nothing is better than too much.
        return PreparedContext{.relevance_found = ranking.relevance_found};
    }
    result.text = std::move(text);
    return result;
}

} // namespace ben::shell
