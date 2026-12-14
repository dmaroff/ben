#include "chat_preview.hpp"

#include "prohibited_characters.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <utility>

namespace ben::shell
{

namespace
{

// `Ctrl+]`, which closed Chat as it opened it.
constexpr char kCloseKey = '\x1d';

// The longest message, in characters.
constexpr std::size_t kMaxInputChars = 2000;
// The most lines of conversation kept. Older ones are dropped.
constexpr std::size_t kMaxMessages = 200;
// The longest reply shown, in characters. A reply of 2,048 tokens is well within it.
constexpr std::size_t kMaxReplyChars = 16'000;
// The longest choice label shown, in characters.
constexpr std::size_t kMaxLabelChars = 80;
// The most screen lines of a command shown in the list. A longer command shows one line
// fewer and how many more there are; Enter shows all of it.
constexpr std::size_t kMaxListedCommandLines = 3;

constexpr unsigned char kEsc = 0x1b;

// The length in bytes of the character at `offset`. Text here is valid UTF-8; a byte that
// is not counts as one character, so the helpers below always move forward.
std::size_t char_size(std::string_view text, std::size_t offset)
{
    const std::optional<DecodedCharacter> decoded = decode_utf8(text, offset);
    return decoded ? decoded->size : 1;
}

std::size_t char_count(std::string_view text)
{
    std::size_t count = 0;
    for (std::size_t offset = 0; offset < text.size(); offset += char_size(text, offset))
    {
        ++count;
    }
    return count;
}

// The byte offset of character `index` (from 0), if `text` has that many characters.
std::optional<std::size_t> char_offset(std::string_view text, std::size_t index)
{
    std::size_t offset = 0;
    for (std::size_t count = 0; offset < text.size(); ++count)
    {
        if (count == index)
        {
            return offset;
        }
        offset += char_size(text, offset);
    }
    return std::nullopt;
}

// The first `count` characters of `text`, or all of it.
std::string_view take_chars(std::string_view text, std::size_t count)
{
    return text.substr(0, char_offset(text, count).value_or(text.size()));
}

void append_utf8(std::string& text, char32_t character)
{
    const auto byte = [](char32_t value)
    {
        return static_cast<char>(value);
    };
    if (character < 0x80)
    {
        text.push_back(byte(character));
    }
    else if (character < 0x800)
    {
        text.push_back(byte(0xC0 | (character >> 6)));
        text.push_back(byte(0x80 | (character & 0x3F)));
    }
    else if (character < 0x10000)
    {
        text.push_back(byte(0xE0 | (character >> 12)));
        text.push_back(byte(0x80 | ((character >> 6) & 0x3F)));
        text.push_back(byte(0x80 | (character & 0x3F)));
    }
    else
    {
        text.push_back(byte(0xF0 | (character >> 18)));
        text.push_back(byte(0x80 | ((character >> 12) & 0x3F)));
        text.push_back(byte(0x80 | ((character >> 6) & 0x3F)));
        text.push_back(byte(0x80 | (character & 0x3F)));
    }
}

// Whether `bytes` could still become one valid UTF-8 character: a lead byte, then the
// continuation bytes allowed at their positions, too few of them yet.
bool is_incomplete_character(std::string_view bytes)
{
    const auto at = [&](std::size_t index)
    {
        return static_cast<unsigned char>(bytes[index]);
    };
    if (bytes.empty())
    {
        return false;
    }
    const unsigned char lead = at(0);
    std::size_t size = 0;
    unsigned char second_low = 0x80;
    unsigned char second_high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF)
    {
        size = 2;
    }
    else if (lead >= 0xE0 && lead <= 0xEF)
    {
        size = 3;
        second_low = lead == 0xE0 ? 0xA0 : 0x80;  // No overlong forms.
        second_high = lead == 0xED ? 0x9F : 0xBF; // No surrogates.
    }
    else if (lead >= 0xF0 && lead <= 0xF4)
    {
        size = 4;
        second_low = lead == 0xF0 ? 0x90 : 0x80;  // No overlong forms.
        second_high = lead == 0xF4 ? 0x8F : 0xBF; // Nothing above U+10FFFF.
    }
    else
    {
        return false;
    }
    if (bytes.size() >= size)
    {
        return false;
    }
    for (std::size_t index = 1; index < bytes.size(); ++index)
    {
        const unsigned char low = index == 1 ? second_low : 0x80;
        const unsigned char high = index == 1 ? second_high : 0xBF;
        if (at(index) < low || at(index) > high)
        {
            return false;
        }
    }
    return true;
}

// Where the character before byte `offset` of `text`, valid UTF-8, starts. `offset` must be
// at the start of a character or at the end, and not 0.
std::size_t previous_char_start(std::string_view text, std::size_t offset)
{
    std::size_t start = offset - 1;
    while (start > 0 && (static_cast<unsigned char>(text[start]) & 0xC0) == 0x80)
    {
        --start;
    }
    return start;
}

// Text from outside, such as a reply, made safe to show on one line: line breaks and tabs
// become spaces, and characters `CommandLine` rejects are dropped. Bytes that are not UTF-8
// become U+FFFD first.
std::string safe_text(std::string_view text)
{
    const std::string valid = to_utf8_lossy(text);
    std::string safe;
    std::size_t kept = 0;
    std::size_t offset = 0;
    while (offset < valid.size() && kept < kMaxReplyChars)
    {
        const std::optional<DecodedCharacter> decoded = decode_utf8(valid, offset);
        offset += decoded->size;
        char32_t character = decoded->character;
        if (character == U'\r' || character == U'\n' || character == U'\t')
        {
            character = U' ';
        }
        if (!is_prohibited(character))
        {
            append_utf8(safe, character);
            ++kept;
        }
    }
    return safe;
}

std::string_view model_of(const ai::ReplySource& source)
{
    const auto* anthropic = std::get_if<ai::reply_source::Anthropic>(&source);
    return anthropic ? std::string_view{anthropic->model} : std::string_view{};
}

} // namespace

