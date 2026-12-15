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

std::vector<std::string> wrap_characters(std::string_view text, std::size_t width)
{
    std::vector<std::string> lines;
    for (const std::string_view paragraph : paragraphs(text))
    {
        lines.emplace_back();
        std::size_t used = 0;
        append_characters(lines, used, paragraph, width);
    }
    return lines;
}

std::vector<TranscriptRow> layout_transcript(const Transcript& transcript, std::size_t width, bool utf8)
{
    std::vector<TranscriptRow> rows;
    if (width == 0)
    {
        return rows;
    }
    // Replies stand a column in from the left, and what belongs to a command further in.
    const std::size_t margin = width > 8 ? 1 : 0;
    const std::size_t inner = width - margin;
    const std::size_t hanging = width > 8 ? margin + 2 : 0;
    // A request keeps to the right three quarters, so the two sides are told apart.
    const std::size_t request_width = std::max(width * 3 / 4, std::min<std::size_t>(width, 20));

    std::uint64_t exchange = 0;
    std::size_t line = 0;
    const auto add = [&](std::size_t indent, std::string text, RowStyle style)
    {
        rows.push_back(
            TranscriptRow{
                .indent = indent, .text = std::move(text), .style = style, .exchange = exchange, .line = line++});
    };
    const auto add_words = [&](std::string_view text, std::size_t indent, RowStyle style)
    {
        for (std::string& wrapped : wrap_words(sanitized(text), width - indent))
        {
            add(indent, std::move(wrapped), style);
        }
    };

    if (transcript.removed_earlier())
    {
        add_words("Earlier messages were removed.", margin, RowStyle::Status);
    }
    for (const Exchange& entry : transcript.exchanges())
    {
        exchange = entry.id;
        line = 0;
        for (std::string& wrapped : wrap_words(sanitized(entry.request), request_width))
        {
            const std::size_t used = std::min(text_width(wrapped), width);
            add(width - used, std::move(wrapped), RowStyle::Request);
        }
        if (std::holds_alternative<Thinking>(entry.outcome))
        {
            add_words("Thinking, please wait...", margin, RowStyle::Status);
        }
        else if (const auto* failed = std::get_if<Failed>(&entry.outcome))
        {
            add_words("Error: " + failed->message, margin, RowStyle::Status);
        }
        else if (std::holds_alternative<Cancelled>(entry.outcome))
        {
            add_words("Cancelled", margin, RowStyle::Status);
        }
        else if (const auto* reply = std::get_if<AssistantReply>(&entry.outcome))
        {
            if (!reply->text.empty())
            {
                add_words(reply->text, margin, RowStyle::Reply);
            }
            for (const Suggestion& suggestion : reply->commands)
            {
                const std::size_t command_width = std::max<std::size_t>(inner > 2 ? inner - 2 : inner, 1);
                std::string mark = width > 8 ? (utf8 ? "› " : "> ") : "";
                std::size_t indent = margin;
                for (const std::string& wrapped : wrap_characters(sanitized(suggestion.command.text()), command_width))
                {
                    add(indent, mark + wrapped, RowStyle::Command);
                    mark.clear();
                    indent = hanging;
                }
                if (!suggestion.description.empty())
                {
                    add_words(suggestion.description, hanging, RowStyle::Description);
                }
            }
        }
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
    return std::min(found, last_first);
}

void TranscriptScroll::move_to(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t first)
{
    if (first + height >= rows.size())
    {
        anchor_.reset();
        return;
    }
    anchor_ = Anchor{.exchange = rows[first].exchange, .line = rows[first].line};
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
    if (anchor_ && first_row(rows, height) + height >= rows.size())
    {
        anchor_.reset();
    }
}

std::string separator_row(
    std::size_t width,
    bool utf8,
    ShelfFocus focus,
    std::string_view keys,
    bool newer_below,
    const SeparatorColors& colors)
{
    const std::string_view rule = utf8 ? "─" : "-";
    const std::string_view between = utf8 ? " · " : " - ";
    std::string label = "Ben AI shelf";
    label += between;
    label += focus == ShelfFocus::Bash ? "Bash focus" : "Shelf focus";
    if (!keys.empty())
    {
        label += between;
        label += keys;
    }
    const std::string note = newer_below ? std::string(utf8 ? " ↓" : " v") + " newer messages " : std::string();

    std::string row;
    std::size_t used = 0;
    const auto add = [&](std::string_view text)
    {
        for (std::size_t offset = 0; offset < text.size();)
        {
            const DecodedCharacter character = character_at(text, offset);
            const std::size_t columns = display_width(character.character);
            if (used + columns > width)
            {
                used = width;
                return;
            }
            row.append(text.substr(offset, character.size));
            used += columns;
            offset += character.size;
        }
    };
    const auto rule_up_to = [&](std::size_t end)
    {
        while (used < end && used < width)
        {
            add(rule);
        }
    };
    // The note about newer messages matters more than the label, which is cut for it.
    const std::size_t note_width = text_width(note);
    const std::size_t note_at = note_width > 0 && width > note_width + 2 ? width - note_width - 2 : width;
    const std::size_t whole = width;
    width = note_at;
    rule_up_to(2);
    add(" ");
    add(label);
    add(" ");
    rule_up_to(note_at);
    width = whole;
    if (note_at < whole)
    {
        add(note);
        rule_up_to(whole);
    }
    const std::string& color = focus == ShelfFocus::Bash ? colors.bash : colors.shelf;
    return color.empty() ? row : "\x1b[" + color + "m" + row + "\x1b[0m";
}

std::vector<std::string> render_shelf(
    const Transcript& transcript,
    TranscriptScroll& scroll,
    const ShelfAppearance& appearance,
    std::size_t height,
    std::size_t columns)
{
    std::vector<std::string> lines;
    if (height == 0)
    {
        return lines;
    }
    // One column is left free on every row, so the last character never waits to wrap.
    const std::size_t width = columns > 1 ? columns - 1 : 0;
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, width, appearance.utf8);
    const std::size_t view = height - 1;
    scroll.settle(rows, view);
    const std::size_t first = scroll.first_row(rows, view);
    lines.push_back(separator_row(
        width, appearance.utf8, appearance.focus, appearance.keys, scroll.newer_below(rows, view), appearance.colors));
    for (std::size_t index = first; index < rows.size() && lines.size() < height; ++index)
    {
        const TranscriptRow& row = rows[index];
        std::string line(row.indent, ' ');
        switch (row.style)
        {
            case RowStyle::Command:
                line += "\x1b[1m" + row.text + "\x1b[0m";
                break;
            case RowStyle::Description:
            case RowStyle::Status:
                line += "\x1b[2m" + row.text + "\x1b[0m";
                break;
            case RowStyle::Request:
            case RowStyle::Reply:
                line += row.text;
                break;
        }
        lines.push_back(std::move(line));
    }
    lines.resize(height);
    return lines;
}

} // namespace ben::shell
