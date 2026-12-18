#include "output_capture.hpp"

#include <algorithm>
#include <utility>

namespace ben::shell
{

namespace
{

constexpr unsigned char kEscape = 0x1B;
constexpr unsigned char kBell = 0x07;
// CAN and SUB end any sequence in progress, as terminals do.
constexpr unsigned char kCancel = 0x18;
constexpr unsigned char kSubstitute = 0x1A;
constexpr char32_t kReplacement = 0xFFFD;
// Enough for any parameters that set or reset the alternate screen.
constexpr std::size_t kMaxControlSequence = 64;

void append_utf8(char32_t c, std::string& out)
{
    if (c < 0x80)
    {
        out.push_back(static_cast<char>(c));
    }
    else if (c < 0x800)
    {
        out.push_back(static_cast<char>(0xC0 | (c >> 6)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
    else if (c < 0x10000)
    {
        out.push_back(static_cast<char>(0xE0 | (c >> 12)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
    else
    {
        out.push_back(static_cast<char>(0xF0 | (c >> 18)));
        out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

bool is_continuation(char byte)
{
    return (static_cast<unsigned char>(byte) & 0xC0) == 0x80;
}

// Whether `parameters`, a private mode list such as `?1049` or `?1;1049`, names one of the
// alternate screen's modes.
bool names_alternate_screen(std::string_view parameters)
{
    if (parameters.empty() || parameters.front() != '?')
    {
        return false;
    }
    parameters.remove_prefix(1);
    while (!parameters.empty())
    {
        const std::size_t end = std::min(parameters.find(';'), parameters.size());
        const std::string_view mode = parameters.substr(0, end);
        if (mode == "1049" || mode == "1047" || mode == "47")
        {
            return true;
        }
        parameters.remove_prefix(std::min(end + 1, parameters.size()));
    }
    return false;
}

char ascii_lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal_ignoring_case(std::string_view a, std::string_view b)
{
    return std::ranges::equal(
        a, b,
        [](char x, char y)
        {
            return ascii_lower(x) == ascii_lower(y);
        });
}

} // namespace

void OutputSanitizer::push(std::string_view bytes, std::string& text)
{
    for (const char byte : bytes)
    {
        feed(static_cast<unsigned char>(byte), text);
    }
}

void OutputSanitizer::finish(std::string& text)
{
    if (remaining_ > 0)
    {
        remaining_ = 0;
        character(kReplacement, text);
    }
    state_ = State::Text;
    if (!line_.empty())
    {
        commit_line(text);
    }
}

void OutputSanitizer::feed(unsigned char byte, std::string& text)
{
    switch (state_)
    {
        case State::Text:
            if (byte == kEscape)
            {
                if (remaining_ > 0)
                {
                    remaining_ = 0;
                    character(kReplacement, text);
                }
                state_ = State::Escape;
                return;
            }
            decode(byte, text);
            return;
        case State::Escape:
            if (byte == '[')
            {
                csi_.clear();
                csi_overflow_ = false;
                state_ = State::Csi;
            }
            else if (byte == ']' || byte == 'P' || byte == '_' || byte == '^' || byte == 'X')
            {
                string_is_osc_ = byte == ']';
                state_ = State::String;
            }
            else if (byte >= 0x20 && byte <= 0x2F)
            {
                state_ = State::EscapeIntermediate;
            }
            else if (byte == kEscape)
            {
                // Starts again.
            }
            else if (byte >= 0x30 && byte <= 0x7E)
            {
                // A two-byte sequence, such as `ESC 7` or `ESC M`.
                state_ = State::Text;
            }
            else
            {
                // Not a sequence: the byte is read as text.
                state_ = State::Text;
                if (byte != kCancel && byte != kSubstitute)
                {
                    decode(byte, text);
                }
            }
            return;
        case State::EscapeIntermediate:
            if (byte >= 0x20 && byte <= 0x2F)
            {
                return;
            }
            if (byte == kEscape)
            {
                state_ = State::Escape;
                return;
            }
            state_ = State::Text;
            if (byte < 0x30 && byte != kCancel && byte != kSubstitute)
            {
                decode(byte, text);
            }
            return;
        case State::Csi:
            if (byte >= 0x20 && byte <= 0x3F)
            {
                if (csi_.size() < kMaxControlSequence)
                {
                    csi_.push_back(static_cast<char>(byte));
                }
                else
                {
                    csi_overflow_ = true;
                }
            }
            else if (byte >= 0x40 && byte <= 0x7E)
            {
                end_control_sequence(byte);
                state_ = State::Text;
            }
            else if (byte == kEscape)
            {
                state_ = State::Escape;
            }
            else if (byte == kCancel || byte == kSubstitute)
            {
                state_ = State::Text;
            }
            else if (byte < 0x20)
            {
                // A control character inside a sequence takes effect, as on a terminal.
                character(byte, text);
            }
            else
            {
                state_ = State::Text;
                decode(byte, text);
            }
            return;
        case State::String:
            if ((byte == kBell && string_is_osc_) || byte == kCancel || byte == kSubstitute)
            {
                state_ = State::Text;
            }
            else if (byte == kEscape)
            {
                state_ = State::StringEscape;
            }
            return;
        case State::StringEscape:
            if (byte == '\\')
            {
                state_ = State::Text;
                return;
            }
            // Any other ESC ends the string and starts a new sequence.
            state_ = State::Escape;
            feed(byte, text);
            return;
    }
}

void OutputSanitizer::decode(unsigned char byte, std::string& text)
{
    if (remaining_ > 0)
    {
        if (byte >= next_low_ && byte <= next_high_)
        {
            partial_ = (partial_ << 6) | (byte & 0x3F);
            next_low_ = 0x80;
            next_high_ = 0xBF;
            if (--remaining_ == 0)
            {
                character(partial_, text);
            }
            return;
        }
        remaining_ = 0;
        character(kReplacement, text);
    }
    next_low_ = 0x80;
    next_high_ = 0xBF;
    if (byte < 0x80)
    {
        character(byte, text);
    }
    else if (byte >= 0xC2 && byte <= 0xDF)
    {
        partial_ = byte & 0x1F;
        remaining_ = 1;
    }
    else if (byte >= 0xE0 && byte <= 0xEF)
    {
        partial_ = byte & 0x0F;
        remaining_ = 2;
        next_low_ = byte == 0xE0 ? 0xA0 : 0x80;  // No overlong forms.
        next_high_ = byte == 0xED ? 0x9F : 0xBF; // No surrogates.
    }
    else if (byte >= 0xF0 && byte <= 0xF4)
    {
        partial_ = byte & 0x07;
        remaining_ = 3;
        next_low_ = byte == 0xF0 ? 0x90 : 0x80;  // No overlong forms.
        next_high_ = byte == 0xF4 ? 0x8F : 0xBF; // Nothing above U+10FFFF.
    }
    else
    {
        character(kReplacement, text);
    }
}

void OutputSanitizer::character(char32_t c, std::string& text)
{
    if (alternate_screen_)
    {
        return;
    }
    if (c == '\n')
    {
        commit_line(text);
        text.push_back('\n');
        return;
    }
    if (c == '\r')
    {
        column_ = 0;
        return;
    }
    if (c == '\b')
    {
        column_ -= column_ > 0 ? 1 : 0;
        return;
    }
    if ((c < 0x20 && c != '\t') || (c >= 0x7F && c <= 0x9F))
    {
        return;
    }
    if (column_ < line_.size())
    {
        line_[column_] = c;
    }
    else
    {
        line_.push_back(c);
    }
    ++column_;
    if (line_.size() >= kMaxSanitizedLine)
    {
        commit_line(text);
    }
}

void OutputSanitizer::end_control_sequence(unsigned char final_byte)
{
    if (csi_overflow_ || (final_byte != 'h' && final_byte != 'l') || !names_alternate_screen(csi_))
    {
        return;
    }
    alternate_screen_ = final_byte == 'h';
    used_alternate_screen_ = used_alternate_screen_ || alternate_screen_;
}

void OutputSanitizer::commit_line(std::string& text)
{
    for (const char32_t c : line_)
    {
        append_utf8(c, text);
    }
    line_.clear();
    column_ = 0;
}

TokenRedactor::TokenRedactor(std::string token) : token_(std::move(token))
{
}

void TokenRedactor::push(std::string_view text, std::string& out)
{
    held_.append(text);
    const std::string_view held = held_;
    const std::size_t length = token_.size();
    std::size_t index = 0;
    while (index < held.size())
    {
        const std::string_view rest = held.substr(index);
        if (rest.size() >= length && equal_ignoring_case(rest.substr(0, length), token_))
        {
            out.append(kRedactedToken);
            index += length;
        }
        else if (rest.size() < length && equal_ignoring_case(rest, std::string_view(token_).substr(0, rest.size())))
        {
            // Could be the start of a token: held until the next text decides.
            break;
        }
        else
        {
            out.push_back(held[index]);
            ++index;
        }
    }
    held_.erase(0, index);
}

void TokenRedactor::finish(std::string& out)
{
    out.append(held_);
    held_.clear();
}

BoundedText::BoundedText(std::size_t limit) : head_limit_(limit / 4), tail_limit_(limit - limit / 4)
{
}

void BoundedText::push(std::string_view text)
{
    total_ += text.size();
    if (!head_done_)
    {
        std::size_t take = std::min(head_limit_ - head_.size(), text.size());
        // Never part of a character.
        while (take > 0 && take < text.size() && is_continuation(text[take]))
        {
            --take;
        }
        head_.append(text.substr(0, take));
        text.remove_prefix(take);
        head_done_ = !text.empty();
    }
    tail_.append(text);
    if (tail_.size() > 2 * tail_limit_)
    {
        tail_.erase(0, tail_.size() - tail_limit_);
    }
}

BoundedText::Result BoundedText::take()
{
    if (total_ <= head_.size() + tail_limit_)
    {
        // Nothing was dropped from the tail: the text is whole.
        Result whole{.text = std::move(head_), .truncated = false};
        whole.text.append(tail_);
        return whole;
    }
    // Room for the line that says what was left out.
    constexpr std::size_t kMarkerRoom = 64;
    std::size_t head_end = head_.size();
    const std::size_t head_search = head_end > kLineBoundarySearch ? head_end - kLineBoundarySearch : 0;
    if (const std::size_t newline = head_.rfind('\n'); newline != std::string::npos && newline >= head_search)
    {
        head_end = newline + 1;
    }
    const std::size_t keep = std::min(tail_.size(), tail_limit_ - kMarkerRoom);
    std::size_t tail_start = tail_.size() - keep;
    while (tail_start < tail_.size() && is_continuation(tail_[tail_start]))
    {
        ++tail_start;
    }
    const std::size_t newline = tail_.find('\n', tail_start);
    if (newline != std::string::npos && newline < tail_start + kLineBoundarySearch)
    {
        tail_start = newline + 1;
    }
    const std::uint64_t omitted = total_ - head_end - (tail_.size() - tail_start);
    Result cut{.text = head_.substr(0, head_end), .truncated = true};
    if (!cut.text.empty() && cut.text.back() != '\n')
    {
        cut.text.push_back('\n');
    }
    cut.text += "[... " + std::to_string(omitted) + " bytes omitted ...]\n";
    cut.text.append(tail_, tail_start);
    return cut;
}

CapturedOutput::CapturedOutput(std::string token, std::size_t limit) : redactor_(std::move(token)), bounded_(limit)
{
}

void CapturedOutput::push(std::string_view bytes)
{
    original_size_ += bytes.size();
    sanitized_.clear();
    sanitizer_.push(bytes, sanitized_);
    if (sanitized_.empty())
    {
        return;
    }
    redacted_.clear();
    redactor_.push(sanitized_, redacted_);
    bounded_.push(redacted_);
}

CapturedOutput::Result CapturedOutput::finish()
{
    sanitized_.clear();
    sanitizer_.finish(sanitized_);
    redacted_.clear();
    redactor_.push(sanitized_, redacted_);
    redactor_.finish(redacted_);
    bounded_.push(redacted_);
    BoundedText::Result kept = bounded_.take();
    return Result{
        .text = std::move(kept.text),
        .truncated = kept.truncated,
        .original_size = original_size_,
        .used_alternate_screen = sanitizer_.used_alternate_screen(),
    };
}

} // namespace ben::shell
