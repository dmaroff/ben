#include "model_dialog.hpp"

#include "chat_preview.hpp"
#include "prohibited_characters.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace ben::shell
{

namespace
{

constexpr char kEsc = '\x1b';

// Reverse video, for the highlighted model, and back.
constexpr std::string_view kHighlightOn = "\x1b[7m";
constexpr std::string_view kHighlightOff = "\x1b[27m";

constexpr std::string_view kTitle = "AI Model";

// A line of the screen, and whether it is highlighted.
struct Line
{
    std::string text;
    bool highlighted = false;
};

} // namespace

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

ModelDialog::ModelDialog(std::string provider, std::string model)
    : provider_(displayable(provider)), model_(displayable(model))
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

std::string ModelDialog::render(std::uint16_t cols, std::uint16_t rows)
{
    // Never the last column, where some terminals wrap.
    const std::size_t width = std::max<std::size_t>(cols, 2) - 1;
    const std::size_t height = std::max<std::size_t>(rows, 1);
    std::vector<Line> lines;
    const auto add = [&lines](std::string text, bool highlighted = false)
    {
        lines.push_back({.text = std::move(text), .highlighted = highlighted});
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
            add(std::string(kTitle));
            add("");
            add("Provider: " + provider_);
            add("Model:    " + model_);
            add("");
            add("E: Edit     Esc: Close");
            break;
        case View::Loading:
            add(std::string(kTitle));
            add("");
            add("Reading the models this key may use...");
            add("");
            add("Esc: Close");
            break;
        case View::Failed:
            add(std::string(kTitle));
            add("");
            add_wrapped(error_);
            add("");
            add("Esc: Close");
            break;
        case View::List:
        {
            std::vector<std::string> error_lines;
            if (!error_.empty())
            {
                error_lines = wrap(error_, width);
            }
            // The title, a blank line, a blank line, the error and the keys.
            const std::size_t fixed = 4 + error_lines.size();
            const std::size_t count = models_.options.size();
            const std::size_t visible = std::min(count, std::max<std::size_t>(1, height > fixed ? height - fixed : 1));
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
            for (std::string& line : error_lines)
            {
                add(std::move(line));
            }
            add("Up/Down: Move     Enter: Select     Esc: Cancel");
            break;
        }
    }

    std::string screen = "\x1b[H\x1b[2J";
    for (std::size_t index = 0; index < lines.size() && index < height; ++index)
    {
        if (index > 0)
        {
            screen += "\r\n";
        }
        const std::string text = cut_to_width(lines[index].text, width);
        if (lines[index].highlighted)
        {
            screen += kHighlightOn;
            screen += text;
            screen += kHighlightOff;
        }
        else
        {
            screen += text;
        }
    }
    return screen;
}

} // namespace ben::shell
