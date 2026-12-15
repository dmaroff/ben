#include "toast.hpp"

#include "prohibited_characters.hpp"
#include "utf8.hpp"

#include <algorithm>
#include <array>
#include <format>

namespace ben::shell
{

namespace
{

// ESC is written `\033` here: an octal escape ends after three digits, while `\x1b` would
// also take a hex digit that follows, as in `ESC D` or `ESC 7`.

// Makes sure there is a row below the cursor: index (down one row, scrolling the screen up
// at the bottom), then reverse index (up one row). The cursor ends where it was, on the
// same text, which may have moved up a row.
constexpr std::string_view kMakeRoom = "\033D\033M";

// Saves the cursor, with its colours, then goes to the start of the row below it.
constexpr std::string_view kToRowBelow = "\0337\033D\r";

// Restores the cursor saved by `kToRowBelow`.
constexpr std::string_view kRestoreCursor = "\0338";

// Clears the row, before the toast is drawn on it.
constexpr std::string_view kClearRow = "\x1b[2K";

// Clears from the toast's row to the end of the screen, so a toast that a narrower terminal
// wrapped onto a second row goes too. The rows below the prompt hold nothing else.
constexpr std::string_view kClearBelow = "\x1b[J";

// The default foreground colour, after the toast's.
constexpr std::string_view kDefaultForeground = "\x1b[39m";

// The toast's colour at each step of the fade: greys of the 256-colour palette, from light
// to dark.
constexpr std::array<int, 5> kShades = {250, 247, 244, 241, 238};

// The columns before the message, so it lines up with the prompt's text after Ben's mark.
constexpr std::string_view kIndent = "  ";

// `message` without anything that could move the cursor or disguise the text. Bytes that are
// not UTF-8 become U+FFFD first. At most `columns` characters are kept.
std::string safe_text(std::string_view message, std::size_t columns)
{
    const std::string valid = to_utf8_lossy(message);
    std::string safe;
    std::size_t kept = 0;
    std::size_t offset = 0;
    while (offset < valid.size() && kept < columns)
    {
        const std::optional<DecodedCharacter> decoded = decode_utf8(valid, offset);
        if (!is_prohibited(decoded->character))
        {
            safe.append(valid, offset, decoded->size);
            ++kept;
        }
        offset += decoded->size;
    }
    return safe;
}

// When step `shade` of the fade starts, for steps 1 to 4, and when the toast ends, for 5.
readline::Clock::duration step_start(std::size_t shade, readline::Clock::duration lifetime)
{
    if (shade >= kShades.size())
    {
        return lifetime;
    }
    return lifetime / 2 + static_cast<readline::Clock::rep>(shade - 1) * (lifetime / 8);
}

} // namespace

std::string Toast::show(
    std::string_view message,
    WindowSize size,
    readline::Clock::time_point now,
    readline::Clock::duration lifetime)
{
    // A row for the prompt and one for the toast, and room for some of the message without
    // touching the last column, which could wrap.
    const std::size_t columns = size.columns > 0 ? size.columns - 1u : 0u;
    const std::string text = safe_text(message, columns > kIndent.size() ? columns - kIndent.size() : 0);
    if (size.rows < 2 || text.empty() || !shade_at(readline::Clock::duration::zero(), lifetime))
    {
        return dismiss();
    }
    shown_ = Shown{
        .text = std::string(kIndent) + text,
        .size = size,
        .start = now,
        .lifetime = lifetime,
        .shade = 0,
    };
    return draw();
}

std::optional<readline::Clock::time_point> Toast::deadline() const
{
    if (!shown_)
    {
        return std::nullopt;
    }
    return shown_->start + step_start(shown_->shade + 1, shown_->lifetime);
}

std::string Toast::update(readline::Clock::time_point now, WindowSize size)
{
    if (!shown_)
    {
        return {};
    }
    const std::optional<std::size_t> shade = shade_at(now - shown_->start, shown_->lifetime);
    if (!shade || size != shown_->size)
    {
        return dismiss();
    }
    if (*shade == shown_->shade)
    {
        return {};
    }
    shown_->shade = *shade;
    return draw();
}

std::string Toast::dismiss()
{
    if (!shown_)
    {
        return {};
    }
    shown_.reset();
    return std::string(kMakeRoom) + std::string(kToRowBelow) +
           std::string(rows_below_reserved_ ? kClearRow : kClearBelow) + std::string(kRestoreCursor);
}

std::optional<std::size_t> Toast::shade_at(readline::Clock::duration elapsed, readline::Clock::duration lifetime)
{
    if (elapsed >= lifetime)
    {
        return std::nullopt;
    }
    std::size_t shade = 0;
    while (shade + 1 < kShades.size() && elapsed >= step_start(shade + 1, lifetime))
    {
        ++shade;
    }
    return shade;
}

std::string LineBelow::show(std::string_view text, WindowSize size)
{
    std::string bytes = hide();
    size_ = size;
    // As for the toast: a row for the prompt, one for the line, and the last column untouched.
    const std::size_t columns = size.columns > 0 ? size.columns - 1u : 0u;
    const std::string safe = safe_text(text, columns > kIndent.size() ? columns - kIndent.size() : 0);
    if (size.rows < 2 || safe.empty())
    {
        return bytes;
    }
    drawn_ = true;
    bytes += std::format(
        "{}{}{}\x1b[38;5;{}m{}{}{}{}", kMakeRoom, kToRowBelow, kClearRow, kShades.front(), kIndent, safe,
        kDefaultForeground, kRestoreCursor);
    return bytes;
}

std::string LineBelow::hide()
{
    size_.reset();
    if (!drawn_)
    {
        return {};
    }
    drawn_ = false;
    return std::string(kMakeRoom) + std::string(kToRowBelow) +
           std::string(rows_below_reserved_ ? kClearRow : kClearBelow) + std::string(kRestoreCursor);
}

std::string Toast::draw() const
{
    return std::format(
        "{}{}{}\x1b[38;5;{}m{}{}{}", kMakeRoom, kToRowBelow, kClearRow, kShades.at(shown_->shade), shown_->text,
        kDefaultForeground, kRestoreCursor);
}

std::optional<std::string> TypingEffect::start(
    std::string_view output,
    std::string_view command,
    readline::Clock::time_point now)
{
    const std::size_t at = command.empty() ? std::string_view::npos : output.rfind(command);
    if (at == std::string_view::npos)
    {
        return std::nullopt;
    }
    std::vector<std::size_t> characters;
    for (std::size_t offset = 0; offset < command.size(); ++offset)
    {
        // A byte that does not continue a UTF-8 character starts one.
        if ((static_cast<unsigned char>(command[offset]) & 0xC0) != 0x80)
        {
            characters.push_back(offset);
        }
    }
    if (characters.size() > kMaxTypedCharacters)
    {
        return std::nullopt;
    }
    const readline::Clock::duration duration =
        std::min<readline::Clock::duration>(kTypingDuration, kTypingPerCharacter * characters.size());
    typing_ = Typing{
        .command = std::string(command),
        .tail = std::string(output.substr(at + command.size())),
        .characters = std::move(characters),
        .written = 0,
        .start = now,
        .duration = duration,
        .next = now + kTypingFrame,
    };
    return std::string(output.substr(0, at));
}

std::optional<readline::Clock::time_point> TypingEffect::deadline() const
{
    if (!typing_)
    {
        return std::nullopt;
    }
    return typing_->next;
}

std::string TypingEffect::update(readline::Clock::time_point now)
{
    if (!typing_ || now < typing_->next)
    {
        return {};
    }
    Typing& typing = *typing_;
    const std::size_t total = typing.characters.size();
    if (now - typing.start >= typing.duration)
    {
        return finish();
    }
    // The share of the characters that the time elapsed allows, rounded up.
    const auto elapsed = static_cast<std::size_t>((now - typing.start).count());
    const auto duration = static_cast<std::size_t>(typing.duration.count());
    const std::size_t due = std::min(total, ((total * elapsed) + duration - 1) / duration);
    typing.next = now + kTypingFrame;
    if (due <= typing.written)
    {
        return {};
    }
    const std::size_t from = typing.characters.at(typing.written);
    const std::size_t to = due < total ? typing.characters.at(due) : typing.command.size();
    typing.written = due;
    return typing.command.substr(from, to - from);
}

std::string TypingEffect::finish()
{
    if (!typing_)
    {
        return {};
    }
    const std::size_t from = typing_->written < typing_->characters.size() ? typing_->characters.at(typing_->written)
                                                                           : typing_->command.size();
    std::string rest = typing_->command.substr(from) + typing_->tail;
    typing_.reset();
    return rest;
}

} // namespace ben::shell
