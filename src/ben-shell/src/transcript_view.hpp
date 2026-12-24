// How the AI shelf shows a `Transcript`: sanitized, wrapped by display width, requests on the
// right and replies on the left, scrolled, under a separator and a header that names the focus (SHF-3,
// SHF-6, SHF-8). Functions of their arguments, with no I/O. Private to ben-shell.

#pragma once

#include "transcript.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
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

// The exchange the rows of the context preview carry. No exchange has it, as ids count from 1.
inline constexpr std::uint64_t kContextPreviewExchange = std::numeric_limits<std::uint64_t>::max();

enum class RowStyle
{
    // A message's text, in the terminal's own colour.
    Request,
    Reply,
    // What a reply says about its command, dim.
    Description,
    // Thinking, an error, a cancellation or a notice, dim.
    Status,
    // A box's top or bottom edge, or the label of a message drawn without one, dim.
    Border,
    // The empty row between messages.
    Gap,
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
    // Whether the row belongs to Ben's message, not the user's.
    bool by_ben = false;
    // The bytes of `text` that are the message, between a box's sides; empty where there is no box.
    std::size_t content_begin = 0;
    std::size_t content_end = 0;
};

// Every row of the transcript in `width` columns, oldest first. Each request and each reply is a box
// with a `YOU` or `BEN AI` label, rounded where `utf8`, and an empty row stands between boxes. Both are
// left-aligned, and text is wrapped inside the box with a blank column before and after it. Below
// kMinBoxWidth columns there are no boxes: a label row stands above the text. A box is exactly `width`
// columns wide.
//
// With a `context_preview` the rows end with one more box, `CONTEXT TO SEND`, holding that text as it is,
// every character kept and lines broken only where too wide (the Send step, S6d). It is not part of
// the transcript, which never holds shell context; its rows belong to `kContextPreviewExchange`.
[[nodiscard]] std::vector<TranscriptRow> layout_transcript(
    const Transcript& transcript,
    std::size_t width,
    bool utf8,
    std::string_view context_preview = {});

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
    // Whether the view is pinned to a reply's first row, where Ben put it: only the user's
    // scrolling takes it away.
    [[nodiscard]] bool pinned() const
    {
        return pinned_;
    }
    // Pins the view to the row `first`, which is the top row shown even where fewer rows follow
    // it than the view has. A resize or a redraw keeps it, as it is the exchange and row that
    // are kept. Scrolling unpins it.
    void show_from(const std::vector<TranscriptRow>& rows, std::size_t first);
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
        pinned_ = false;
    }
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
    bool pinned_ = false;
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
// that is too wide, the note is shortened, then keys are left out from the end (the first stays), then the
// first key is replaced by `short_first` where there is one, then the title, and what is left is cut before the note.
[[nodiscard]] std::string header_row(
    std::size_t width,
    bool utf8,
    ShelfFocus focus,
    std::string_view keys,
    bool newer_below,
    const SeparatorColors& colors,
    std::string_view state = {},
    std::string_view short_first = {});

struct ShelfAppearance
{
    bool utf8 = true;
    ShelfFocus focus = ShelfFocus::Bash;
    // What the keys do now, such as `F7 closes`.
    std::string keys{};
    // The first of the keys in a shorter form, for a narrow terminal. Empty where there is none.
    std::string short_first{};
    SeparatorColors colors{};
};

// The shelf's rows, `height` of them with the separator and the header first, on a terminal of
// `columns`. Only those two may reach the last column. `scroll` settles to what is shown.
[[nodiscard]] std::vector<std::string> render_shelf(
    const Transcript& transcript,
    TranscriptScroll& scroll,
    const ShelfAppearance& appearance,
    std::size_t height,
    std::size_t columns,
    std::string_view context_preview = {});

} // namespace ben::shell
