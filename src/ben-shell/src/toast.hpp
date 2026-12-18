// A toast: a brief message on the row below the shell's prompt, which fades and then goes by
// itself (ARCHITECTURE.md, "Toast"). Private to ben-shell.
//
// Ben has no model of the shell's screen, so the toast is drawn relative to the cursor, and
// only where nothing else is: the core shows one only at the prompt, with the cursor at the
// end of the command line, so the row below the cursor is free. Each drawing
// - makes sure that row exists: at the bottom of the screen, it scrolls the screen up one
//   row, as a new line would, and the cursor moves up with the prompt;
// - saves the cursor, draws on that row, and restores the cursor, its colours included.
// So the command line, the cursor and the line buffer never change, and no key is involved.
//
// The cursor must not have moved between drawing the toast and removing it, so the core
// removes it before anything else is displayed: bash's output, the echo of a typed key, the
// alternate screen. A resize removes it too.
//
// The toast fades in steps of foreground colour, from a light grey to a dark one, and is
// removed when its lifetime ends. Only one is shown: a new one replaces it.
//
// `LineBelow` draws a steady line of text on the same row, the same way: `Thinking, please
// wait...` while a request made with the AI shortcut is pending (ASK-5), and the suggestion
// indicator while a suggestion is shown (SUG-2). It does not fade, and it stays until the
// core hides it. As for the toast, the core hides it before anything else is displayed, then
// draws it again below where the cursor is left; after a resize it draws it again at the new
// width.
//
// `TypingEffect` shows a newly placed command as if it were typed (SUG-12). Bash already
// holds the whole command, validated and placed in one step, and readline redraws the line
// with it; the effect only slows that redraw down. It finds the command at the end of the
// redraw's output: everything before it is written at once, which clears the old line and
// draws the prompt again, then the command's characters follow over about half a second,
// then the rest, with any output bash wrote meanwhile. So the terminal receives exactly
// readline's bytes, in their order, and
// readline's state, the cursor and the line buffer are as they would be without it; no key
// is sent, and nothing that bash could run ever holds part of the command. When the command
// is not in the output as one piece, or is long, there is no effect.
//
// None of these does any I/O: the core writes what they return.

#pragma once

