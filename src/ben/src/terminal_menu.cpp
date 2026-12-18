#include "terminal_menu.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <format>
#include <utility>

namespace ben::app
{

namespace
{

// The longest sequence after `ESC [` read before it is dropped as broken.
constexpr std::size_t kMaxSequenceBytes = 16;
// The size used when the terminal does not report one.
constexpr TerminalSize kFallbackSize{.rows = 24, .columns = 80};
// The rows that are not choices: the title and the keys.
constexpr std::size_t kFrameRows = 2;

constexpr std::string_view kKeys = "Up/Down: move, Enter: choose, Esc: ";
constexpr std::string_view kHideCursor = "\x1b[?25l";
constexpr std::string_view kShowCursor = "\x1b[?25h";
constexpr std::string_view kHighlight = "\x1b[7m";
constexpr std::string_view kNormal = "\x1b[0m";

bool is_control(unsigned char byte)
{
    return byte < 0x20 || byte == 0x7F;
}

// Hides the cursor while it exists. Shows it again however the menu ends, before the
// terminal's settings are restored.
class HiddenCursor
{
public:
    explicit HiddenCursor(const RawTerminal& terminal) : terminal_(terminal)
    {
        static_cast<void>(terminal_.write(kHideCursor));
    }
    HiddenCursor(const HiddenCursor&) = delete;
    HiddenCursor& operator=(const HiddenCursor&) = delete;
    ~HiddenCursor()
    {
        // The terminal may be gone (SIGHUP); there is nothing else to do then.
        static_cast<void>(terminal_.write(kShowCursor));
    }

private:
    const RawTerminal& terminal_;
};

// Draws the menu's lines in place, replacing what it drew before.
class MenuDrawing
{
public:
    explicit MenuDrawing(const RawTerminal& terminal) : terminal_(terminal)
    {
    }

    [[nodiscard]] TerminalSize size() const
    {
        return terminal_.size().value_or(kFallbackSize);
    }

    [[nodiscard]] bool draw(const std::vector<MenuLine>& lines)
    {
        std::string text = erasing();
        for (std::size_t index = 0; index < lines.size(); ++index)
        {
            if (index > 0)
            {
                text += "\r\n";
            }
            if (lines[index].highlighted)
            {
                text += std::format("{}{}{}", kHighlight, lines[index].text, kNormal);
            }
            else
            {
                text += lines[index].text;
            }
        }
        drawn_ = lines.size();
        return terminal_.write(text);
    }

    // Erases the menu, leaving `last_line`, if any, in its place.
    void finish(std::optional<std::string> last_line)
    {
        std::string text = erasing();
        if (last_line)
        {
            text += *last_line + "\r\n";
        }
        drawn_ = 0;
        static_cast<void>(terminal_.write(text));
    }

private:
    // Back to the start of the menu's first line, and everything from there cleared. Before
    // the first drawing, that is the cursor's line.
    [[nodiscard]] std::string erasing() const
    {
        std::string text = "\r";
        if (drawn_ > 1)
        {
            text += std::format("\x1b[{}A", drawn_ - 1);
        }
        return text + "\x1b[J";
    }

    const RawTerminal& terminal_;
    std::size_t drawn_ = 0;
};

std::string describe_write_error(int error)
{
    return std::format("cannot write to the terminal: {} (os error {})", std::strerror(error), error);
}

} // namespace

std::optional<MenuKey> KeyDecoder::feed(unsigned char byte)
{
    switch (state_)
    {
        case State::Ground:
            if (byte == 0x1B)
            {
                state_ = State::Escape;
                return std::nullopt;
            }
            if (byte == '\r' || byte == '\n')
            {
                return MenuKey::Enter;
            }
            if (byte == 0x03)
            {
                return MenuKey::Cancel;
            }
            return std::nullopt;
        case State::Escape:
            if (byte == '[')
            {
                state_ = State::Csi;
                sequence_length_ = 0;
                return std::nullopt;
            }
            if (byte == 'O')
            {
                state_ = State::Ss3;
                return std::nullopt;
            }
            if (byte == 0x1B)
            {
                // The first was a lone Esc; this one may start a sequence.
                return MenuKey::Escape;
            }
            state_ = State::Ground;
            // A control key acts as itself; `Alt` and an ordinary key is skipped.
            return is_control(byte) ? feed(byte) : std::nullopt;
        case State::Csi:
            if (byte >= 0x40 && byte <= 0x7E)
            {
                state_ = State::Ground;
                // Only a plain `ESC [ A` or `ESC [ B`; with parameters (`ESC [ 1 ; 5 A`,
                // Ctrl+Up) it is another key.
                if (sequence_length_ == 0 && byte == 'A')
                {
                    return MenuKey::Up;
                }
                if (sequence_length_ == 0 && byte == 'B')
                {
                    return MenuKey::Down;
                }
                return std::nullopt;
            }
            if (is_control(byte))
            {
                state_ = State::Ground;
                return feed(byte);
            }
            if (++sequence_length_ > kMaxSequenceBytes)
            {
                state_ = State::Ground;
            }
            return std::nullopt;
        case State::Ss3:
            state_ = State::Ground;
            if (byte == 'A')
            {
                return MenuKey::Up;
            }
            if (byte == 'B')
            {
                return MenuKey::Down;
            }
            return is_control(byte) ? feed(byte) : std::nullopt;
    }
    std::unreachable();
}

bool KeyDecoder::pending() const
{
    return state_ != State::Ground;
}

std::optional<MenuKey> KeyDecoder::timeout()
{
    const bool lone_escape = state_ == State::Escape;
    state_ = State::Ground;
    if (lone_escape)
    {
        return MenuKey::Escape;
    }
    return std::nullopt;
}

MenuSelection::MenuSelection(std::size_t count, std::size_t selected)
    : count_(count), selected_(count == 0 ? 0 : std::min(selected, count - 1))
{
}

void MenuSelection::move_up()
{
    if (selected_ > 0)
    {
        --selected_;
    }
}

void MenuSelection::move_down()
{
    if (selected_ + 1 < count_)
    {
        ++selected_;
    }
}

void MenuSelection::scroll_into_view(std::size_t visible)
{
    visible = std::clamp<std::size_t>(visible, 1, std::max<std::size_t>(count_, 1));
    if (selected_ < top_)
    {
        top_ = selected_;
    }
    else if (selected_ >= top_ + visible)
    {
        top_ = selected_ + 1 - visible;
    }
    // No empty rows below the last choice, also after the terminal grows.
    top_ = std::min(top_, std::max<std::size_t>(count_, 1) - visible);
}

std::size_t MenuSelection::count() const
{
    return count_;
}

std::size_t MenuSelection::selected() const
{
    return selected_;
}

std::size_t MenuSelection::top() const
{
    return top_;
}

std::size_t visible_choices(std::size_t count, TerminalSize size)
{
    const std::size_t room = size.rows > kFrameRows ? size.rows - kFrameRows : 1;
    return std::max<std::size_t>(std::min(count, room), 1);
}

std::string fit_width(std::string_view text, std::size_t columns)
{
    const std::size_t limit = columns > 0 ? columns - 1 : 0;
    std::size_t characters = 0;
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        // Every character starts with a byte that is not a continuation byte.
        if ((static_cast<unsigned char>(text[index]) & 0xC0) != 0x80)
        {
            if (characters == limit)
            {
                return std::string(text.substr(0, index));
            }
            ++characters;
        }
    }
    return std::string(text);
}

