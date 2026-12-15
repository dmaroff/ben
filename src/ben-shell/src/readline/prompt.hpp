// Whether bash is at its prompt, from bash's authenticated `prompt` and `start` messages,
// and whether the user's input is inside a bracketed paste (ARCHITECTURE.md, "Execution
// Capture"). Private to ben-shell.
//
// The integration script appends a hook to `PROMPT_COMMAND` that sends `prompt` just before
// each prompt, and adds one to `PS0` that sends `start` when readline accepts a line, before
// the command runs. The messages travel in bash's output, so they arrive in order with the
// output around them. Only authenticated messages are parsed here, so output that imitates
// them changes nothing.
//
// The state always lags bash slightly: after the user presses Enter, `start` arrives a
// moment later, and until then the state is still `AtPrompt`. Code that acts on the state
// must allow for that.

#pragma once

#include "session_token.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell::readline
{

// A message about the prompt, sent by the integration script.
enum class ShellMessage
{
    // Sent from `PROMPT_COMMAND`: the prompt is about to be shown.
    Prompt,
    // Sent from `PS0`: readline accepted a line, and the command is about to run.
    Start,
};

// Parses the fields that follow the token: `prompt` or `start`, alone or followed by a
// report's fields (below). Anything else, such as a line reply, is not a prompt message.
[[nodiscard]] std::optional<ShellMessage> parse_shell_message(const AuthenticatedPayload& payload);

// Execution capture's reports (D-48; ARCHITECTURE.md, "Capture design"). Every report carries
// the number of the prompt it belongs to, counted by the integration script at every prompt,
// including those whose report could not be sent, so Ben can tell when it missed one.

// The last entry of Bash's history, as `history 1` shows it.
struct HistoryEntry
{
    std::uint64_t number = 0;
    // As Bash keeps it; a multiline command keeps its line breaks.
    std::string text{};
    bool operator==(const HistoryEntry&) const = default;
};

// What a report says about Bash's history.
struct HistoryState
{
    // Whether history is on (`set -o history`).
    bool on = false;
    // `HISTCONTROL` and `HISTIGNORE`, or nothing when too long to report.
    std::optional<std::string> control{};
    std::optional<std::string> ignore{};
    // False when the last entry was too long to report, so it cannot be compared.
    bool last_known = false;
    // The last entry, or nothing when the history is empty.
    std::optional<HistoryEntry> last{};
    bool operator==(const HistoryState&) const = default;
};

// Sent from `PROMPT_COMMAND` before each prompt:
// `prompt;n=<n>;status=<n|->;pipe=<n,...|->;last=<0|1>;hooks=<0|1>;jobs=<n>;on=<0|1>;state=<s>`.
// The state is four hex-encoded parts separated by commas, each `-` when too long to report:
// the working directory, `HISTCONTROL`, `HISTIGNORE` and the output of `history 1`.
struct PromptReport
{
    std::uint64_t prompt = 0;
    // The last command's `$?` and `PIPESTATUS`, or nothing when they cannot be captured
    // reliably: when Ben's hook does not run first in its own `PROMPT_COMMAND` element.
    std::optional<int> status{};
    std::vector<int> pipe_status{};
    // Whether nothing in `PROMPT_COMMAND` runs after Ben's hook.
    bool hook_last = false;
    // Whether the user's own hooks run before Ben's.
    bool hooks_before = false;
    // The number of jobs in the shell's job table (`\j`).
    std::uint64_t jobs = 0;
    std::optional<std::string> working_directory{};
    HistoryState history{};
    bool operator==(const PromptReport&) const = default;
};

// Sent from `PS0` when a line is accepted, before its command runs:
// `start;n=<n>;on=<0|1>;state=<s>`, with the state as in `PromptReport`.
struct StartReport
{
    std::uint64_t prompt = 0;
    std::optional<std::string> working_directory{};
    HistoryState history{};
    bool operator==(const StartReport&) const = default;
};

// Sent by the execution keys at Bash's own prompt, just before the line is accepted:
// `submitted;n=<n>;line=<hex|->`. Once per prompt.
struct SubmittedLine
{
    std::uint64_t prompt = 0;
    // The line's bytes, or nothing when too long to report.
    std::optional<std::string> line{};
    bool operator==(const SubmittedLine&) const = default;
};

// Each returns nothing unless the fields are exactly that report, well formed.
[[nodiscard]] std::optional<PromptReport> parse_prompt_report(const AuthenticatedPayload& payload);
[[nodiscard]] std::optional<StartReport> parse_start_report(const AuthenticatedPayload& payload);
[[nodiscard]] std::optional<SubmittedLine> parse_submitted_line(const AuthenticatedPayload& payload);

// Where bash is, as far as its messages have told Ben.
enum class PromptState
{
    // Before the first prompt, or for the whole session if the integration is disabled.
    Unknown,
    // Bash has shown its prompt, and readline is reading a command line.
    AtPrompt,
    // Readline accepted a line, and the command is running.
    Executing,
};

// The state after `message`. Each message sets the state outright, whatever came before, so
// a missed message is corrected by the next one.
[[nodiscard]] PromptState state_after(ShellMessage message);

// Whether the user's input is inside a bracketed paste. The terminal wraps pasted text in
// `ESC [200~` and `ESC [201~` when the program reading it asked for that (readline asks at
// every prompt). A key inside a paste is pasted text, never a shortcut (SH-4).
//
// It only watches the bytes: the core forwards every byte unchanged. A marker can be split
// across reads, so it is matched one byte at a time, keeping the part matched so far.
class PasteTracker
{
public:
    // Follows the markers in `bytes`, the next bytes the user typed or pasted.
    void observe(std::string_view bytes);

    // Whether the bytes observed so far end inside a paste.
    [[nodiscard]] bool in_paste() const
    {
        return in_paste_;
    }

    bool operator==(const PasteTracker&) const = default;

private:
    bool in_paste_ = false;
    // The bytes of a marker matched so far, if the input could still be one.
    std::string partial_;
};

} // namespace ben::shell::readline