ChatPreview::ChatPreview(ai::ReplySource source) : source_(std::move(source))
{
}

ChatAction ChatPreview::input(std::string_view bytes, readline::Clock::time_point now)
{
    // An ESC left pending by the last read: what follows continues its sequence, unless it
    // came too late, when the ESC was the Escape key.
    const std::optional<readline::Clock::time_point> pending = std::exchange(escape_deadline_, std::nullopt);
    if (pending && now >= *pending)
    {
        escape_ = Escape::None;
        return chat_action::Close{.consumed = 0};
    }
    for (std::size_t index = 0; index < bytes.size(); ++index)
    {
        const auto byte = static_cast<unsigned char>(bytes[index]);
        paste_.observe(bytes.substr(index, 1));
        const Escaped escaped = skip_escape(byte);
        if (escaped == Escaped::Skipped)
        {
            continue;
        }
        if (escaped == Escaped::Up)
        {
            if (focus_ == Focus::Choices)
            {
                highlight(highlighted_ > 0 ? highlighted_ - 1 : 0);
            }
            else if (focus_ == Focus::Command)
            {
                command_top_ = command_top_ > 0 ? command_top_ - 1 : 0;
            }
            continue;
        }
        if (escaped == Escaped::Down)
        {
            if (focus_ == Focus::Choices)
            {
                highlight(highlighted_ + 1);
            }
            else if (focus_ == Focus::Command)
            {
                ++command_top_;
            }
            continue;
        }
        if (escaped == Escaped::PageUp || escaped == Escaped::PageDown)
        {
            page(escaped == Escaped::PageUp ? Page::Up : Page::Down);
            continue;
        }
        if (escaped != Escaped::No)
        {
            // Left, Right, Home, End or Delete: only the input has a cursor.
            if (focus_ == Focus::Input)
            {
                edit(escaped);
            }
            continue;
        }

        const bool in_paste = paste_.in_paste();
        const bool enter = byte == '\r' || byte == '\n';
        if (byte == kCloseKey && !in_paste)
        {
            return chat_action::Close{.consumed = index + 1};
        }
        if (focus_ == Focus::Choices)
        {
            // The list takes only its keys. Pasted or other text is not for it.
            if (in_paste)
            {
                continue;
            }
            if (byte == '\t')
            {
                focus_ = Focus::Input;
            }
            else if (enter)
            {
                focus_ = Focus::Command;
                command_top_ = 0;
            }
            else if (byte >= '1' && byte <= '9')
            {
                highlight(byte - '1');
            }
            continue;
        }
        if (focus_ == Focus::Command)
        {
            if (in_paste)
            {
                continue;
            }
            if (byte == '\t')
            {
                focus_ = Focus::Input;
            }
            else if (enter)
            {
                focus_ = Focus::Choices;
            }
            continue;
        }

        if (byte == '\t' && !in_paste)
        {
            if (!choices_.empty())
            {
                focus_ = Focus::Choices;
                // The list opens on its highlighted choice.
                page_top_.reset();
            }
        }
        else if (enter && !in_paste)
        {
            // While a reply is awaited, Enter keeps the text for later.
            if (!waiting_)
            {
                submit();
            }
        }
        else if (enter || byte == '\t')
        {
            insert(U' ');
        }
        else if (byte == 0x7f || byte == 0x08)
        {
            partial_.clear();
            delete_before_cursor();
        }
        else if (byte <= 0x1f)
        {
            // Other controls do nothing.
            partial_.clear();
        }
        else
        {
            insert_byte(byte);
        }
    }
    if (escape_ == Escape::Started && !paste_.in_paste())
    {
        escape_deadline_ = now + kEscapeTimeout;
    }
    return chat_action::Stay{};
}