std::vector<MenuLine> menu_lines(
    std::string_view title,
    const std::vector<std::string>& labels,
    MenuSelection& selection,
    TerminalSize size,
    EscapeLabel escape)
{
    const std::size_t visible = visible_choices(labels.size(), size);
    selection.scroll_into_view(visible);
    std::vector<MenuLine> lines;
    lines.push_back({.text = fit_width(title, size.columns), .highlighted = false});
    const std::size_t end = std::min(labels.size(), selection.top() + visible);
    for (std::size_t index = selection.top(); index < end; ++index)
    {
        const bool highlighted = index == selection.selected();
        lines.push_back({
            .text = fit_width(std::format("{}{}", highlighted ? "> " : "  ", labels[index]), size.columns),
            .highlighted = highlighted,
        });
    }
    std::string keys(kKeys);
    keys += escape == EscapeLabel::Cancel ? "cancel" : "back";
    if (visible < labels.size())
    {
        keys += std::format("  ({} of {})", selection.selected() + 1, labels.size());
    }
    lines.push_back({.text = fit_width(keys, size.columns), .highlighted = false});
    return lines;
}

std::optional<MenuResult> apply(MenuKey key, MenuSelection& selection)
{
    switch (key)
    {
        case MenuKey::Up:
            selection.move_up();
            return std::nullopt;
        case MenuKey::Down:
            selection.move_down();
            return std::nullopt;
        case MenuKey::Enter:
            return menu_result::Chosen{.index = selection.selected()};
        case MenuKey::Escape:
            return menu_result::Back{};
        case MenuKey::Cancel:
            return menu_result::Cancelled{};
    }
    std::unreachable();
}

std::expected<MenuResult, std::string> choose(
    std::string_view title,
    const std::vector<std::string>& labels,
    std::size_t selected,
    EscapeLabel escape)
{
    if (labels.empty())
    {
        return std::unexpected("there is nothing to choose from");
    }
    RawTerminal terminal;
    if (!terminal.is_open())
    {
        return std::unexpected("a terminal is needed to choose");
    }
    if (auto started = terminal.start(); !started)
    {
        return std::unexpected(std::move(started.error()));
    }
    // Destroyed before `terminal`, so the cursor is shown before the settings are restored.
    const HiddenCursor cursor(terminal);
    MenuDrawing drawing(terminal);
    MenuSelection selection(labels.size(), selected);
    KeyDecoder decoder;

    std::optional<MenuResult> result;
    while (!result)
    {
        if (!drawing.draw(menu_lines(title, labels, selection, drawing.size(), escape)))
        {
            return std::unexpected(describe_write_error(errno));
        }
        // A lone Esc waits a moment for the rest of an arrow key.
        std::expected<TerminalInput, std::string> input =
            terminal.read(decoder.pending() ? std::optional(kEscapeWait) : std::nullopt);
        if (!input)
        {
            drawing.finish(std::nullopt);
            return std::unexpected(std::move(input.error()));
        }
        if (input->finished)
        {
            // A hangup can end the input before its signal is seen: the signal is the reason.
            if (const int signal = terminal.signal(); signal != 0)
            {
                result = menu_result::Signalled{.signal = signal};
            }
            else
            {
                result = menu_result::Cancelled{};
            }
            break;
        }
        if (input->bytes.empty())
        {
            if (const std::optional<MenuKey> key = decoder.timeout())
            {
                result = apply(*key, selection);
            }
            continue;
        }
        for (const char byte : input->bytes)
        {
            if (const std::optional<MenuKey> key = decoder.feed(static_cast<unsigned char>(byte)))
            {
                result = apply(*key, selection);
                if (result)
                {
                    break;
                }
            }
        }
    }

    std::optional<std::string> last_line;
    if (const auto* chosen = std::get_if<menu_result::Chosen>(&*result))
    {
        last_line = fit_width(std::format("{} {}", title, labels[chosen->index]), drawing.size().columns);
    }
    drawing.finish(std::move(last_line));
    return *result;
}

} // namespace ben::app
