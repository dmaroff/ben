#include "transcript_view.hpp"

#include "prohibited_characters.hpp"
#include "utf8.hpp"

#include <locale.h>
#include <wchar.h>

#include <algorithm>
#include <utility>
#include <variant>

namespace ben::shell
{

namespace
{

// The C library's widths, in a UTF-8 locale of their own: Ben does not set the process's.
class WidthLocale
{
public:
    WidthLocale() : locale_(::newlocale(LC_CTYPE_MASK, "C.UTF-8", locale_t{}))
    {
    }
    WidthLocale(const WidthLocale&) = delete;
    WidthLocale& operator=(const WidthLocale&) = delete;
    ~WidthLocale()
    {
        if (locale_ != locale_t{})
        {
            ::freelocale(locale_);
        }
    }

    [[nodiscard]] int width(char32_t character) const
    {
        if (locale_ == locale_t{})
        {
            return -1;
        }
        const locale_t previous = ::uselocale(locale_);
        const int columns = ::wcwidth(static_cast<wchar_t>(character));
        ::uselocale(previous);
        return columns;
    }

private:
    locale_t locale_;
};

// The character at `offset` of valid UTF-8, and its size in bytes.
DecodedCharacter character_at(std::string_view text, std::size_t offset)
{
    return decode_utf8(text, offset).value_or(DecodedCharacter{.character = 0xFFFD, .size = 1});
}

std::vector<std::string_view> paragraphs(std::string_view text)
{
    std::vector<std::string_view> result;
    while (true)
    {
        const std::size_t end = text.find('\n');
        result.push_back(text.substr(0, end));
        if (end == std::string_view::npos)
        {
            return result;
        }
        text.remove_prefix(end + 1);
    }
}

// Adds `text` to `lines`, broken at any character; the last line may be continued.
void append_characters(std::vector<std::string>& lines, std::size_t& used, std::string_view text, std::size_t width)
{
    for (std::size_t offset = 0; offset < text.size();)
    {
        const DecodedCharacter character = character_at(text, offset);
        const std::size_t columns = display_width(character.character);
        if (used > 0 && used + columns > width)
        {
            lines.emplace_back();
            used = 0;
        }
        lines.back().append(text.substr(offset, character.size));
        used += columns;
        offset += character.size;
    }
}

} // namespace

std::size_t display_width(char32_t character)
{
    if (character >= 0x20 && character < 0x7f)
    {
        return 1;
    }
    static const WidthLocale locale;
    const int columns = locale.width(character);
    return columns < 0 ? 2U : static_cast<std::size_t>(columns);
}

std::size_t text_width(std::string_view text)
{
    std::size_t width = 0;
    for (std::size_t offset = 0; offset < text.size();)
    {
        const DecodedCharacter character = character_at(text, offset);
        width += display_width(character.character);
        offset += character.size;
    }
    return width;
}

std::string sanitized(std::string_view text)
{
    const std::string valid = to_utf8_lossy(text);
    std::string safe;
    safe.reserve(valid.size());
    for (std::size_t offset = 0; offset < valid.size();)
    {
        const DecodedCharacter character = character_at(valid, offset);
        if (character.character == U'\n')
        {
            safe += '\n';
        }
        else if (character.character == U'\t')
        {
            safe += ' ';
        }
        else if (!is_prohibited(character.character))
        {
            safe.append(valid, offset, character.size);
        }
        offset += character.size;
    }
    return safe;
}

std::vector<std::string> wrap_words(std::string_view text, std::size_t width)
{
    std::vector<std::string> lines;
    for (std::string_view paragraph : paragraphs(text))
    {
        lines.emplace_back();
        std::size_t used = 0;
        while (!paragraph.empty())
        {
            const std::size_t start = paragraph.find_first_not_of(' ');
            if (start == std::string_view::npos)
            {
                break;
            }
            paragraph.remove_prefix(start);
            const std::string_view word = paragraph.substr(0, paragraph.find(' '));
            paragraph.remove_prefix(word.size());
            const std::size_t columns = text_width(word);
            if (used > 0 && used + 1 + columns <= width)
            {
                lines.back() += ' ';
                ++used;
            }
            else if (used > 0)
            {
                lines.emplace_back();
                used = 0;
            }
            append_characters(lines, used, word, width);
        }
    }
    return lines;
}

namespace
{

// Below this width a box has no room for a label and a word, so messages are drawn without one.
constexpr std::size_t kMinBoxWidth = 12;

struct BoxGlyphs
{
    std::string_view top_left;
    std::string_view top_right;
    std::string_view bottom_left;
    std::string_view bottom_right;
    std::string_view horizontal;
    std::string_view vertical;
};

constexpr BoxGlyphs kRoundedBox{"╭", "╮", "╰", "╯", "─", "│"};
constexpr BoxGlyphs kPlainBox{"+", "+", "+", "+", "-", "|"};

std::string repeated(std::string_view unit, std::size_t count)
{
    std::string text;
    for (std::size_t index = 0; index < count; ++index)
    {
        text += unit;
    }
    return text;
}

} // namespace

std::vector<TranscriptRow> layout_transcript(
    const Transcript& transcript,
    std::size_t width,
    bool utf8,
    std::string_view context_preview)
{
    std::vector<TranscriptRow> rows;
    if (width == 0)
    {
        return rows;
    }
    const BoxGlyphs& glyphs = utf8 ? kRoundedBox : kPlainBox;
    // Where there is no room for a box, the messages keep to a margin and a label stands above each.
    bool boxed = width >= kMinBoxWidth;
    const std::size_t margin = !boxed && width > 8 ? 1 : 0;
    // Inside a box: its border and one blank column on each side.
    std::size_t inner = boxed ? width - 4 : width - margin;

    std::uint64_t exchange = 0;
    std::size_t line = 0;
    bool by_ben = false;
    std::size_t content_rows = 0;
    const auto add =
        [&](std::size_t indent, std::string text, RowStyle style, std::size_t begin = 0, std::size_t end = 0)
    {
        rows.push_back(
            TranscriptRow{
                .indent = indent,
                .text = std::move(text),
                .style = style,
                .exchange = exchange,
                .line = line++,
                .by_ben = by_ben,
                .content_begin = begin,
                .content_end = end});
    };
    // The empty row that keeps the boxes apart. It ends what came before it.
    const auto add_gap = [&]()
    {
        add(0, "", RowStyle::Gap);
    };
    const auto begin_box = [&](std::string_view label, bool ben)
    {
        by_ben = ben;
        content_rows = 0;
        // A box needs room for its whole label: a long one has none on a narrow terminal, and is
        // then drawn like the others where there is no box.
        boxed = width >= kMinBoxWidth && width >= text_width(label) + 6;
        inner = boxed ? width - 4 : width - margin;
        if (!boxed)
        {
            for (std::string& wrapped : wrap_words(label, width))
            {
                add(margin, std::move(wrapped), RowStyle::Border);
            }
            return;
        }
        std::string top =
            std::string(glyphs.top_left) + std::string(glyphs.horizontal) + " " + std::string(label) + " ";
        const std::size_t fill = width - text_width(top) - 1;
        top += repeated(glyphs.horizontal, fill) + std::string(glyphs.top_right);
        add(0, std::move(top), RowStyle::Border);
    };
    const auto add_row = [&](std::string wrapped, RowStyle style)
    {
        ++content_rows;
        if (!boxed)
        {
            add(margin, std::move(wrapped), style);
            return;
        }
        const std::string left = std::string(glyphs.vertical) + " ";
        const std::size_t pad = inner - std::min(text_width(wrapped), inner);
        const std::size_t length = wrapped.size();
        add(0, left + wrapped + std::string(pad, ' ') + " " + std::string(glyphs.vertical), style, left.size(),
            left.size() + length);
    };
    const auto add_content = [&](std::string_view text, RowStyle style)
    {
        for (std::string& wrapped : wrap_words(sanitized(text), inner))
        {
            add_row(std::move(wrapped), style);
        }
    };
    // As `add_content`, but every character is kept where it is: lines are only broken where they
    // are too wide, never between words and never with blanks dropped. For text the user is to
    // read as it will be sent.
    const auto add_exact = [&](std::string_view text, RowStyle style)
    {
        // Named, as `paragraphs` gives views into it.
        const std::string clean = sanitized(text);
        for (const std::string_view paragraph : paragraphs(clean))
        {
            std::vector<std::string> lines(1);
            std::size_t used = 0;
            append_characters(lines, used, paragraph, inner);
            for (std::string& line : lines)
            {
                add_row(std::move(line), style);
            }
        }
    };
    const auto end_box = [&]()
    {
        if (!boxed)
        {
            return;
        }
        if (content_rows == 0)
        {
            add_content("", RowStyle::Reply);
        }
        add(0,
            std::string(glyphs.bottom_left) + repeated(glyphs.horizontal, width - 2) + std::string(glyphs.bottom_right),
            RowStyle::Border);
    };

    if (transcript.removed_earlier())
    {
        for (std::string& wrapped : wrap_words("Earlier messages were removed.", width - margin))
        {
            add(margin, std::move(wrapped), RowStyle::Status);
        }
        add_gap();
    }
    for (const Exchange& entry : transcript.exchanges())
    {
        if (exchange != 0)
        {
            add_gap();
        }
        exchange = entry.id;
        line = 0;
        begin_box("YOU", false);
        add_content(entry.request, RowStyle::Request);
        end_box();
        add_gap();
        begin_box("BEN AI", true);
        if (std::holds_alternative<Thinking>(entry.outcome))
        {
            add_content("Thinking, please wait...", RowStyle::Status);
        }
        else if (const auto* failed = std::get_if<Failed>(&entry.outcome))
        {
            add_content("Error: " + failed->message, RowStyle::Status);
            if (!failed->hint.empty())
            {
                add_content(failed->hint, RowStyle::Status);
            }
        }
        else if (std::holds_alternative<Cancelled>(entry.outcome))
        {
            add_content("Cancelled", RowStyle::Status);
        }
        else if (const auto* reply = std::get_if<AssistantReply>(&entry.outcome))
        {
            if (!reply->text.empty())
            {
                add_content(reply->text, RowStyle::Reply);
            }
            // A suggested command is placed on the Bash line and nowhere else; the shelf never draws it
            // (D-72). Only what the reply says about it is shown.
            for (const Suggestion& suggestion : reply->commands)
            {
                if (!suggestion.description.empty())
                {
                    add_content(suggestion.description, RowStyle::Description);
                }
            }
            for (const std::string& note : reply->notes)
            {
                add_content(note, RowStyle::Status);
            }
        }
        end_box();
    }
    if (!context_preview.empty())
    {
        // Not an exchange: it is kept nowhere, and is gone once the Send step ends.
        if (exchange != 0 || transcript.removed_earlier())
        {
            add_gap();
        }
        exchange = kContextPreviewExchange;
        line = 0;
        begin_box("CONTEXT TO SEND", false);
        add_exact(context_preview, RowStyle::Request);
        end_box();
    }
    return rows;
}

std::size_t TranscriptScroll::first_row(const std::vector<TranscriptRow>& rows, std::size_t height) const
{
    const std::size_t last_first = rows.size() > height ? rows.size() - height : 0;
    if (!anchor_)
    {
        return last_first;
    }
    // The anchored row, or the nearest to it that there is: rewrapping changes how many rows an
    // exchange has, and an old exchange may be gone.
    std::size_t found = 0;
    for (std::size_t index = 0; index < rows.size(); ++index)
    {
        const TranscriptRow& row = rows[index];
        if (row.exchange < anchor_->exchange || (row.exchange == anchor_->exchange && row.line <= anchor_->line))
        {
            found = index;
        }
    }
    // Never blank rows below the last one while earlier rows could fill them. A pinned reply that fits
    // thus ends the view, with its request above it where there is room, and one taller than the view
    // starts at its first row.
    return std::min(found, last_first);
}

void TranscriptScroll::move_to(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t first)
{
    pinned_ = false;
    if (first + height >= rows.size())
    {
        anchor_.reset();
        return;
    }
    anchor_ = Anchor{.exchange = rows[first].exchange, .line = rows[first].line};
}

void TranscriptScroll::show_from(const std::vector<TranscriptRow>& rows, std::size_t first)
{
    if (first >= rows.size())
    {
        anchor_.reset();
        pinned_ = false;
        return;
    }
    anchor_ = Anchor{.exchange = rows[first].exchange, .line = rows[first].line};
    pinned_ = true;
}

void TranscriptScroll::up(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t count)
{
    const std::size_t first = first_row(rows, height);
    move_to(rows, height, first - std::min(first, count));
}

void TranscriptScroll::down(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t count)
{
    move_to(rows, height, first_row(rows, height) + std::min(count, rows.size()));
}

void TranscriptScroll::home(const std::vector<TranscriptRow>& rows, std::size_t height)
{
    move_to(rows, height, 0);
}

void TranscriptScroll::settle(const std::vector<TranscriptRow>& rows, std::size_t height)
{
    if (anchor_ && !pinned_ && first_row(rows, height) + height >= rows.size())
    {
        anchor_.reset();
    }
}

namespace
{

std::string in_focus_color(std::string row, ShelfFocus focus, const SeparatorColors& colors)
{
    const std::string& color = focus == ShelfFocus::Bash ? colors.bash : colors.shelf;
    return color.empty() || row.empty() ? row : "\x1b[" + color + "m" + row + "\x1b[0m";
}

// As much of the start of `text` as fits in `width` columns.
std::string_view fitting(std::string_view text, std::size_t width)
{
    std::size_t used = 0;
    std::size_t offset = 0;
    while (offset < text.size())
    {
        const DecodedCharacter character = character_at(text, offset);
        used += display_width(character.character);
        if (used > width)
        {
            break;
        }
        offset += character.size;
    }
    return text.substr(0, offset);
}

// `text` in at most `width` columns, ending in a mark where it was cut.
std::string cut(std::string_view text, std::size_t width, bool utf8)
{
    if (text_width(text) <= width)
    {
        return std::string(text);
    }
    const std::string_view mark = utf8 ? "…" : "...";
    const std::size_t mark_width = text_width(mark);
    if (width < mark_width)
    {
        return std::string(fitting(text, width));
    }
    return std::string(fitting(text, width - mark_width)) + std::string(mark);
}

} // namespace

std::string separator_row(std::size_t width, bool utf8, ShelfFocus focus, const SeparatorColors& colors)
{
    const std::string_view rule = utf8 ? "─" : "-";
    std::string row;
    for (std::size_t column = 0; column < width; ++column)
    {
        row += rule;
    }
    return in_focus_color(std::move(row), focus, colors);
}

std::string header_row(
    std::size_t width,
    bool utf8,
    ShelfFocus focus,
    std::string_view keys,
    bool newer_below,
    const SeparatorColors& colors,
    std::string_view state,
    std::string_view short_first)
{
    const std::string_view between = utf8 ? " · " : " - ";
    std::vector<std::string_view> hints;
    while (!keys.empty())
    {
        const std::size_t end = keys.find(between);
        hints.push_back(keys.substr(0, end));
        keys.remove_prefix(end == std::string_view::npos ? keys.size() : end + between.size());
    }
    std::string_view note = utf8 ? "↓ newer messages" : "v newer messages";
    if (!newer_below)
    {
        note = {};
    }
    bool titled = true;
    const auto before_note = [&]
    {
        std::string text = titled ? "Ben AI Shelf" + std::string(between) : std::string();
        text += focus == ShelfFocus::Bash ? "Bash active" : "Viewer active";
        if (!state.empty())
        {
            text += between;
            text += state;
        }
        for (const std::string_view hint : hints)
        {
            text += between;
            text += hint;
        }
        return text;
    };
    const auto after = [&]
    {
        return note.empty() ? std::string() : std::string(between) + std::string(note);
    };
    const auto too_wide = [&]
    {
        return text_width(before_note() + after()) > width;
    };
    if (too_wide() && !note.empty())
    {
        note = utf8 ? "↓ newer" : "v newer";
    }
    // The first of the keys stays: it may say why nothing was placed.
    while (too_wide() && hints.size() > 1)
    {
        hints.pop_back();
    }
    // Then the first key's short form, so that the most needed instruction survives a narrow terminal.
    if (too_wide() && !short_first.empty() && !hints.empty())
    {
        hints.front() = short_first;
    }
    if (too_wide())
    {
        titled = false;
    }
    // The note about newer messages matters more than the rest, which is cut for it.
    const std::size_t note_width = text_width(after());
    std::string text = note_width < width ? cut(before_note(), width - note_width, utf8) + after()
                                          : cut(before_note() + after(), width, utf8);
    if (text.empty())
    {
        return text;
    }
    const std::size_t indent = (width - text_width(text)) / 2;
    return std::string(indent, ' ') + in_focus_color(std::move(text), focus, colors);
}

std::vector<std::string> render_shelf(
    const Transcript& transcript,
    TranscriptScroll& scroll,
    const ShelfAppearance& appearance,
    std::size_t height,
    std::size_t columns,
    std::string_view context_preview)
{
    std::vector<std::string> lines;
    if (height < kShelfHeaderRows)
    {
        return lines;
    }
    // One column is left free on every row of the conversation, so the last character never waits
    // to wrap. The separator and the header may use it: they are drawn with autowrap off.
    const std::size_t width = columns > 1 ? columns - 1 : 0;
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, width, appearance.utf8, context_preview);
    const std::size_t view = height - kShelfHeaderRows;
    scroll.settle(rows, view);
    const std::size_t first = scroll.first_row(rows, view);
    lines.push_back(separator_row(columns, appearance.utf8, appearance.focus, appearance.colors));
    const std::string_view state = transcript.conversation() == ConversationState::Active  ? "Conversation active"
                                   : transcript.conversation() == ConversationState::Ended ? "Conversation ended"
                                                                                           : "";
    lines.push_back(header_row(
        columns, appearance.utf8, appearance.focus, appearance.keys, scroll.newer_below(rows, view), appearance.colors,
        state, appearance.short_first));
    for (std::size_t index = first; index < rows.size() && lines.size() < height; ++index)
    {
        const TranscriptRow& row = rows[index];
        std::string line(row.indent, ' ');
        const auto dim = [](std::string_view text)
        {
            return text.empty() ? std::string{} : "\x1b[2m" + std::string(text) + "\x1b[0m";
        };
        switch (row.style)
        {
            case RowStyle::Border:
            case RowStyle::Description:
            case RowStyle::Status:
                line += dim(row.text);
                break;
            case RowStyle::Gap:
                break;
            case RowStyle::Request:
            case RowStyle::Reply:
                // The border, and the blanks inside it, are dim; the message is in the terminal's own colour.
                line += row.content_begin > 0
                            ? dim(std::string_view(row.text).substr(0, row.content_begin)) +
                                  row.text.substr(row.content_begin, row.content_end - row.content_begin) +
                                  dim(std::string_view(row.text).substr(row.content_end))
                            : row.text;
                break;
        }
        lines.push_back(std::move(line));
    }
    lines.resize(height);
    return lines;
}

} // namespace ben::shell