bool ChatPreview::check_escape_timeout(readline::Clock::time_point now)
{
    if (escape_deadline_ && now >= *escape_deadline_)
    {
        escape_deadline_.reset();
        escape_ = Escape::None;
        return true;
    }
    return false;
}

std::string ChatPreview::render(std::uint16_t cols_in, std::uint16_t rows_in)
{
    const std::size_t cols = std::max<std::size_t>(cols_in, 20);
    const std::size_t rows = std::max<std::size_t>(rows_in, 5);
    std::string screen = "\x1b[H\x1b[2J";
    const auto line = [&](std::size_t row, std::string_view text)
    {
        screen += std::format("\x1b[{};1H{}", row, take_chars(text, cols));
    };
    const bool anthropic = std::holds_alternative<ai::reply_source::Anthropic>(source_);
    const std::string title =
        anthropic ? std::format("Ben Chat (preview): questions are sent to Anthropic ({}).", model_of(source_))
                  : std::string("Ben Chat (preview): local only, nothing is sent.");
    const std::string_view waiting = anthropic ? "Sending your question to Anthropic..." : "Waiting for a reply...";
    line(1, to_utf8_lossy(title));
    // The hints take the rows they need, from row 2, leaving a blank row and at least one
    // row for content, and the input's row.
    const std::vector<std::string> hints = wrap(this->hints(), cols);
    const std::size_t hint_rows = std::min(hints.size(), rows - 4);
    for (std::size_t offset = 0; offset < hint_rows; ++offset)
    {
        line(2 + offset, hints[offset]);
    }
    // Content fills the rows from `top` to `bottom`. Only the input shows a prompt on the
    // last row; with the list or a command focused, that row holds content too.
    const std::size_t top = 3 + hint_rows;
    const std::size_t bottom = focus_ == Focus::Input ? rows - 1 : rows;
    const std::size_t space = bottom + 1 - top;

    if (focus_ == Focus::Command)
    {
        const std::vector<std::string> lines = command_lines(cols);
        // When the command does not fit, the last row says which lines are in view.
        const bool fits = lines.size() <= space;
        const std::size_t view = fits || space < 2 ? space : space - 1;
        command_top_ = std::min(command_top_, lines.size() > view ? lines.size() - view : 0);
        const std::size_t first = command_top_;
        const std::size_t shown = std::min(lines.size(), first + view) - first;
        for (std::size_t offset = 0; offset < shown; ++offset)
        {
            line(top + offset, lines[first + offset]);
        }
        if (view < space)
        {
            line(bottom, std::format("Lines {}-{} of {}.", first + 1, first + shown, lines.size()));
        }
        screen += std::format("\x1b[{};1H", top);
        return screen;
    }

    const auto [lines, highlighted_line] = conversation_lines(cols, waiting);
    // Paged, the last row says which lines are in view, so one row fewer shows them.
    const bool paged = page_top_.has_value() && space >= 2;
    const std::size_t view = paged ? space - 1 : space;
    std::size_t first = 0;
    if (page_top_)
    {
        // From where Page Up or Page Down left it, kept within the lines.
        first = std::min(*page_top_, lines.size() > view ? lines.size() - view : 0);
        page_top_ = first;
    }
    else
    {
        // The newest lines, unless the highlighted choice would scroll away: then the lines
        // from it on. Its label, and its command's first lines, then fit.
        first = lines.size() > space ? lines.size() - space : 0;
        if (highlighted_line && *highlighted_line < first)
        {
            first = *highlighted_line;
        }
    }
    const std::size_t shown = std::min(lines.size(), first + view) - first;
    conversation_view_ = {.first = first, .shown = shown, .total = lines.size()};
    for (std::size_t offset = 0; offset < shown; ++offset)
    {
        line(top + offset, lines[first + offset]);
    }
    if (paged)
    {
        line(bottom, std::format("Lines {}-{} of {}.", first + 1, first + shown, lines.size()));
    }
    if (highlighted_line)
    {
        // The list has focus: no prompt, and the cursor marks the highlighted choice, or the
        // first row when paging has moved it out of view. The draft is kept for when Tab
        // returns to the input.
        const std::size_t index = *highlighted_line;
        const std::size_t row = index >= first && index < first + shown ? top + index - first : top;
        screen += std::format("\x1b[{};1H", row);
    }
    else
    {
        // As much of the input as fits after the prompt, with the cursor in view. The view
        // moves only as far as it must, and never leaves room unused that text before it could
        // fill, so with the cursor at the end the input's last characters are shown.
        const std::size_t width = cols - 3;
        const std::size_t count = char_count(input_);
        const std::size_t cursor = char_count(std::string_view{input_}.substr(0, cursor_));
        std::size_t first = std::min(input_first_shown_, cursor);
        if (cursor > width)
        {
            first = std::max(first, cursor - width);
        }
        first = std::min(first, count > width ? count - width : 0);
        input_first_shown_ = first;
        const std::string_view visible = std::string_view{input_}.substr(char_offset(input_, first).value_or(0));
        line(rows, std::format("> {}", visible));
        // At the end, the cursor is already after the text.
        if (cursor_ != input_.size())
        {
            screen += std::format("\x1b[{};{}H", rows, 3 + cursor - first);
        }
    }
    return screen;
}

