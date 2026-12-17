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
    std::optional<std::size_t> command;
    const auto add = [&](std::size_t indent, std::string text, RowStyle style)
    {
        rows.push_back(
            TranscriptRow{
                .indent = indent,
                .text = std::move(text),
                .style = style,
                .exchange = exchange,
                .line = line++,
                .command = command});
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
            if (!failed->hint.empty())
            {
                add_words(failed->hint, margin, RowStyle::Status);
            }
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
            for (std::size_t index = 0; index < reply->commands.size(); ++index)
            {
                const Suggestion& suggestion = reply->commands[index];
                command = index;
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
            command.reset();
            for (const std::string& note : reply->notes)
            {
                add_words(note, margin, RowStyle::Status);
            }
        }
    }
    if (transcript.conversation() == ConversationState::Active)
    {
        exchange = kEndConversation.exchange;
        line = 0;
        command = kEndConversation.index;
        for (std::string& wrapped : wrap_words("[ End conversation ]", inner))
        {
            add(margin, std::move(wrapped), RowStyle::Control);
        }
        command.reset();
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
    automatic_ = false;
}

void TranscriptScroll::show_from(const std::vector<TranscriptRow>& rows, std::size_t height, std::size_t first)
{
    move_to(rows, height, first);
    automatic_ = anchor_.has_value();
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

void TranscriptScroll::reveal(
    const std::vector<TranscriptRow>& rows,
    std::size_t height,
    std::size_t begin,
    std::size_t end)
{
    const std::size_t first = first_row(rows, height);
    if (begin < first)
    {
        move_to(rows, height, begin);
    }
    else if (end > first + height)
    {
        move_to(rows, height, std::min(begin, end - height));
    }
}

namespace
{

// The rows of one command: `[begin, command_end)` show the command itself, and
// `[begin, end)` its description too.
struct CommandRows
{
    CommandRef command;
    std::size_t begin = 0;
    std::size_t command_end = 0;
    std::size_t end = 0;

    // Whether the command is wholly in the view of `height` rows from `first`, or starts in it
    // and is longer than it.
    [[nodiscard]] bool in_view(std::size_t first, std::size_t height) const
    {
        return begin >= first && begin < first + height &&
               (command_end <= first + height || command_end - begin > height);
    }
};

std::vector<CommandRows> command_rows(const std::vector<TranscriptRow>& rows)
{
    std::vector<CommandRows> commands;
    for (std::size_t index = 0; index < rows.size(); ++index)
    {
        const TranscriptRow& row = rows[index];
        if (!row.command)
        {
            continue;
        }
        const CommandRef command{.exchange = row.exchange, .index = *row.command};
        if (commands.empty() || commands.back().command != command)
        {
            commands.push_back({.command = command, .begin = index});
        }
        if (row.style == RowStyle::Command || row.style == RowStyle::Control)
        {
            commands.back().command_end = index + 1;
        }
        commands.back().end = index + 1;
    }
    return commands;
}

} // namespace

bool CommandSelection::visible(
    const std::vector<TranscriptRow>& rows,
    const TranscriptScroll& scroll,
    std::size_t height) const
{
    const std::size_t first = scroll.first_row(rows, height);
    return std::ranges::any_of(
        command_rows(rows),
        [&](const CommandRows& command)
        {
            return selected_ == command.command && command.in_view(first, height);
        });
}

void CommandSelection::show(const std::vector<TranscriptRow>& rows, const TranscriptScroll& scroll, std::size_t height)
{
    if (visible(rows, scroll, height))
    {
        return;
    }
    const std::size_t first = scroll.first_row(rows, height);
    selected_.reset();
    for (const CommandRows& command : command_rows(rows))
    {
        if (command.command != kEndConversation && command.in_view(first, height) &&
            (!selected_ || selected_->exchange != command.command.exchange))
        {
            selected_ = command.command;
        }
    }
}

void CommandSelection::step(
    const std::vector<TranscriptRow>& rows,
    TranscriptScroll& scroll,
    std::size_t height,
    bool forward)
{
    const std::vector<CommandRows> commands = command_rows(rows);
    if (commands.empty())
    {
        selected_.reset();
        return;
    }
    const std::size_t count = commands.size();
    std::size_t next = 0;
    const auto found = std::ranges::find_if(
        commands,
        [this](const CommandRows& command)
        {
            return selected_ == command.command;
        });
    if (found != commands.end())
    {
        const auto at = static_cast<std::size_t>(found - commands.begin());
        next = (at + (forward ? 1 : count - 1)) % count;
    }
    else
    {
        // The first below the top of the view, or the last above its bottom.
        const std::size_t first = scroll.first_row(rows, height);
        next = forward ? 0 : count - 1;
        for (std::size_t index = 0; index < count; ++index)
        {
            const std::size_t at = forward ? count - 1 - index : index;
            if (forward ? commands[at].begin >= first : commands[at].begin < first + height)
            {
                next = at;
            }
        }
    }
    selected_ = commands[next].command;
    scroll.reveal(rows, height, commands[next].begin, commands[next].end);
}

void CommandSelection::follow(
    const std::vector<TranscriptRow>& rows,
    const TranscriptScroll& scroll,
    std::size_t height,
    bool down)
{
    if (visible(rows, scroll, height))
    {
        return;
    }
    const std::size_t first = scroll.first_row(rows, height);
    selected_.reset();
    for (const CommandRows& command : command_rows(rows))
    {
        // Scrolled down, the first in view; scrolled up, the last.
        if (command.command != kEndConversation && command.in_view(first, height) && (!down || !selected_))
        {
            selected_ = command.command;
        }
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
    std::string_view state)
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
        std::string text = titled ? "Ben AI shelf" + std::string(between) : std::string();
        text += focus == ShelfFocus::Bash ? "Bash focus" : "Shelf focus";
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
    std::size_t columns)
{
    std::vector<std::string> lines;
    if (height < kShelfHeaderRows)
    {
        return lines;
    }
    // One column is left free on every row of the conversation, so the last character never waits
    // to wrap. The separator and the header may use it: they are drawn with autowrap off.
    const std::size_t width = columns > 1 ? columns - 1 : 0;
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, width, appearance.utf8);
    const std::size_t view = height - kShelfHeaderRows;
    scroll.settle(rows, view);
    const std::size_t first = scroll.first_row(rows, view);
    lines.push_back(separator_row(columns, appearance.utf8, appearance.focus, appearance.colors));
    const std::string_view state = transcript.conversation() == ConversationState::Active  ? "Conversation active"
                                   : transcript.conversation() == ConversationState::Ended ? "Conversation ended"
                                                                                           : "";
    lines.push_back(header_row(
        columns, appearance.utf8, appearance.focus, appearance.keys, scroll.newer_below(rows, view), appearance.colors,
        state));
    for (std::size_t index = first; index < rows.size() && lines.size() < height; ++index)
    {
        const TranscriptRow& row = rows[index];
        std::string line(row.indent, ' ');
        const bool selected = appearance.focus == ShelfFocus::Shelf && row.command &&
                              appearance.selected == CommandRef{.exchange = row.exchange, .index = *row.command};
        switch (row.style)
        {
            case RowStyle::Command:
                // Reverse video, which shows without colour too.
                line += (selected ? "\x1b[1;7m" : "\x1b[1m") + row.text + "\x1b[0m";
                break;
            case RowStyle::Description:
            case RowStyle::Status:
                line += "\x1b[2m" + row.text + "\x1b[0m";
                break;
            case RowStyle::Control:
                line += (selected ? "\x1b[7m" : "\x1b[2m") + row.text + "\x1b[0m";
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
