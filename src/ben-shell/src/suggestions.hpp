// The command of a command-generation reply, where it may be placed on the Bash line (AIR-6).
//
// `ben-ai` checks a reply against its schema, but cannot judge the commands as Bash command
// lines: `CommandLine` is ben-shell's, and ben-ai never depends on ben-shell. Here the
// command is checked as a `CommandLine`. One that fails is never offered. Neither check means
// a command is correct or safe to run; that is the user's judgement, made on the placed
// command before pressing Enter.
//
// Suggestion mode (SUG-2, SUG-5): which keys only move the cursor, and what the line beneath the
// placed command says. Also the keys recall browses with (AIH-6). The core keeps the state and
// does the I/O; these are plain decisions, without either.
//
// Nothing here places or runs a command.

#pragma once

#include "ben/ai.hpp"
#include "ben/shell/command_line.hpp"
#include "model_dialog.hpp"
#include "readline/message.hpp"
#include "readline/prompt.hpp"

#include <cstddef>
#include <expected>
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

// The command of `success` as a `CommandLine`, or why it cannot be one, to say why nothing
// was placed (CMD-6).
[[nodiscard]] std::expected<Suggestion, CommandLineError> placeable_suggestion(
    const ai::command_reply::Success& success);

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

// Which way a key moves through the recalled requests.
enum class CycleDirection
{
    // Ctrl+Down: the next, newer one.
    Next,
    // Ctrl+Up: the previous, older one.
    Previous,
};

// The direction of `bytes`, one read, if they are exactly Ctrl+Down or Ctrl+Up, and nothing
// else. Any other form, or a read with more in it, is not a cycling key.
[[nodiscard]] std::optional<CycleDirection> cycle_direction(std::string_view bytes);

// Whether `bytes`, one read, hold one or more keys that by readline's defaults only move the
// cursor in `mode`, and nothing else: Left, Right, Ctrl+Left, Ctrl+Right, Home and End in
// their `ESC [` and `ESC O` forms and the `ESC [ n ~` forms of Home and End, in every mode;
// and in emacs mode also `C-a`, `C-e`, `C-b`, `C-f`, `M-b` and `M-f`. Vi command-mode motions
// cannot be told from typed text, so they are not counted. Empty `bytes` are not movement.
[[nodiscard]] bool only_cursor_movement(std::string_view bytes, readline::EditingMode mode);

// The correction `line` adds to `command`, the command Ben placed: the line is exactly that
// command, a space, and text that is not blank (SUG-13). Empty for any other line. It says
// only what the line holds; whether the command is still Ben's is the core's record.
[[nodiscard]] std::optional<std::string> correction_of(std::string_view line, std::string_view command);

// Whether `bytes`, outside a paste, hold a key that leaves the line being typed for another:
// one that walks bash's history (Up, Down, Page Up, Page Down, C-p, C-n, C-r, C-s, M-p, M-n,
// M-<, M->) or clears the line (C-u, C-k). After one, Ben no longer takes the line for the
// command it placed (SUG-13). `paste` is the paste state before these bytes. Keys bound by
// the user, and vi command mode's, cannot be told from typed text and are not recognized.
[[nodiscard]] bool leaves_the_line(std::string_view bytes, readline::PasteTracker paste);

// The line beneath a placed command (SUG-2, D-66), which names the configured AI shortcut.
// It is only drawn on the screen: it is never part of bash's line.
[[nodiscard]] std::string indicator_text(std::string_view shortcut, Charset charset);

// The line beneath a troubleshooting command (SUG-17), which names the focus shortcut that
// opens the explanation. Only drawn on the screen, as `indicator_text` is.
[[nodiscard]] std::string explanation_hint_text(std::string_view focus_shortcut);

} // namespace ben::shell