std::string_view ChatPreview::hints() const
{
    switch (focus_)
    {
        case Focus::Choices:
            return "Up/Down or 1-3 highlight, Enter shows the whole command, PgUp/PgDn scroll, Tab returns to the "
                   "input. Esc or Ctrl+] returns to the shell.";
        case Focus::Command:
            return "Up/Down scroll, Enter returns to the choices, Tab returns to the input. Esc or Ctrl+] returns to "
                   "the shell.";
        case Focus::Input:
            break;
    }
    if (!choices_.empty())
    {
        return "Enter asks a question. Tab moves to the choices. PgUp/PgDn scroll. Esc or Ctrl+] returns to the "
               "shell.";
    }
    return "Enter asks a question. PgUp/PgDn scroll. Esc or Ctrl+] returns to the shell.";
}

std::pair<std::vector<std::string>, std::optional<std::size_t>> ChatPreview::conversation_lines(
    std::size_t cols,
    std::string_view waiting) const
{
    const bool list_focused = focus_ == Focus::Choices;
    std::vector<std::string> lines;
    for (const std::string& message : messages_)
    {
        std::ranges::move(wrap(message, cols), std::back_inserter(lines));
    }
    std::optional<std::size_t> highlighted_line;
    for (std::size_t index = 0; index < choices_.size(); ++index)
    {
        const Choice& choice = choices_[index];
        std::string_view marker = " ";
        if (list_focused && index == highlighted_)
        {
            highlighted_line = lines.size();
            marker = ">";
        }
        // The label is wrapped; its further lines line up under its first.
        const std::vector<std::string> label = wrap(choice.label, cols - 5);
        for (std::size_t part = 0; part < label.size(); ++part)
        {
            lines.push_back(
                part == 0 ? std::format("{} {}. {}", marker, index + 1, label[part])
                          : std::format("     {}", label[part]));
        }
        std::vector<std::string> command =
            choice.command ? split_exact(choice.command->text(), cols - 5)
                           : wrap(std::format("(cannot be placed: {})", to_string(choice.command.error())), cols - 5);
        if (command.size() > kMaxListedCommandLines)
        {
            const std::size_t more = command.size() - (kMaxListedCommandLines - 1);
            command.resize(kMaxListedCommandLines - 1);
            command.push_back(std::format("({} more lines)", more));
        }
        for (const std::string& part : command)
        {
            lines.push_back(std::format("     {}", part));
        }
    }
    if (waiting_)
    {
        lines.emplace_back(waiting);
    }
    return {std::move(lines), highlighted_line};
}

