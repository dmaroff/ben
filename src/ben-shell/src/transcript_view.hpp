// How the AI shelf shows a `Transcript`: sanitized, wrapped by display width, requests on the
// right and replies on the left, scrolled, under a separator and a header that names the focus (SHF-3,
// SHF-6, SHF-8). Functions of their arguments, with no I/O. Private to ben-shell.

#pragma once

#include "transcript.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell
{

// The columns a terminal gives `character`: 0, 1 or 2. An unknown character counts as 2, so a
// row is cut early rather than late.
[[nodiscard]] std::size_t display_width(char32_t character);
[[nodiscard]] std::size_t text_width(std::string_view text);

// `text` as it may be drawn: invalid UTF-8 replaced, a tab a space, newlines kept, and every
// other character `is_prohibited` names dropped (SEC-11).
[[nodiscard]] std::string sanitized(std::string_view text);

// `text`, already sanitized, in lines of at most `width` columns, broken between words where
// it can be. A character wider than `width` has a line to itself.
[[nodiscard]] std::vector<std::string> wrap_words(std::string_view text, std::size_t width);
// The same, broken at any character with every space kept, for commands.
[[nodiscard]] std::vector<std::string> wrap_characters(std::string_view text, std::size_t width);

enum class RowStyle
{
    Request,
    Reply,
    Command,
    Description,
    // Thinking, an error, a cancellation or a notice.
    Status,
    // `End conversation`.
    Control,
};

struct TranscriptRow
{
    // Blank columns before the text.
    std::size_t indent = 0;
    std::string text{};
    RowStyle style = RowStyle::Reply;
    // The exchange it belongs to, 0 for a notice before them, and which of its rows it is.
    std::uint64_t exchange = 0;
    std::size_t line = 0;
    // For a command's rows and its description's: which of its reply's commands.
    std::optional<std::size_t> command{};
};

// A command of the transcript.
struct CommandRef
{
    std::uint64_t exchange = 0;
    std::size_t index = 0;
    bool operator==(const CommandRef&) const = default;
};

// `End conversation`, selected and scrolled to like a command, after every exchange. Only Tab
// and Shift+Tab select it, so Enter never ends a conversation the user did not choose to end.
inline constexpr CommandRef kEndConversation{.exchange = UINT64_MAX, .index = 0};

// Every row of the transcript in `width` columns, oldest first.
[[nodiscard]] std::vector<TranscriptRow> layout_transcript(const Transcript& transcript, std::size_t width, bool utf8);

// Where the view is in the transcript. It follows the newest row until it is scrolled up, and
// then stays on the same exchange and row, whatever is added, removed or rewrapped (SHF-8).
// `rows` is what `layout_transcript` gave, and `height` the rows the view has.
class TranscriptScroll
{
public:
    [[nodiscard]] bool following() const
    {
        return !anchor_.has_value();
    }
    // Whether the user has not scrolled away from the newest messages: the view follows the
    // newest row, or shows a long reply from its start, where Ben put it.
    [[nodiscard]] bool follows_latest() const
    {
        return !anchor_.has_value() || automatic_;
    }
    // Shows the rows from `first`, or the newest rows where those include it, without taking
    // it as the user's scrolling.
    void show_from(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t first);
    // The index of the first row shown.
    [[nodiscard]] std::size_t first_row(const std::vector<TranscriptRow>& rows, std::size_t height) const;
    [[nodiscard]] bool newer_below(const std::vector<TranscriptRow>& rows, std::size_t height) const
    {
        return first_row(rows, height) + height < rows.size();
    }

    void up(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t count);
    void down(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t count);
    void home(const std::vector<TranscriptRow>& rows, std::size_t height);
    void end()
    {
        anchor_.reset();
    }
    // Moves no further than needed to show the rows from `begin` to before `end`, or their
    // start where they are more than the view has.
    void reveal(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t begin, std::size_t end);
    // A view that shows the newest row, after a resize for example, follows again.
    void settle(const std::vector<TranscriptRow>& rows, std::size_t height);

private:
    struct Anchor
    {
        std::uint64_t exchange = 0;
        std::size_t line = 0;
    };

    void move_to(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t first);

    std::optional<Anchor> anchor_;
    // The anchor was set by `show_from`, not by a key.
    bool automatic_ = false;
};

// The command the shelf's Enter places. The selected command is always one that is in view, as
// far as these functions are called after each change of the view: nothing is placed that the
// user cannot see.
class CommandSelection
{
public:
    [[nodiscard]] const std::optional<CommandRef>& selected() const
    {
        return selected_;
    }

    // Whether the selected command's rows are all shown, or their start where they are more
    // than the view has.
    [[nodiscard]] bool visible(
        const std::vector<TranscriptRow>& rows,
        const TranscriptScroll& scroll,
        std::size_t height) const;

    // Selects `command`, such as a new reply's first.
    void select(CommandRef command)
    {
        selected_ = command;
    }

    void clear()
    {
        selected_.reset();
    }

    // Keeps the selection if it is in view, and otherwise selects the first command in view
    // of the newest exchange that has one there, if any.
    void show(const std::vector<TranscriptRow>& rows, const TranscriptScroll& scroll, std::size_t height);
    // Selects the command after the selected one, or before it, going round, and scrolls to it.
    // With none selected, starts from the view.
    void step(const std::vector<TranscriptRow>& rows, TranscriptScroll& scroll, std::size_t height, bool forward);
    // After the view has scrolled `down` or up: a selection left behind moves to the nearest
    // command in view, if there is one.
    void follow(const std::vector<TranscriptRow>& rows, const TranscriptScroll& scroll, std::size_t height, bool down);

private:
    std::optional<CommandRef> selected_;
};

enum class ShelfFocus
{
    Bash,
    Shelf,
};

// The SGR parameters of the separator, empty for no colour.
struct SeparatorColors
{
    std::string bash{};
    std::string shelf{};
};

// The rows of the shelf above the conversation: the separator and the header.
inline constexpr std::size_t kShelfHeaderRows = 2;

// The separator: an unbroken rule of `width` columns in the colour of the focus.
[[nodiscard]] std::string separator_row(std::size_t width, bool utf8, ShelfFocus focus, const SeparatorColors& colors);

// The header below it, centred in `width` columns, in the same colour: the shelf's title, the
// focus in words, `state` where there is one, so it is clear without colour, what the keys do, and a note when newer
// messages are below. `keys` is a list joined as the header is, the most needed first. Where
// that is too wide, the note is shortened, then keys are left out from the end, then the title,
// and what is left is cut before the note.
[[nodiscard]] std::string header_row(
    std::size_t width,
    bool utf8,
    ShelfFocus focus,
    std::string_view keys,
    bool newer_below,
    const SeparatorColors& colors,
    std::string_view state = {});

struct ShelfAppearance
{
    bool utf8 = true;
    ShelfFocus focus = ShelfFocus::Bash;
    // What the keys do now, such as `F7 closes`.
    std::string keys{};
    SeparatorColors colors{};
    // Highlighted while the shelf has focus.
    std::optional<CommandRef> selected{};
};

// The shelf's rows, `height` of them with the separator and the header first, on a terminal of
// `columns`. Only those two may reach the last column. `scroll` settles to what is shown.
[[nodiscard]] std::vector<std::string> render_shelf(
    const Transcript& transcript,
    TranscriptScroll& scroll,
    const ShelfAppearance& appearance,
    std::size_t height,
    std::size_t columns);

} // namespace ben::shell