#include "readline/activation.hpp"
#include "terminal.hpp"

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell
{

// How long a toast is shown, unless `show` is given another lifetime.
inline constexpr std::chrono::milliseconds kToastLifetime{2000};

class Toast
{
public:
    // Shows `message` below the cursor, replacing any toast shown, on a terminal of `size`,
    // for `lifetime` from `now`. Characters that could move the cursor are dropped, and the
    // message is cut to the width. With `max_lines` over 1 it is wrapped between words onto up
    // to that many rows, as far as the terminal has them, and cut beyond. On a terminal too
    // small for it, nothing is shown, and any toast shown is removed. Returns what to write.
    [[nodiscard]] std::string show(
        std::string_view message,
        WindowSize size,
        readline::Clock::time_point now,
        readline::Clock::duration lifetime = kToastLifetime,
        std::size_t max_lines = 1);

    // Whether a toast is shown.
    [[nodiscard]] bool visible() const
    {
        return shown_.has_value();
    }

    // When `update` next has something to do: the next step of the fade, or the end.
    [[nodiscard]] std::optional<readline::Clock::time_point> deadline() const;

    // Draws the toast in its shade at `now`, or removes it once its lifetime has ended or the
    // terminal is no longer `size`. Returns what to write, empty when nothing changes.
    [[nodiscard]] std::string update(readline::Clock::time_point now, WindowSize size);

    // Removes the toast at once. Returns what to write, empty when none is shown.
    [[nodiscard]] std::string dismiss();

    // While the rows further down belong to the AI shelf, only the toast's own row is cleared.
    void set_rows_below_reserved(bool reserved)
    {
        rows_below_reserved_ = reserved;
    }

    // The step of the fade at `elapsed` into `lifetime`: 0 is fully visible, 4 the dimmest,
    // and none once the lifetime has ended. Steps 1 to 4 each take an eighth of the
    // lifetime, after the first half.
    [[nodiscard]] static std::optional<std::size_t> shade_at(
        readline::Clock::duration elapsed,
        readline::Clock::duration lifetime);

private:
    struct Shown
    {
        // The rows as drawn, already safe and cut to the width. Not empty.
        std::vector<std::string> lines;
        WindowSize size;
        readline::Clock::time_point start;
        readline::Clock::duration lifetime;
        // The step it is drawn in.
        std::size_t shade = 0;
    };

    // Draws `shown_` in its shade.
    [[nodiscard]] std::string draw() const;

    std::optional<Shown> shown_;
    bool rows_below_reserved_ = false;
};

// What the thinking line says.
inline constexpr std::string_view kThinkingText = "Thinking, please wait...";

// A part of a line, in bytes of the text given, drawn with the foreground and background
// exchanged: the option selected in the conversation choice (D-71).
struct Highlight
{
    std::size_t begin = 0;
    std::size_t end = 0;
};

class LineBelow
{
public:
    // Draws `text` below the cursor, for a terminal of `size`, made safe and cut to its width,
    // replacing the line if it is drawn. On a terminal with fewer than two rows nothing is
    // drawn. A `highlight` is drawn in inverse video, as far as the text is not cut; `text`
    // then holds only characters that are the same made safe. Returns what to write.
    [[nodiscard]] std::string show(
        std::string_view text,
        WindowSize size,
        std::optional<Highlight> highlight = std::nullopt);

    // Whether it is drawn.
    [[nodiscard]] bool visible() const
    {
        return drawn_;
    }

    // The size of the last `show` since the line was last hidden, drawn or not.
    [[nodiscard]] std::optional<WindowSize> size() const
    {
        return size_;
    }

    // Removes it. Returns what to write, empty when it is not drawn.
    [[nodiscard]] std::string hide();

    // As `Toast::set_rows_below_reserved`.
    void set_rows_below_reserved(bool reserved)
    {
        rows_below_reserved_ = reserved;
    }

private:
    bool rows_below_reserved_ = false;
    std::optional<WindowSize> size_;
    bool drawn_ = false;
};

// How often more of the command is written.
inline constexpr std::chrono::milliseconds kTypingFrame{16};
// A command with more characters than this appears at once: typing it would be slow to
// watch, and it may wrap, which readline may draw in more than one piece.
inline constexpr std::size_t kMaxTypedCharacters = 160;

class TypingEffect
{
public:
    // Starts typing the last copy of `command` within `output`, bash's output, from `now`, a
    // character each `per_character`.
    // Returns what to write at once: the output before the command. Nothing, and no effect,
    // when the command is empty, too long, or not in the output, or `per_character` is zero; a new start finishes
    // nothing and must follow `finish`.
    [[nodiscard]] std::optional<std::string> start(
        std::string_view output,
        std::string_view command,
        readline::Clock::time_point now,
        std::chrono::milliseconds per_character);

    // How much output is waiting for the command to be written.
    [[nodiscard]] std::size_t waiting_bytes() const
    {
        return typing_ ? typing_->tail.size() : 0;
    }

    // Adds `output`, which bash wrote after, to what is written once the command is: readline
    // may finish its redraw in a second write, such as a move of the cursor. Only while active.
    void append(std::string_view output)
    {
        if (typing_)
        {
            typing_->tail += output;
        }
    }

    // Whether some of the output is still to be written.
    [[nodiscard]] bool active() const
    {
        return typing_.has_value();
    }

    // When `update` next has something to write.
    [[nodiscard]] std::optional<readline::Clock::time_point> deadline() const;

    // The characters due by `now`, and at the end the rest of the output. Empty when there
    // is nothing new.
    [[nodiscard]] std::string update(readline::Clock::time_point now);

    // All that is still to be written, at once, ending the effect. Empty when none is.
    [[nodiscard]] std::string finish();

private:
    struct Typing
    {
        // The command, then what followed it in the output.
        std::string command;
        std::string tail;
        // Where each character of the command starts, in bytes.
        std::vector<std::size_t> characters;
        // How many characters are written.
        std::size_t written = 0;
        readline::Clock::time_point start;
        readline::Clock::duration per_character;
        readline::Clock::time_point next;
    };

    std::optional<Typing> typing_;
};

} // namespace ben::shell