std::vector<std::string> ChatPreview::command_lines(std::size_t cols) const
{
    if (highlighted_ >= choices_.size())
    {
        return {};
    }
    const Choice& choice = choices_[highlighted_];
    // Text is wrapped at spaces; only the command is broken at the edge. Kept short, so the
    // command starts in view even on a small screen.
    std::vector<std::string> lines =
        wrap(std::format("Choice {} of {}: {}", highlighted_ + 1, choices_.size(), choice.label), cols);
    const auto append = [&](std::vector<std::string> more)
    {
        std::ranges::move(more, std::back_inserter(lines));
    };
    if (choice.command)
    {
        lines.emplace_back("Exact command:");
        append(split_exact(choice.command->text(), cols));
        lines.emplace_back();
        append(wrap("Bash placement is off in this preview.", cols));
    }
    else
    {
        append(wrap(std::format("Cannot be placed: {}.", to_string(choice.command.error())), cols));
    }
    return lines;
}

std::optional<std::string> ChatPreview::take_submitted()
{
    return std::exchange(submitted_, std::nullopt);
}

void ChatPreview::show_reply(const ai::ReplyResult& result)
{
    waiting_ = false;
    const std::optional<std::string> asked = std::exchange(asked_, std::nullopt);
    if (result && asked)
    {
        // Kept as the provider sent it, choices apart, and at most `kMaxChoices` of them, as
        // Chat lists them.
        ai::Turn turn{.question = *asked, .explanation = result->text, .choices = {}};
        for (const ai::CommandChoice& choice : result->choices)
        {
            if (turn.choices.size() == ai::kMaxChoices)
            {
                break;
            }
            turn.choices.push_back(choice);
        }
        history_.push_back(std::move(turn));
        history_ = ai::recent_turns(std::move(history_));
    }
    // The reply is shown, wherever the conversation was scrolled to.
    page_top_.reset();
    if (!result)
    {
        push_line(std::format("ben: no reply ({})", safe_text(result.error().message)));
        return;
    }
    const ai::Reply& reply = *result;
    const std::string label = std::holds_alternative<ai::reply_source::Anthropic>(reply.source)
                                  ? std::format("claude (Anthropic, {})", to_utf8_lossy(model_of(reply.source)))
                                  : std::string("ben (local stand-in, nothing was sent)");
    const std::string valid = to_utf8_lossy(reply.text);
    const std::string_view text = take_chars(valid, kMaxReplyChars);
    // Each line break starts a line, so there is always a first line, perhaps empty.
    std::size_t start = 0;
    bool first = true;
    while (true)
    {
        const std::size_t end = text.find('\n', start);
        const std::string_view part = text.substr(start, end == std::string_view::npos ? text.npos : end - start);
        push_line(first ? std::format("{}: {}", label, safe_text(part)) : safe_text(part));
        first = false;
        if (end == std::string_view::npos)
        {
            break;
        }
        start = end + 1;
    }
    // The commands come only from the reply's choices, never from its text (AIR-3).
    choices_.clear();
    for (const ai::CommandChoice& choice : reply.choices)
    {
        if (choices_.size() == ai::kMaxChoices)
        {
            break;
        }
        choices_.push_back(
            Choice{
                .label = std::string(take_chars(safe_text(choice.label), kMaxLabelChars)),
                .command = CommandLine::create(choice.command),
            });
    }
}

