// The text that may be sent as session history, exactly as it will be shown and sent (S6b,
// TRB-1, TRB-4, SEC-6). Private to ben-shell.
//
// `prepare_context` is a pure function of the executions Execution History holds, the ranking of
// `rank_executions` and the home directory: it reads nothing, changes nothing (HIST-11) and
// sends nothing. Its `text` is the one document the user previews and, after Send, the bytes
// that leave: no one regenerates, alters or expands it afterwards. It holds, per execution, the
// command, the directories, the exit status and the output, never the user name, the host
// name or any time (D-56). Nothing comes before the first execution, no introduction or
// explanation: how to read the text is in Ben's fixed instructions, not in the text. Each execution
// is `Command:`, `Directory:`, `Exit status:` and `Output:` lines, and a blank line separates
// one from the next. Every line of Ben's own, labels and notes, starts at the left edge and every line of output is
// indented four spaces, so a line of output never reads as a label or a note.
//
// Everything in it is untrusted data (SEC-10): control and invisible characters are removed, so
// what is shown is what is sent; each value that looks like a secret is replaced by a marker, and
// the output of a command that prints a known secret store is left out whole (`sensitive_data`).
// Anything left out, cut, redacted or removed is said so in the text, in `[square brackets]`.
//
// `text` is the user's captured shell output: never log it. It has no stream operator, and the
// summary beside it carries only counts.

#pragma once

#include "context_selection.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace ben::shell
{

// The most bytes of a prepared context (TRB-1).
inline constexpr std::size_t kMaxPreparedContextBytes = 64 * 1024;
// The most bytes of one execution's output that it keeps (about 4 KiB of the 16 are its start).
inline constexpr std::size_t kMaxContextOutputPerExecution = 16 * 1024;
// An execution is left out rather than given less output than this, unless it has less.
inline constexpr std::size_t kMinContextOutput = 1024;

struct PreparedContext
{
    // What is shown and sent. Empty when there is nothing to send: no executions, or none fits.
    std::string text{};
    // Executions in the text.
    std::size_t executions = 0;
    // Candidates the ranking offered that are not in the text, for want of room.
    std::size_t left_out = 0;
    // Values replaced by a marker, in commands and output.
    std::size_t redactions = 0;
    // Executions whose output was left out because the command prints a known secret store.
    std::size_t withheld = 0;
    // Control and invisible characters removed.
    std::size_t removed_characters = 0;
    // Whether the executions were chosen for the request, not only for being recent.
    bool relevance_found = false;
};

// The text for `ranking`'s candidates, in order of importance, from `executions` (oldest first),
// of at most `max_bytes`. `home` is shown as `~` in paths; it may be empty.
[[nodiscard]] PreparedContext prepare_context(
    std::span<const SelectableExecution> executions,
    const Ranking& ranking,
    std::string_view home,
    std::size_t max_bytes = kMaxPreparedContextBytes);

// `text` with each control and invisible formatting character removed, which `removed` is added
// the number of. Newline stays; a tab becomes four spaces.
[[nodiscard]] std::string clean_for_context(std::string_view text, std::size_t& removed);

} // namespace ben::shell
