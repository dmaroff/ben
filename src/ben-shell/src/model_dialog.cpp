#include "model_dialog.hpp"

#include "prohibited_characters.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ben::shell
{

namespace
{

constexpr char kEsc = '\x1b';

// The byte offset of character `index` (from 0), if `text` has that many characters. Text
// here is valid UTF-8; a byte that is not counts as one character, so this always moves
// forward.
std::optional<std::size_t> char_offset(std::string_view text, std::size_t index)
{
    std::size_t offset = 0;
    for (std::size_t count = 0; offset < text.size(); ++count)
    {
        if (count == index)
        {
            return offset;
        }
        const std::optional<DecodedCharacter> decoded = decode_utf8(text, offset);
        offset += decoded ? decoded->size : 1;
    }
    return std::nullopt;
}

// `text`, valid UTF-8, split into lines of at most `width` characters, at the last space that
// fits when there is one. `width` must not be zero.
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

// Reverse video, for the highlighted model, and back.
constexpr std::string_view kHighlightOn = "\x1b[7m";
constexpr std::string_view kHighlightOff = "\x1b[27m";

// Faint, for the border, and back to normal intensity.
constexpr std::string_view kFaintOn = "\x1b[2m";
constexpr std::string_view kFaintOff = "\x1b[22m";

// Hides the cursor, then clears the screen.
constexpr std::string_view kClearScreen = "\x1b[?25l\x1b[H\x1b[2J";

constexpr std::string_view kKeysSummary = "E: Edit     Esc: Close";
constexpr std::string_view kKeysClose = "Esc: Close";
constexpr std::string_view kKeysList = "Up/Down: Move     Enter: Select     Esc: Cancel";
constexpr std::string_view kReading = "Reading the models this key may use...";

// The box's text is at least this wide when the terminal allows, so a short text does not
// make a cramped box.
constexpr std::size_t kComfortableWidth = 36;

// How the box is drawn: with or without a border, and the blank columns and rows between
// the border and the text. The text must have at least `min_width` columns.
struct Frame
{
    bool border = true;
    std::size_t padding_columns = 0;
    std::size_t padding_rows = 0;
    std::size_t min_width = 1;
};

// Tried in order: the first that fits is drawn. The last, plain text with the title as its
// first line, always fits.
constexpr std::array kFrames = {
    Frame{.border = true, .padding_columns = 2, .padding_rows = 1, .min_width = 24},
    Frame{.border = true, .padding_columns = 1, .padding_rows = 0, .min_width = 12},
    Frame{.border = false, .padding_columns = 0, .padding_rows = 0, .min_width = 1},
};

// The characters of the border, and the dash in the title.
struct Glyphs
{
    std::string_view top_left;
    std::string_view top_right;
    std::string_view bottom_left;
    std::string_view bottom_right;
    std::string_view horizontal;
    std::string_view vertical;
    std::string_view dash;
};

constexpr Glyphs kUnicodeGlyphs{
    .top_left = "\u250c",
    .top_right = "\u2510",
    .bottom_left = "\u2514",
    .bottom_right = "\u2518",
    .horizontal = "\u2500",
    .vertical = "\u2502",
    .dash = "\u2014",
};

constexpr Glyphs kAsciiGlyphs{
    .top_left = "+",
    .top_right = "+",
    .bottom_left = "+",
    .bottom_right = "+",
    .horizontal = "-",
    .vertical = "|",
    .dash = "-",
};

// The columns `text`, valid UTF-8, takes: one for each character.
std::size_t width_of(std::string_view text)
{
    std::size_t count = 0;
    std::size_t offset = 0;
    while (offset < text.size())
    {
        const std::optional<DecodedCharacter> decoded = decode_utf8(text, offset);
        offset += decoded ? decoded->size : 1;
        ++count;
    }
    return count;
}

std::string repeated(std::string_view text, std::size_t count)
{
    std::string result;
    for (std::size_t index = 0; index < count; ++index)
    {
        result += text;
    }
    return result;
}

std::string faint(std::string_view text)
{
    return std::string(kFaintOn) + std::string(text) + std::string(kFaintOff);
}

} // namespace

Charset locale_charset(std::string_view lc_all, std::string_view lc_ctype, std::string_view lang)
{
    std::string_view name = "C";
    for (const std::string_view candidate : {lc_all, lc_ctype, lang})
    {
        if (!candidate.empty())
        {
            name = candidate;
            break;
        }
    }
    std::string lower;
    for (const char character : name)
    {
        lower += static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    }
    return lower.contains("utf-8") || lower.contains("utf8") ? Charset::Utf8 : Charset::Ascii;
}

std::string displayable(std::string_view text)
{
    std::string shown;
    std::size_t offset = 0;
    while (offset < text.size())
    {
        const std::optional<DecodedCharacter> decoded = decode_utf8(text, offset);
        if (!decoded)
        {
            ++offset;
            continue;
        }
        if (!is_prohibited(decoded->character))
        {
            shown.append(text.substr(offset, decoded->size));
        }
        offset += decoded->size;
    }
    return shown;
}

std::string cut_to_width(std::string_view text, std::size_t columns)
{
    std::size_t offset = 0;
    for (std::size_t count = 0; count < columns && offset < text.size(); ++count)
    {
        const std::optional<DecodedCharacter> decoded = decode_utf8(text, offset);
        offset += decoded ? decoded->size : 1;
    }
    return std::string(text.substr(0, offset));
}

ModelDialog::ModelDialog(std::string provider, std::string model, Charset charset)
    : provider_(displayable(provider)), model_(displayable(model)), charset_(charset)
{
}

ModelDialog::Key ModelDialog::decode(unsigned char byte)
{
    switch (escape_)
    {
        case Escape::None:
            if (byte == kEsc)
            {
                escape_ = Escape::Started;
                return Key::None;
            }
            if (byte == '\r' || byte == '\n')
            {
                return Key::Enter;
            }
            if (byte == 'e' || byte == 'E')
            {
                return Key::Edit;
            }
            return Key::None;
        case Escape::Started:
            escape_deadline_.reset();
            if (byte == '[')
            {
                escape_ = Escape::Csi;
                csi_plain_ = true;
                return Key::None;
            }
            if (byte == 'O')
            {
                escape_ = Escape::Ss3;
                return Key::None;
            }
            // `Alt` and a key, which the dialog does not use.
            escape_ = Escape::None;
            return Key::None;
        case Escape::Csi:
            if (byte >= 0x40 && byte <= 0x7e)
            {
                escape_ = Escape::None;
                // Up and Down without modifiers: `ESC [ A` and `ESC [ B`.
                if (csi_plain_ && byte == 'A')
                {
                    return Key::Up;
                }
                if (csi_plain_ && byte == 'B')
                {
                    return Key::Down;
                }
                return Key::None;
            }
            csi_plain_ = false;
            return Key::None;
        case Escape::Ss3:
            escape_ = Escape::None;
            if (byte == 'A')
            {
                return Key::Up;
            }
            if (byte == 'B')
            {
                return Key::Down;
            }
            return Key::None;
    }
    return Key::None;
}

ModelAction ModelDialog::input(std::string_view bytes, readline::Clock::time_point now)
{
    for (const char byte : bytes)
    {
        const bool was_in_paste = paste_.in_paste();
        paste_.observe(std::string_view(&byte, 1));
        // Pasted text, and the marker that ends a paste, are never keys.
        if (was_in_paste)
        {
            continue;
        }
        const Key key = decode(static_cast<unsigned char>(byte));
        if (escape_ == Escape::Started)
        {
            escape_deadline_ = now + kEscapeTimeout;
        }
        switch (key)
        {
            case Key::None:
                break;
            case Key::Edit:
                if (view_ == View::Summary)
                {
                    view_ = View::Loading;
                    error_.clear();
                    escape_ = Escape::None;
                    escape_deadline_.reset();
                    return model_action::List{};
                }
                break;
            case Key::Up:
                if (view_ == View::List && highlighted_ > 0)
                {
                    --highlighted_;
                    error_.clear();
                }
                break;
            case Key::Down:
                if (view_ == View::List && highlighted_ + 1 < models_.options.size())
                {
                    ++highlighted_;
                    error_.clear();
                }
                break;
            case Key::Enter:
                if (view_ == View::List && !models_.options.empty())
                {
                    escape_ = Escape::None;
                    escape_deadline_.reset();
                    return model_action::Choose{.model = models_.options[highlighted_].id};
                }
                break;
        }
    }
    return model_action::Stay{};
}

bool ModelDialog::check_escape_timeout(readline::Clock::time_point now)
{
    if (escape_ != Escape::Started || !escape_deadline_ || now < *escape_deadline_)
    {
        return false;
    }
    escape_ = Escape::None;
    escape_deadline_.reset();
    return true;
}

void ModelDialog::show_models(ModelOptions options)
{
    for (ModelOption& option : options.options)
    {
        option.label = displayable(option.label);
    }
    models_ = std::move(options);
    const auto current = std::ranges::find(models_.options, model_, &ModelOption::id);
    if (current != models_.options.end())
    {
        highlighted_ = static_cast<std::size_t>(current - models_.options.begin());
    }
    else
    {
        highlighted_ = models_.options.empty() ? 0 : std::min(models_.default_index, models_.options.size() - 1);
    }
    top_ = 0;
    error_.clear();
    view_ = models_.options.empty() ? View::Failed : View::List;
    if (models_.options.empty())
    {
        error_ = "No model this key may use works with Ben.";
    }
}

void ModelDialog::show_error(std::string_view message)
{
    error_ = displayable(message);
    if (view_ != View::List)
    {
        view_ = View::Failed;
    }
}

std::size_t ModelDialog::natural_width() const
{
    std::size_t width = 0;
    const auto fit = [&width](std::string_view text)
    {
        width = std::max(width, width_of(text));
    };
    switch (view_)
    {
        case View::Summary:
            fit("Provider: " + provider_);
            fit("Model:    " + model_);
            fit(kKeysSummary);
            break;
        case View::Loading:
            fit(kReading);
            fit(kKeysClose);
            break;
        case View::Failed:
            fit(error_);
            fit(kKeysClose);
            break;
        case View::List:
            fit(std::format("Choose a model ({} of {}):", models_.options.size(), models_.options.size()));
            for (const ModelOption& option : models_.options)
            {
                fit("> " + option.label);
            }
            fit(error_);
            fit(kKeysList);
            break;
    }
    return width;
}

std::vector<ModelDialog::Line> ModelDialog::lines(std::size_t width, std::size_t height)
{
    std::vector<Line> result;
    const auto add = [&result](std::string text, bool highlighted = false)
    {
        result.push_back({.text = std::move(text), .highlighted = highlighted});
    };
    const auto add_wrapped = [&](std::string_view text)
    {
        for (std::string& line : wrap(text, width))
        {
            add(std::move(line));
        }
    };

    switch (view_)
    {
        case View::Summary:
            add_wrapped("Provider: " + provider_);
            add_wrapped("Model:    " + model_);
            add("");
            add_wrapped(kKeysSummary);
            break;
        case View::Loading:
            add_wrapped(kReading);
            add("");
            add_wrapped(kKeysClose);
            break;
        case View::Failed:
            add_wrapped(error_);
            add("");
            add_wrapped(kKeysClose);
            break;
        case View::List:
        {
            std::vector<std::string> footer;
            if (!error_.empty())
            {
                footer = wrap(error_, width);
            }
            for (std::string& line : wrap(kKeysList, width))
            {
                footer.push_back(std::move(line));
            }
            // The heading, two blank lines and the footer.
            const std::size_t fixed = 3 + footer.size();
            const std::size_t count = models_.options.size();
            const std::size_t visible = std::min(count, std::max<std::size_t>(1, height > fixed ? height - fixed : 1));
            // A taller screen, after a resize, may show models above the first in view.
            top_ = std::min(top_, count - visible);
            if (highlighted_ < top_)
            {
                top_ = highlighted_;
            }
            else if (highlighted_ >= top_ + visible)
            {
                top_ = highlighted_ + 1 - visible;
            }
            add(visible < count ? std::format("Choose a model ({} of {}):", highlighted_ + 1, count)
                                : std::string("Choose a model:"));
            add("");
            for (std::size_t index = top_; index < top_ + visible; ++index)
            {
                const bool highlighted = index == highlighted_;
                add((highlighted ? "> " : "  ") + models_.options[index].label, highlighted);
            }
            add("");
            for (std::string& line : footer)
            {
                add(std::move(line));
            }
            break;
        }
    }
    return result;
}

std::string ModelDialog::render(std::uint16_t cols, std::uint16_t rows)
{
    // Never the last column, where some terminals wrap.
    const std::size_t columns = std::max<std::size_t>(cols, 2) - 1;
    const std::size_t height = std::max<std::size_t>(rows, 1);
    const Glyphs& glyphs = charset_ == Charset::Utf8 ? kUnicodeGlyphs : kAsciiGlyphs;
    const std::string title = std::format("Ben {} AI Model", glyphs.dash);

    for (const Frame& frame : kFrames)
    {
        const std::size_t edge = frame.border ? 1 : 0;
        // Without a border, the title and a blank line come first.
        const std::size_t title_rows = frame.border ? 0 : 2;
        const std::size_t outside_columns = 2 * (edge + frame.padding_columns);
        const std::size_t outside_rows = 2 * (edge + frame.padding_rows) + title_rows;
        const bool last = !frame.border;
        if (!last && (columns < outside_columns + frame.min_width || height <= outside_rows))
        {
            continue;
        }
        const std::size_t max_width = columns - std::min(columns - 1, outside_columns);
        const std::size_t max_height = height > outside_rows ? height - outside_rows : 1;
        // The title sits in the top border, between a line and a space on each side.
        const std::size_t wanted = std::max({natural_width(), width_of(title) + 4, kComfortableWidth});
        const std::size_t width = std::min(wanted, max_width);
        std::vector<Line> text = lines(width, max_height);
        if (!last && text.size() > max_height)
        {
            continue;
        }
        if (!frame.border)
        {
            text.insert(text.begin(), {Line{.text = title, .highlighted = false}, Line{}});
        }

        // The rows of the box, each `box_width` columns.
        const std::size_t inner = width + 2 * frame.padding_columns;
        const std::size_t box_width = inner + 2 * edge;
        std::vector<std::string> box;
        const std::string side = frame.border ? faint(glyphs.vertical) : std::string();
        const std::string blank_row = side + std::string(inner, ' ') + side;
        if (frame.border)
        {
            const std::string shown = cut_to_width(title, inner > 4 ? inner - 4 : 0);
            box.push_back(
                faint(std::string(glyphs.top_left) + std::string(glyphs.horizontal)) + " " + shown + " " +
                faint(repeated(glyphs.horizontal, inner - 3 - width_of(shown)) + std::string(glyphs.top_right)));
        }
        for (std::size_t index = 0; index < frame.padding_rows; ++index)
        {
            box.push_back(blank_row);
        }
        for (const Line& line : text)
        {
            const std::string cut = cut_to_width(line.text, width);
            std::string body = cut + std::string(width - width_of(cut), ' ');
            if (line.highlighted)
            {
                body = std::string(kHighlightOn) + body + std::string(kHighlightOff);
            }
            const std::string padding(frame.padding_columns, ' ');
            box.push_back(side + padding + body + padding + side);
        }
        for (std::size_t index = 0; index < frame.padding_rows; ++index)
        {
            box.push_back(blank_row);
        }
        if (frame.border)
        {
            box.push_back(faint(
                std::string(glyphs.bottom_left) + repeated(glyphs.horizontal, inner) +
                std::string(glyphs.bottom_right)));
        }
        box.resize(std::min(box.size(), height));

        // Centred, each row placed with its own cursor position.
        const std::size_t top = (height - box.size()) / 2;
        const std::size_t left = (std::max<std::size_t>(cols, 2) - box_width) / 2;
        std::string screen(kClearScreen);
        for (std::size_t index = 0; index < box.size(); ++index)
        {
            screen += std::format("\x1b[{};{}H", top + index + 1, left + 1);
            screen += box[index];
        }
        return screen;
    }
    // Not reached: the last frame always fits.
    return std::string(kClearScreen);
}

} // namespace ben::shell