void ChatPreview::highlight(std::size_t index)
{
    if (focus_ != Focus::Choices)
    {
        return;
    }
    page_top_.reset();
    if (index < choices_.size())
    {
        highlighted_ = index;
    }
}

void ChatPreview::page(Page page)
{
    const auto [first, shown, total] = conversation_view_;
    const bool at_end = first + shown >= total;
    if (focus_ == Focus::Command || total <= shown)
    {
        return;
    }
    // Already showing the newest lines: nothing further down.
    if (!page_top_ && at_end && page == Page::Down)
    {
        return;
    }
    const std::size_t step = std::max<std::size_t>(shown > 0 ? shown - 1 : 0, 1);
    const std::size_t page_top =
        page == Page::Up ? (first > step ? first - step : 0) : std::min(first + step, total - shown);
    page_top_ = page_top;
    // Several Page keys can come in one read, before the next render: each moves on from the
    // last.
    conversation_view_.first = page_top;
}

ChatPreview::Escaped ChatPreview::skip_escape(unsigned char byte)
{
    const auto arrow = [](unsigned char final_byte)
    {
        switch (final_byte)
        {
            case 'A':
                return Escaped::Up;
            case 'B':
                return Escaped::Down;
            case 'C':
                return Escaped::Right;
            case 'D':
                return Escaped::Left;
            case 'H':
                return Escaped::Home;
            case 'F':
                return Escaped::End;
            default:
                return Escaped::Skipped;
        }
    };
    // A control sequence's final byte, with its parameters: an arrow, Home or End without any, or Page Up
    // (`5~`), Page Down (`6~`), Delete (`3~`), Home (`1~` or `7~`) or End (`4~` or `8~`), as
    // terminals send them. With modifiers, such as `5;5~`, it is another key.
    const auto key = [&](CsiParameter parameter, unsigned char final_byte)
    {
        if (parameter.kind == CsiParameter::Kind::None)
        {
            return arrow(final_byte);
        }
        if (parameter.kind == CsiParameter::Kind::Digit && final_byte == '~')
        {
            switch (parameter.digit)
            {
                case '1':
                case '7':
                    return Escaped::Home;
                case '3':
                    return Escaped::Delete;
                case '4':
                case '8':
                    return Escaped::End;
                case '5':
                    return Escaped::PageUp;
                case '6':
                    return Escaped::PageDown;
                default:
                    break;
            }
        }
        return Escaped::Skipped;
    };

    Escaped decoded = Escaped::Skipped;
    switch (escape_)
    {
        case Escape::None:
            if (byte == kEsc)
            {
                partial_.clear();
                escape_ = Escape::Started;
            }
            else
            {
                decoded = Escaped::No;
            }
            break;
        case Escape::Started:
            if (byte == '[')
            {
                escape_ = Escape::Csi;
                csi_parameter_ = {};
            }
            else
            {
                escape_ = byte == 'O' ? Escape::Ss3 : Escape::None;
            }
            break;
        case Escape::Csi:
            if (byte >= 0x40 && byte <= 0x7e)
            {
                escape_ = Escape::None;
                decoded = key(csi_parameter_, byte);
            }
            else if (csi_parameter_.kind == CsiParameter::Kind::None && byte >= '0' && byte <= '9')
            {
                csi_parameter_ = {.kind = CsiParameter::Kind::Digit, .digit = static_cast<char>(byte)};
            }
            else
            {
                csi_parameter_ = {.kind = CsiParameter::Kind::Other};
            }
            break;
        case Escape::Ss3:
            escape_ = Escape::None;
            decoded = arrow(byte);
            break;
    }
    if (paste_.in_paste() && decoded != Escaped::No)
    {
        return Escaped::Skipped;
    }
    return decoded;
}

