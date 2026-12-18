// A list to choose from, drawn in place on the terminal (`/dev/tty`), for setup. Private to
// the `ben` program.
//
// The list is drawn below the cursor, not on a screen of its own: a title line, the
// choices, and a line naming the keys. Up and Down move the highlight, Enter chooses, Esc
// goes back, or cancels where the caller says so, and `Ctrl+C` cancels. A list taller than the terminal scrolls so the
// highlighted choice stays in view, and every line is cut to fit the terminal's width, so
// nothing wraps. When the menu ends, the list is erased; a choice leaves one line behind,
// the title and the choice.
//
// The parts that decide what happens are separate from the terminal: `KeyDecoder` turns
// bytes into keys, `MenuSelection` holds the highlight and the scrolling, and `menu_lines`
// gives the text to draw. `choose` connects them to the terminal.
//
// SIGTERM, SIGHUP and SIGINT end the menu, as they end the key prompt, and the terminal's
// settings, the signal handlers and the cursor are always restored (`RawTerminal`).

#pragma once

#include "secret_prompt.hpp"

#include <chrono>
#include <cstddef>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ben::app
{

// How long a lone Esc waits for the rest of an arrow key's sequence. A terminal sends a
// sequence in one write, so only a slow connection splits it.
inline constexpr std::chrono::milliseconds kEscapeWait{100};

// The keys the menu knows. Every other key is ignored.
enum class MenuKey
{
    Up,
    Down,
    Enter,
    Escape,
    // `Ctrl+C`.
    Cancel,
};

// Turns the bytes of the terminal's input into keys, one byte at a time, however the
// input is split. Up and Down arrive as `ESC [ A` and `ESC [ B`, or `ESC O A` and `ESC O B`
// when the terminal is in application mode. Esc is a lone `ESC`, so it is known only when
// nothing follows it: `timeout`, after `kEscapeWait`. Other sequences, such as Home or a
// paste marker, are skipped whole, and so is `ESC` followed by an ordinary key (`Alt` and
// that key).
class KeyDecoder
{
public:
    // The key this byte completes, if any.
    [[nodiscard]] std::optional<MenuKey> feed(unsigned char byte);

    // Whether the bytes so far may still become a key.
    [[nodiscard]] bool pending() const;

    // Nothing more came: a lone `ESC` is Esc, and an unfinished sequence is dropped.
    [[nodiscard]] std::optional<MenuKey> timeout();

private:
    enum class State
    {
        Ground,
        // After `ESC`.
        Escape,
        // After `ESC [`, until the sequence's final byte.
        Csi,
        // After `ESC O`.
        Ss3,
    };

    State state_ = State::Ground;
    std::size_t sequence_length_ = 0;
};

// The highlighted choice, and the first choice in view when the list is scrolled.
class MenuSelection
{
public:
    // `selected` is kept within the list.
    MenuSelection(std::size_t count, std::size_t selected);

    // Stops at the first and the last choice.
    void move_up();
    void move_down();

    // Scrolls as little as possible so the highlighted choice is among the `visible`
    // choices shown from `top`.
    void scroll_into_view(std::size_t visible);

    [[nodiscard]] std::size_t count() const;
    [[nodiscard]] std::size_t selected() const;
    [[nodiscard]] std::size_t top() const;

private:
    std::size_t count_;
    std::size_t selected_;
    std::size_t top_ = 0;
};

// How many choices fit: all of them, or as many as leave room for the title and the keys.
// At least one.
[[nodiscard]] std::size_t visible_choices(std::size_t count, TerminalSize size);

// `text`, cut to fit in `columns` without reaching the last column, where some terminals
// wrap. Each character counts as one column.
[[nodiscard]] std::string fit_width(std::string_view text, std::size_t columns);

// A line of the menu, as it is drawn.
struct MenuLine
{
    std::string text;
    bool highlighted = false;

    bool operator==(const MenuLine&) const = default;
};

// How the line of keys names Esc. Esc always ends the menu with `menu_result::Back`; the
// caller decides what that does, and says so: back to an earlier step, or cancelling.
enum class EscapeLabel
{
    Back,
    Cancel,
};

// The lines to draw for the choices in view: the title, one line for each choice, the
// highlighted one marked, and the keys, Esc named by `escape`, with the position when the
// list does not fit. Every line fits in `size.columns`. Scrolls `selection` to keep its
// choice in view.
[[nodiscard]] std::vector<MenuLine> menu_lines(
    std::string_view title,
    const std::vector<std::string>& labels,
    MenuSelection& selection,
    TerminalSize size,
    EscapeLabel escape);

// The alternatives of `MenuResult`: how the menu ended.
namespace menu_result
{

struct Chosen
{
    std::size_t index = 0;

    bool operator==(const Chosen&) const = default;
};

// Esc: back to the previous step.
struct Back
{
    bool operator==(const Back&) const = default;
};

// `Ctrl+C`, or the terminal went away.
struct Cancelled
{
    bool operator==(const Cancelled&) const = default;
};

struct Signalled
{
    int signal = 0;

    bool operator==(const Signalled&) const = default;
};

} // namespace menu_result

using MenuResult = std::variant<menu_result::Chosen, menu_result::Back, menu_result::Cancelled, menu_result::Signalled>;

// What one key does to the menu: the result when it ends the menu.
[[nodiscard]] std::optional<MenuResult> apply(MenuKey key, MenuSelection& selection);

// Shows the menu on the terminal with `labels` (at least one) and `selected` highlighted,
// Esc named by `escape`, and waits for a choice. The error is a message to show.
[[nodiscard]] std::expected<MenuResult, std::string> choose(
    std::string_view title,
    const std::vector<std::string>& labels,
    std::size_t selected,
    EscapeLabel escape);

} // namespace ben::app
