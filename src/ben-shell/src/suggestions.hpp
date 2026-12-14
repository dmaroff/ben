// The commands of a command-generation reply that may be placed on the Bash line (AIR-6).
//
// `ben-ai` checks a reply against its schema, but cannot judge the commands as Bash command
// lines: `CommandLine` is ben-shell's, and ben-ai never depends on ben-shell. Here each
// command is checked as a `CommandLine`. One that fails is dropped: it is never offered and
// does not count among the suggestions. Neither check means a command is correct or safe to
// run; that is the user's judgement, made on the placed command before pressing Enter.
//
// Suggestion mode (SUG-2 to SUG-5, D-40): which suggestion Ctrl+Up and Ctrl+Down select, which
// keys only move the cursor, and what the indicator says. The core keeps the state and does the
// I/O; these are plain decisions, without either.
//
// Nothing here places or runs a command.

#pragma once

#include "ben/ai.hpp"
#include "ben/shell/command_line.hpp"
#include "model_dialog.hpp"
#include "readline/message.hpp"
#include "readline/prompt.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell
{

// A command that passed `CommandLine`, with the reply's description of it. The description
// is still untrusted text, to be sanitized before it is shown.
struct Suggestion
{
    CommandLine command;
    std::string description;

    bool operator==(const Suggestion&) const = default;
};

// The commands of `success` that pass `CommandLine`, in the reply's order, best first.
// Empty when none passes.
[[nodiscard]] std::vector<Suggestion> placeable_suggestions(const ai::command_reply::Success& success);

// Why the first command of `success` that fails `CommandLine` was rejected, or nothing when
// every command passes. Used to say why when none can be placed (CMD-6).
[[nodiscard]] std::optional<CommandLineError> first_rejection(const ai::command_reply::Success& success);

// What was wrong with a rejected command, in Ben's own words, to follow "it" or "the first":
// "is split over several lines". It never quotes the command or anything from the reply,
// which are untrusted, and names no byte offsets or code points.
[[nodiscard]] std::string_view rejection_reason(const CommandLineError& error);

// Whether `byte` runs the line by readline's default bindings in `mode` (D-28): Enter (CR) and
// Ctrl+J (LF) in every keymap, and Ctrl+O (`operate-and-get-next`) in emacs mode only; in vi
// insert mode it inserts itself and in vi command mode it is unbound. A user's own binding of
// another key to run the line is not known to Ben and not counted.
[[nodiscard]] bool is_execution_key(char byte, readline::EditingMode mode);

// Whether `bytes` hold an execution key anywhere, a paste included.
[[nodiscard]] bool has_execution_key(std::string_view bytes, readline::EditingMode mode);

// `bytes` without their execution keys outside a paste, following the paste state from `paste`.
// A line break inside a paste is text the paste inserts, and stays.
[[nodiscard]] std::string without_execution_keys(
    std::string_view bytes,
    readline::PasteTracker paste,
    readline::EditingMode mode);

// Ctrl+Down and Ctrl+Up: `ESC [1;5B` and `ESC [1;5A`, as measured in every terminal tried.
inline constexpr std::string_view kCtrlDown = "\x1b[1;5B";
inline constexpr std::string_view kCtrlUp = "\x1b[1;5A";

// Which way a cycling key moves through the suggestions.
enum class CycleDirection
{
    // Ctrl+Down: the next suggestion.
    Next,
    // Ctrl+Up: the previous one.
    Previous,
};

// The direction of `bytes`, one read, if they are exactly Ctrl+Down or Ctrl+Up, and nothing
// else. Any other form, or a read with more in it, is not a cycling key.
[[nodiscard]] std::optional<CycleDirection> cycle_direction(std::string_view bytes);

// The suggestion after `selected` among `count` in `direction`, wrapping at both ends: Next
// from the last is the first, and Previous from the first is the last. `count` is at least 1
// and `selected` below it.
[[nodiscard]] std::size_t cycled(std::size_t selected, std::size_t count, CycleDirection direction);

// Whether `bytes`, one read, hold one or more keys that by readline's defaults only move the
// cursor in `mode`, and nothing else: Left, Right, Ctrl+Left, Ctrl+Right, Home and End in
// their `ESC [` and `ESC O` forms and the `ESC [ n ~` forms of Home and End, in every mode;
// and in emacs mode also `C-a`, `C-e`, `C-b`, `C-f`, `M-b` and `M-f`. Vi command-mode motions
// cannot be told from typed text, so they are not counted. Empty `bytes` are not movement.
[[nodiscard]] bool only_cursor_movement(std::string_view bytes, readline::EditingMode mode);

// The indicator below the line while suggestion `selected` (from 0) of `count` is shown:
// `Suggestion 2 of 3 · Ctrl+↑/↓ to cycle` in UTF-8, `Suggestion 2 of 3 - Ctrl+Up/Down to
// cycle` otherwise. With one suggestion there is nothing to cycle, and no hint.
[[nodiscard]] std::string indicator_text(std::size_t selected, std::size_t count, Charset charset);

} // namespace ben::shell