void ChatPreview::insert_byte(unsigned char byte)
{
    partial_.push_back(static_cast<char>(byte));
    if (const std::optional<DecodedCharacter> decoded = decode_utf8(partial_, 0);
        decoded && decoded->size == partial_.size())
    {
        partial_.clear();
        insert(decoded->character);
        return;
    }
    if (!is_incomplete_character(partial_) || partial_.size() >= 4)
    {
        partial_.clear();
    }
}

void ChatPreview::insert(char32_t character)
{
    if (!is_prohibited(character) && char_count(input_) < kMaxInputChars)
    {
        std::string encoded;
        append_utf8(encoded, character);
        input_.insert(cursor_, encoded);
        cursor_ += encoded.size();
    }
}

void ChatPreview::delete_before_cursor()
{
    if (cursor_ > 0)
    {
        const std::size_t start = previous_char_start(input_, cursor_);
        input_.erase(start, cursor_ - start);
        cursor_ = start;
    }
}

void ChatPreview::edit(Escaped key)
{
    switch (key)
    {
        case Escaped::Left:
            if (cursor_ > 0)
            {
                cursor_ = previous_char_start(input_, cursor_);
            }
            break;
        case Escaped::Right:
            if (cursor_ < input_.size())
            {
                cursor_ += char_size(input_, cursor_);
            }
            break;
        case Escaped::Home:
            cursor_ = 0;
            break;
        case Escaped::End:
            cursor_ = input_.size();
            break;
        case Escaped::Delete:
            if (cursor_ < input_.size())
            {
                input_.erase(cursor_, char_size(input_, cursor_));
            }
            break;
        default:
            break;
    }
}

void ChatPreview::submit()
{
    std::string message = std::exchange(input_, std::string{});
    cursor_ = 0;
    input_first_shown_ = 0;
    bool blank = true;
    for (std::size_t offset = 0; offset < message.size(); offset += char_size(message, offset))
    {
        if (!is_whitespace(decode_utf8(message, offset)->character))
        {
            blank = false;
            break;
        }
    }
    if (blank)
    {
        return;
    }
    push_line(std::format("you: {}", message));
    asked_ = message;
    submitted_ = std::move(message);
    waiting_ = true;
    // The choices belong to the previous reply.
    choices_.clear();
    focus_ = Focus::Input;
    highlighted_ = 0;
    page_top_.reset();
}

void ChatPreview::push_line(std::string line)
{
    if (messages_.size() == kMaxMessages)
    {
        messages_.erase(messages_.begin());
    }
    messages_.push_back(std::move(line));
}

std::vector<std::string> wrap(std::string_view text, std::size_t width)
{
    std::vector<std::string> lines;
    std::string_view rest = text;
    // The byte offset of the first character that does not fit, while one does not.
    while (const std::optional<std::size_t> end = char_offset(rest, width))
    {
        // A word that ends exactly at the edge fits: break at the space after it.
        std::size_t cut = *end;
        if (rest[*end] != ' ')
        {
            const std::size_t space = rest.substr(0, *end).rfind(' ');
            if (space != std::string_view::npos && space > 0)
            {
                cut = space;
            }
        }
        lines.emplace_back(rest.substr(0, cut));
        rest.remove_prefix(cut);
        if (rest.starts_with(' '))
        {
            rest.remove_prefix(1);
        }
    }
    lines.emplace_back(rest);
    return lines;
}

std::vector<std::string> split_exact(std::string_view text, std::size_t width)
{
    std::vector<std::string> lines;
    std::string_view rest = text;
    while (!rest.empty())
    {
        const std::string_view chunk = take_chars(rest, width);
        lines.emplace_back(chunk);
        rest.remove_prefix(chunk.size());
    }
    return lines;
}

} // namespace ben::shell
