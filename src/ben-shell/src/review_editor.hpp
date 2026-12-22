// Review of the session history in the user's own editor (S6e, D-62, D-75). Private to ben-shell.
//
// The Send step offers the prepared context for review. This module is the part of Review that
// has no screen and no request: it picks the editor, lends it the terminal, reads back what the
// user saved and prepares that text again. The core decides what is shown and what is sent;
// nothing here sends, and nothing here can approve a context (`AuthorizedContext` is made only
// in `Core::send_offer`).
//
// The editor. The `review-editor` setting when there is one, else `$VISUAL`, then `$EDITOR` (each
// when it is not blank), then `nano` if it is on `PATH`, then `vi`. The choice is made once, from
// what is set, and never revisited: an editor that cannot be run, or that fails, is reported, and
// no other editor is tried in its place, so the text is never opened where the user did not choose. The command may
// hold arguments (`code --wait`) and quoting. No shell reads it: `split_editor_command` splits it into
// words, the first is the program, found on `PATH` and started directly, and the file is the last
// argument. `$`, backticks, `~`, `;`, pipes and the like are ordinary characters, never evaluated.
//
// The file. A directory of its own (`0700`) is created inside the private session directory,
// and the text is written to a new file in it (`0600`, never through an existing file or link).
// The directory and everything in it, whatever the editor wrote beside the file (swap, backup
// and lock files), is removed when the editor has ended, on every path, including a failure.
// Ben's session directory is removed at exit in any case.
//
// What an editor may keep that Ben cannot remove, and the user should know: editors with a
// recovery directory elsewhere (Vim and Neovim's `directory`, `undodir` and `viminfo`, Emacs's
// `auto-save-list`, VS Code's backups and local history, JetBrains' local history), their
// own command and search history, and the terminal's scrollback. The text holds only what
// the Send step showed, with sensitive values already replaced, but anything the user types
// into it is outside Ben's reach. An editor that keeps no copy is the safer choice.
//
// The terminal. The editor is started in a process group of its own, which becomes the
// terminal's foreground group, so it receives the keys, Ctrl+C and Ctrl+Z, and the window size
// signal, directly. The terminal gets the settings it had before Ben's raw mode while the editor
// runs, and Ben's raw mode and foreground group back afterwards, on every path. If the editor is
// stopped (Ctrl+Z, or a background read before it was in front), Ben takes the terminal back and
// continues it at once: Ben's own shell is mid-request and has no job to return to. An editor
// that keeps stopping itself is ended. Without a controlling terminal (a test, a terminal
// that is not the user's) the editor is only given its own process group.
//
// The text. `prepare_edited_text` checks the saved file as strictly as an approved context is
// checked, and prepares it as the Send step prepared the original: control characters removed,
// sensitive values replaced by their markers. Nothing is restored: what the user deleted stays
// deleted, and what Ben left out of the original is not put back.

#pragma once

#include "terminal.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace ben::shell
{

// The most bytes of a saved file that are read, and of the text that results (the 64 KiB of an
// approved context).
inline constexpr std::size_t kMaxEditedBytes = 64 * 1024;

// The editor Review uses, and whether the user's `review-editor` setting named it.
struct EditorChoice
{
    std::string command{};
    // True for the `review-editor` setting: its failures name it, as the user chose it.
    bool configured = false;
};

// The editor command line: `configured` (the `review-editor` setting), else `visual`, else `editor`
// (each unless empty or only blanks), else `nano` if an executable of that name is in a directory of
// `path`, else `vi`.
[[nodiscard]] EditorChoice choose_editor(
    std::string_view configured,
    std::string_view visual,
    std::string_view editor,
    std::string_view path);

// The terminal the editor is lent.
struct EditorTerminal
{
    // The descriptors given to the editor as its standard input, and as its standard output and
    // error.
    int input = -1;
    int output = -1;
    // Ben's raw-mode guard for `input`, if it is a terminal: its original settings are in force
    // while the editor runs. Borrowed; null leaves the settings alone.
    const RawModeGuard* modes = nullptr;
};

struct EditorRun
{
    // The editor command line, as `choose_editor` returns it.
    std::string command{};
    // Whether the `review-editor` setting named it, so a failure says so.
    bool configured = false;
    // The private session directory, in which the file's own directory is created.
    std::filesystem::path directory{};
    EditorTerminal terminal{};
    // Asked about every 20 milliseconds while the editor runs; true ends the editor, as when the
    // shell has exited. May be empty.
    std::function<bool()> should_stop{};
};

// Runs the editor on a private file that holds `text`, to the end, and returns the file's bytes
// as saved, at most `kMaxEditedBytes`. The error is the message to show: the editor could not
// start, ended with a failure or a signal (so the text is not taken as saved), was ended, or left
// a file that is too large or cannot be read. The file and its directory are removed on every
// path.
[[nodiscard]] std::expected<std::string, std::string> edit_text(const EditorRun& run, std::string_view text);

// The text a saved file holds, prepared for Send and shown again as it will be sent.
struct EditedText
{
    std::string text{};
    // Control and invisible characters removed.
    std::size_t removed_characters = 0;
    // Values the detector replaced by a marker, which the user typed or pasted.
    std::size_t redactions = 0;
};

// Prepares the bytes the editor saved: rejects text that is empty or only blanks, is not strictly
// valid UTF-8 (nothing is guessed or replaced), or is over `kMaxEditedBytes` before or after
// preparation; removes control and invisible characters (`clean_for_context`, counted) and
// replaces what looks like a secret by its marker (`redact_sensitive`, counted). The error is
// the message to show. Never logs, never quotes the text.
[[nodiscard]] std::expected<EditedText, std::string> prepare_edited_text(std::string_view saved);

} // namespace ben::shell
