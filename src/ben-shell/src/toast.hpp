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
// `ThinkingLine` draws `Thinking, please wait...` on the same row, the same way, while a
// request made with the AI shortcut is pending (ASK-5). It is steady: it does not fade, and
// it stays until the core hides it. As for the toast, the core hides it before anything else
// is displayed, then draws it again below where the cursor is left; after a resize it draws
// it again at the new width.
//
// Neither does any I/O: the core writes what they return.

#pragma once

#include "readline/activation.hpp"
#include "terminal.hpp"

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace ben::shell
{

// How long a toast is shown, unless `show` is given another lifetime.
inline constexpr std::chrono::milliseconds kToastLifetime{2000};

class Toast
{
public:
    // Shows `message` below the cursor, replacing any toast shown, on a terminal of `size`,
    // for `lifetime` from `now`. Characters that could move the cursor are dropped, and the
    // message is cut to the width. On a terminal too small for it, nothing is shown, and any
    // toast shown is removed. Returns what to write.
    [[nodiscard]] std::string show(
        std::string_view message,
        WindowSize size,
        readline::Clock::time_point now,
        readline::Clock::duration lifetime = kToastLifetime);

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

    // The step of the fade at `elapsed` into `lifetime`: 0 is fully visible, 4 the dimmest,
    // and none once the lifetime has ended. Steps 1 to 4 each take an eighth of the
    // lifetime, after the first half.
    [[nodiscard]] static std::optional<std::size_t> shade_at(
        readline::Clock::duration elapsed,
        readline::Clock::duration lifetime);

private:
    struct Shown
    {
        // The text as drawn, already safe and cut to the width.
        std::string text;
        WindowSize size;
        readline::Clock::time_point start;
        readline::Clock::duration lifetime;
        // The step it is drawn in.
        std::size_t shade = 0;
    };

    // Draws `shown_` in its shade.
    [[nodiscard]] std::string draw() const;

    std::optional<Shown> shown_;
};

// What the thinking line says.
inline constexpr std::string_view kThinkingText = "Thinking, please wait...";

class ThinkingLine
{
public:
    // Draws the thinking line below the cursor, for a terminal of `size`, cut to its width,
    // replacing it if it is drawn. On a terminal with fewer than two rows nothing is drawn.
    // Returns what to write.
    [[nodiscard]] std::string show(WindowSize size);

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

private:
    std::optional<WindowSize> size_;
    bool drawn_ = false;
};

} // namespace ben::shell
