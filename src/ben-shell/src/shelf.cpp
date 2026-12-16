#include "shelf.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <utility>

namespace ben::shell
{

namespace
{

constexpr char kEscape = '\x1b';
// A sequence longer than this is not one Ben needs to read: it passes as it is.
constexpr std::size_t kMaxSequence = 256;
// SGR sequences kept beyond this are replaced by the latest one alone.
constexpr std::size_t kMaxAttributes = 512;

// The numeric parameters of a CSI sequence's parameter bytes, an empty one as 0. Nothing if
// they hold anything but digits and `;`.
std::optional<std::vector<unsigned>> numbers(std::string_view parameters)
{
    std::vector<unsigned> values;
    while (true)
    {
        const std::size_t end = parameters.find(';');
        const std::string_view part = parameters.substr(0, end);
        unsigned value = 0;
        if (!part.empty())
        {
            const auto [pointer, error] = std::from_chars(part.data(), part.data() + part.size(), value);
            if (error != std::errc{} || pointer != part.data() + part.size())
            {
                return std::nullopt;
            }
        }
        values.push_back(value);
        if (end == std::string_view::npos)
        {
            return values;
        }
        parameters.remove_prefix(end + 1);
    }
}

std::string cursor_to(unsigned row, unsigned column)
{
    return "\x1b[" + std::to_string(row) + ";" + std::to_string(column) + "H";
}

} // namespace

std::vector<ShelfKey> ShelfKeyDecoder::decode(std::string_view bytes, readline::Clock::time_point now)
{
    constexpr std::string_view kPasteStart = "\x1b[200~";
    constexpr std::string_view kPasteEnd = "\x1b[201~";
    // Longer than any key's sequence.
    constexpr std::size_t kLongest = 32;
    std::string text = std::move(pending_) + std::string(bytes);
    reset();
    std::vector<ShelfKey> keys;
    // Keeps the rest of the read until more of it comes, or the deadline passes.
    const auto hold = [&](std::size_t from)
    {
        pending_ = text.substr(from);
        deadline_ = now + kEscapeTimeout;
    };
    std::size_t at = 0;
    while (at < text.size())
    {
        const std::string_view rest = std::string_view(text).substr(at);
        if (in_paste_)
        {
            const std::size_t end = rest.find(kPasteEnd);
            if (end == std::string_view::npos)
            {
                // The marker may be split: its possible start is kept, without a deadline.
                const std::size_t escape = rest.rfind(kEscape);
                if (escape != std::string_view::npos && kPasteEnd.starts_with(rest.substr(escape)))
                {
                    pending_ = rest.substr(escape);
                }
                break;
            }
            in_paste_ = false;
            at += end + kPasteEnd.size();
            continue;
        }
        if (rest.starts_with(focus_))
        {
            keys.push_back(ShelfKey::Focus);
            at += focus_.size();
            continue;
        }
        if (!ask_.empty() && rest.starts_with(ask_))
        {
            keys.push_back(ShelfKey::Ask);
            at += ask_.size();
            continue;
        }
        const char first = rest.front();
        if (first != kEscape)
        {
            if (first == '\r' || first == '\n')
            {
                keys.push_back(ShelfKey::Enter);
            }
            else if (first == '\t')
            {
                keys.push_back(ShelfKey::Tab);
            }
            else if (first == dismiss_)
            {
                keys.push_back(ShelfKey::Dismiss);
            }
            ++at;
            continue;
        }
        if (rest.size() == 1)
        {
            hold(at);
            break;
        }
        if (rest[1] == kEscape)
        {
            // Alt with an arrow, on some terminals, is Escape before the arrow's sequence; two
            // presses of Esc are two Escapes.
            if (rest.size() > 2 && (rest[2] == '[' || rest[2] == 'O'))
            {
                const std::size_t end = rest.find_first_not_of("0123456789;", 3);
                at += end == std::string_view::npos ? rest.size() : end + 1;
                continue;
            }
            keys.push_back(ShelfKey::Escape);
            ++at;
            continue;
        }
        if (rest[1] != '[' && rest[1] != 'O')
        {
            // Alt with a key: it has no meaning here.
            at += 2;
            continue;
        }
        // `ESC [ parameters final` or `ESC O final`.
        const std::size_t end = rest.find_first_not_of("0123456789;?<=>", 2);
        if (end == std::string_view::npos)
        {
            if (rest.size() < kLongest)
            {
                hold(at);
            }
            break;
        }
        const std::string_view sequence = rest.substr(0, end + 1);
        at += sequence.size();
        if (sequence == kPasteStart)
        {
            in_paste_ = true;
        }
        else if (sequence == "\x1b[A" || sequence == "\x1bOA")
        {
            keys.push_back(ShelfKey::Up);
        }
        else if (sequence == "\x1b[B" || sequence == "\x1bOB")
        {
            keys.push_back(ShelfKey::Down);
        }
        else if (sequence == "\x1b[5~")
        {
            keys.push_back(ShelfKey::PageUp);
        }
        else if (sequence == "\x1b[6~")
        {
            keys.push_back(ShelfKey::PageDown);
        }
        else if (sequence == "\x1b[H" || sequence == "\x1bOH" || sequence == "\x1b[1~" || sequence == "\x1b[7~")
        {
            keys.push_back(ShelfKey::Home);
        }
        else if (sequence == "\x1b[F" || sequence == "\x1bOF" || sequence == "\x1b[4~" || sequence == "\x1b[8~")
        {
            keys.push_back(ShelfKey::End);
        }
        else if (sequence == "\x1b[Z")
        {
            keys.push_back(ShelfKey::BackTab);
        }
        else if (sequence == "\x1bOM")
        {
            // The keypad's Enter.
            keys.push_back(ShelfKey::Enter);
        }
    }
    return keys;
}

std::optional<ShelfKey> ShelfKeyDecoder::timeout(readline::Clock::time_point now)
{
    if (!deadline_ || now < *deadline_)
    {
        return std::nullopt;
    }
    const bool escape = pending_ == "\x1b";
    reset();
    return escape ? std::optional(ShelfKey::Escape) : std::nullopt;
}

std::optional<ShelfLayout> shelf_layout(WindowSize size, std::uint16_t rows)
{
    if (size.columns < kMinShelfColumns || size.rows < kMinBashRows + kMinShelfRows)
    {
        return std::nullopt;
    }
    const auto shelf = static_cast<std::uint16_t>(std::min<int>(rows, size.rows - kMinBashRows));
    return ShelfLayout{.shelf_rows = shelf, .bash_rows = static_cast<std::uint16_t>(size.rows - shelf)};
}

std::optional<CursorReply> take_cursor_reply(std::string& keys, std::string& partial, std::size_t& skip, ReplyForm form)
{
    std::string text = std::move(partial) + keys;
    partial.clear();
    std::size_t from = 0;
    while (true)
    {
        const std::size_t start = text.find("\x1b[", from);
        if (start == std::string::npos)
        {
            break;
        }
        // `ESC [ [?] digits ; digits [; digits] R`, or the start of one at the end of the read.
        std::size_t at = start + 2;
        const bool extended = at < text.size() && text[at] == '?';
        if (extended)
        {
            ++at;
        }
        const auto number = [&text, &at](std::uint16_t& value)
        {
            const std::size_t first = at;
            while (at < text.size() && at - first < 5 && text[at] >= '0' && text[at] <= '9')
            {
                ++at;
            }
            std::from_chars(text.data() + first, text.data() + at, value);
            return at > first;
        };
        CursorPosition position;
        const bool has_row = number(position.row);
        bool complete = false;
        bool possible = at == text.size();
        if (has_row && at < text.size() && text[at] == ';')
        {
            ++at;
            const bool has_column = number(position.column);
            std::uint16_t page = 0;
            if (extended && has_column && at < text.size() && text[at] == ';')
            {
                ++at;
                number(page);
            }
            possible = at == text.size();
            complete = has_column && at < text.size() && text[at] == 'R';
        }
        if (complete && (form == ReplyForm::Any || (form == ReplyForm::Extended) == extended))
        {
            if (!extended && skip > 0)
            {
                --skip;
                from = at + 1;
                continue;
            }
            text.erase(start, at + 1 - start);
            keys = std::move(text);
            return CursorReply{.position = position, .extended = extended};
        }
        if (possible)
        {
            partial = text.substr(start);
            text.erase(start);
            break;
        }
        from = start + 1;
    }
    // A lone ESC at the end may start a reply too.
    if (partial.empty() && !text.empty() && text.back() == kEscape)
    {
        partial = "\x1b";
        text.pop_back();
    }
    keys = std::move(text);
    return std::nullopt;
}

std::string ShelfOutputFilter::take_remainder()
{
    return std::exchange(remainder_, {});
}

bool ShelfOutputFilter::take_erased()
{
    return std::exchange(erased_, false);
}

bool ShelfOutputFilter::take_released()
{
    return std::exchange(released_, false);
}

std::size_t ShelfOutputFilter::take_cursor_queries()
{
    return std::exchange(cursor_queries_, 0);
}

ScreenMotion ShelfOutputFilter::take_motion()
{
    const ScreenMotion motion = motion_;
    motion_ = ScreenMotion{.widest = column_};
    return motion;
}

void ShelfOutputFilter::clear_motion()
{
    motion_ = ScreenMotion{.cleared = true, .widest = column_};
}

void ShelfOutputFilter::move_down(int rows)
{
    if (!alternate_screen_)
    {
        motion_.end += rows;
        motion_.lowest = std::max(motion_.lowest, motion_.end);
        motion_.highest = std::min(motion_.highest, motion_.end);
    }
}

void ShelfOutputFilter::follow_text(std::string_view text)
{
    if (alternate_screen_)
    {
        return;
    }
    for (const char byte : text)
    {
        switch (byte)
        {
            case '\n':
            case '\v':
            case '\f':
                move_down(1);
                break;
            case '\r':
                column_ = 0;
                break;
            case '\b':
                column_ -= column_ > 0 ? 1 : 0;
                break;
            case '\t':
                column_ += 8 - column_ % 8;
                break;
            default:
                column_ += static_cast<unsigned char>(byte) >= 0x20 && byte != '\x7f' ? 1 : 0;
                break;
        }
        motion_.widest = std::max(motion_.widest, column_);
    }
}

std::string ShelfOutputFilter::filter(std::string_view output)
{
    std::string out;
    out.reserve(output.size() + 16);
    // The bytes that can begin anything the filter follows: Escape, Shift Out and Shift In.
    constexpr std::string_view kFollowed("\x1b\x0e\x0f", 3);
    for (std::size_t index = 0; index < output.size(); ++index)
    {
        if (state_ == State::Text)
        {
            // Plain text passes in runs, up to the next byte the filter follows.
            const std::size_t next = std::min(output.find_first_of(kFollowed, index), output.size());
            out.append(output.substr(index, next - index));
            follow_text(output.substr(index, next - index));
            if (next == output.size())
            {
                break;
            }
            index = next;
        }
        const char byte = output[index];
        const auto unsigned_byte = static_cast<unsigned char>(byte);
        switch (state_)
        {
            case State::Text:
                if (byte == kEscape)
                {
                    pending_ = byte;
                    state_ = State::Escape;
                }
                else
                {
                    if (byte == '\x0e')
                    {
                        shifted_ = true;
                    }
                    else if (byte == '\x0f')
                    {
                        shifted_ = false;
                    }
                    out += byte;
                }
                break;
            case State::Escape:
                pending_ += byte;
                if (byte == '[')
                {
                    state_ = State::Csi;
                }
                else if (byte == ']' || byte == 'P' || byte == '_' || byte == '^' || byte == 'X')
                {
                    // Strings pass as they arrive: nothing in them is changed.
                    out += pending_;
                    pending_.clear();
                    state_ = State::String;
                }
                else if (byte == '(' || byte == ')' || byte == '*' || byte == '+')
                {
                    charset_slot_ = byte;
                    state_ = State::Charset;
                }
                else if (unsigned_byte >= 0x20 && unsigned_byte <= 0x2f)
                {
                    state_ = State::EscapeIntermediate;
                }
                else
                {
                    if (byte == 'c')
                    {
                        // RIS: everything is reset, the scrolling region and the screen too.
                        erased_ = true;
                        clear_motion();
                        column_ = 0;
                        alternate_screen_ = false;
                        origin_mode_ = false;
                        autowrap_ = true;
                        attributes_.clear();
                        g0_ = g1_ = 'B';
                        shifted_ = false;
                        out += pending_;
                        if (bash_rows_)
                        {
                            // The cursor is at home after RIS, so setting the region moves nothing.
                            out += "\x1b[1;" + std::to_string(*bash_rows_) + "r";
                        }
                    }
                    else
                    {
                        // IND and NEL move down; RI may scroll the screen, and DECRC goes anywhere.
                        if (byte == 'D' || byte == 'E')
                        {
                            move_down(1);
                        }
                        else if ((byte == 'M' || byte == '8') && !alternate_screen_)
                        {
                            motion_.untracked = true;
                        }
                        out += pending_;
                    }
                    pending_.clear();
                    state_ = State::Text;
                }
                break;
            case State::Charset:
                pending_ += byte;
                if (unsigned_byte >= 0x20 && unsigned_byte <= 0x2f)
                {
                    break;
                }
                if (charset_slot_ == '(')
                {
                    g0_ = byte;
                }
                else if (charset_slot_ == ')')
                {
                    g1_ = byte;
                }
                out += pending_;
                pending_.clear();
                state_ = State::Text;
                break;
            case State::EscapeIntermediate:
                pending_ += byte;
                if (unsigned_byte < 0x20 || unsigned_byte > 0x2f)
                {
                    out += pending_;
                    pending_.clear();
                    state_ = State::Text;
                }
                break;
            case State::Csi:
                if (byte == kEscape)
                {
                    // An interrupted sequence: written as it was, and a new one starts.
                    out += pending_;
                    pending_ = byte;
                    state_ = State::Escape;
                    break;
                }
                pending_ += byte;
                if (unsigned_byte >= 0x40 && unsigned_byte <= 0x7e)
                {
                    const bool goes_on = control_sequence(pending_, out);
                    pending_.clear();
                    state_ = State::Text;
                    if (!goes_on)
                    {
                        remainder_ = output.substr(index + 1);
                        return out;
                    }
                }
                else if (pending_.size() > kMaxSequence)
                {
                    out += pending_;
                    pending_.clear();
                    state_ = State::Text;
                }
                break;
            case State::String:
                out += byte;
                if (byte == '\x07')
                {
                    state_ = State::Text;
                }
                else if (byte == kEscape)
                {
                    state_ = State::StringEscape;
                }
                break;
            case State::StringEscape:
                out += byte;
                state_ = byte == '\\' ? State::Text : State::String;
                break;
        }
    }
    return out;
}

bool ShelfOutputFilter::control_sequence(std::string_view sequence, std::string& out)
{
    // `ESC [`, then parameter bytes, intermediate bytes and the final byte.
    std::string_view body = sequence.substr(2);
    const char final_byte = body.back();
    body.remove_suffix(1);
    const std::size_t intermediates_at = body.find_first_of(" !\"#$%&'()*+,-./");
    const std::string_view intermediates =
        intermediates_at == std::string_view::npos ? std::string_view{} : body.substr(intermediates_at);
    std::string_view parameters = body.substr(0, intermediates_at);
    char private_marker = 0;
    if (!parameters.empty() && (parameters.front() == '?' || parameters.front() == '<' || parameters.front() == '=' ||
                                parameters.front() == '>'))
    {
        private_marker = parameters.front();
        parameters.remove_prefix(1);
    }
    const std::optional<std::vector<unsigned>> values = numbers(parameters);
    const bool plain = private_marker == 0 && intermediates.empty() && values.has_value();

    if (plain && final_byte == 'r' && bash_rows_)
    {
        // DECSTBM: the region is never below the bash rows; 0 or none means the last row.
        const unsigned rows = *bash_rows_;
        unsigned top = !values->empty() && values->front() > 0 ? values->front() : 1;
        unsigned bottom = values->size() > 1 && (*values)[1] > 0 ? (*values)[1] : rows;
        bottom = std::min(bottom, rows);
        top = std::min(top, rows);
        out += "\x1b[" + std::to_string(top) + ";" + std::to_string(bottom) + "r";
        return true;
    }
    if (plain && (final_byte == 'H' || final_byte == 'f' || final_byte == 'd') && bash_rows_ && !values->empty() &&
        values->front() > *bash_rows_ && !origin_mode_)
    {
        // An absolute row below the bash rows is the last bash row.
        std::string changed = "\x1b[" + std::to_string(*bash_rows_);
        const std::size_t rest = parameters.find(';');
        if (rest != std::string_view::npos)
        {
            changed += parameters.substr(rest);
        }
        out += changed + final_byte;
        return true;
    }
    if ((private_marker == 0 || private_marker == '?') && intermediates.empty() && final_byte == 'J' && values &&
        (values->front() == 0 || values->front() == 2) && !alternate_screen_)
    {
        erased_ = true;
    }
    if (plain && !alternate_screen_)
    {
        const int count = static_cast<int>(std::max(1U, std::min(values->empty() ? 1U : values->front(), 9999U)));
        switch (final_byte)
        {
            case 'A':
            case 'F':
                move_down(-count);
                break;
            case 'B':
            case 'E':
                move_down(count);
                break;
            case 'C':
                column_ += static_cast<std::size_t>(count);
                break;
            case 'D':
                column_ -= std::min(column_, static_cast<std::size_t>(count));
                break;
            case 'G':
                column_ = static_cast<std::size_t>(count - 1);
                break;
            case 'H':
            case 'f':
            case 'd':
            case 'L':
            case 'M':
            case 'S':
            case 'T':
            case 'b':
            case 'u':
                motion_.untracked = true;
                break;
            case 'J':
                if (values->front() == 2 || values->front() == 3)
                {
                    clear_motion();
                }
                break;
            default:
                break;
        }
        if (final_byte == 'E' || final_byte == 'F')
        {
            column_ = 0;
        }
        motion_.widest = std::max(motion_.widest, column_);
    }
    if (private_marker == 0 && intermediates == "!" && final_byte == 'p')
    {
        // DECSTR: a soft reset, of the scrolling region, origin mode and attributes among others.
        erased_ = true;
        origin_mode_ = false;
        autowrap_ = true;
        attributes_.clear();
        g0_ = g1_ = 'B';
        shifted_ = false;
    }
    bool entered = false;
    bool left = false;
    if (private_marker == '?' && intermediates.empty() && (final_byte == 'h' || final_byte == 'l') && values)
    {
        for (const unsigned mode : *values)
        {
            if (mode == 1049 || mode == 1047 || mode == 47)
            {
                const bool entering = final_byte == 'h';
                if (alternate_screen_ != entering)
                {
                    entered = entering;
                    left = !entering;
                }
                alternate_screen_ = entering;
            }
            else if (mode == 7)
            {
                autowrap_ = final_byte == 'h';
            }
            else if (mode == 6)
            {
                origin_mode_ = final_byte == 'h';
            }
        }
    }
    if (left)
    {
        // Back on the main screen: the region may have been reset with the switch.
        erased_ = true;
    }
    if (plain && final_byte == 'm')
    {
        if (values->front() == 0 && (values->size() == 1 || parameters.starts_with("0;") || parameters.empty()))
        {
            attributes_.clear();
        }
        if (!(values->size() == 1 && values->front() == 0))
        {
            if (attributes_.size() + sequence.size() > kMaxAttributes)
            {
                attributes_.clear();
            }
            attributes_ += sequence;
        }
    }
    if (plain && final_byte == 'n' && values->size() == 1 && values->front() == 6)
    {
        ++cursor_queries_;
    }
    out += sequence;
    if (entered && bash_rows_)
    {
        // The program has the whole screen, and Ben draws nothing on it (SHF-13).
        out += "\x1b[r";
        bash_rows_.reset();
        released_ = true;
    }
    return !(left && hold_after_alternate_);
}

std::string ShelfOutputFilter::restore_state() const
{
    std::string restore = attributes_;
    restore += std::string("\x1b(") + g0_ + "\x1b)" + g1_;
    restore += shifted_ ? '\x0e' : '\x0f';
    if (!autowrap_)
    {
        restore += "\x1b[?7l";
    }
    return restore;
}

std::string draw_shelf(
    ShelfLayout layout,
    std::uint16_t screen_rows,
    const std::vector<std::string>& lines,
    CursorPosition cursor,
    std::string_view restore)
{
    std::string out;
    if (cursor.row > layout.bash_rows)
    {
        // Line feeds on the last row of the whole screen scroll it into scrollback.
        out += "\x1b[r" + cursor_to(screen_rows, 1) + std::string(cursor.row - layout.bash_rows, '\n');
    }
    out += "\x1b[1;" + std::to_string(layout.bash_rows) + "r";
    // Without autowrap a row wider than it was taken to be is cut, and never scrolls the screen.
    out += "\x1b[?7l";
    for (std::uint16_t index = 0; index < layout.shelf_rows; ++index)
    {
        // Plain attributes and the ASCII character set, whatever bash's output left.
        out += cursor_to(layout.bash_rows + 1U + index, 1) + "\x1b[0m\x1b(B\x0f\x1b[2K";
        if (index < lines.size())
        {
            out += lines[index];
        }
    }
    out += "\x1b[?7h";
    out += cursor_to(std::min(cursor.row, layout.bash_rows), cursor.column) + "\x1b[0m";
    out += restore;
    return out;
}

std::string shelf_clear_below(CursorPosition cursor)
{
    return cursor_to(cursor.row + 1U, 1) + "\x1b[0m\x1b[J";
}

std::string close_shelf(
    std::uint16_t bash_rows,
    std::uint16_t screen_rows,
    CursorPosition cursor,
    std::string_view restore,
    std::uint16_t shift)
{
    std::string out = "\x1b[r";
    if (bash_rows < screen_rows)
    {
        out += cursor_to(bash_rows + 1U, 1) + "\x1b[0m\x1b[J";
    }
    if (shift > 0)
    {
        out += "\x1b[" + std::to_string(shift) + "T";
    }
    out += cursor_to(cursor.row + shift, cursor.column) + "\x1b[0m";
    out += restore;
    return out;
}

std::string shelf_take_blank_rows(std::uint16_t rows)
{
    // DL at the top row: unlike a scroll, the deleted lines do not go to scrollback.
    return "\x1b[r\x1b[0m\x1b[H\x1b[" + std::to_string(rows) + "M";
}

std::string shelf_exit_reset(std::uint16_t bash_rows)
{
    // Split literals: a hex escape would otherwise take the digit that follows.
    return std::string(
               "\x1b"
               "7\x1b[r") +
           cursor_to(bash_rows + 1U, 1) +
           "\x1b[0m\x1b[J\x1b"
           "8";
}

std::optional<ShelfLayout> Shelf::target() const
{
    if (!wanted_ || unsupported_ || filter_.alternate_screen())
    {
        return std::nullopt;
    }
    return shelf_layout(size_, rows_);
}

void Shelf::resize(ShelfStep& step, WindowSize bash_size)
{
    if (bash_size != pty_size_)
    {
        pty_size_ = bash_size;
        step.resize = bash_size;
    }
}

void Shelf::begin_query(ShelfStep& step, readline::Clock::time_point now)
{
    switch (query_kind_)
    {
        case QueryKind::Extended:
            step.query = kCursorQueryExtended;
            break;
        case QueryKind::Plain:
            step.query = kCursorQuery;
            break;
        case QueryKind::Unknown:
            // Both: a terminal that answers the extended one answers it first.
            step.query = std::string(kCursorQueryExtended) + std::string(kCursorQuery);
            break;
    }
    query_deadline_ = now + kShelfQueryTimeout;
}

ShelfStep Shelf::probe(readline::Clock::time_point now)
{
    ShelfStep step;
    if (!answered_ && !unsupported_ && !probe_deadline_ && !query_deadline_)
    {
        step.query = std::string(kCursorQueryExtended) + std::string(kCursorQuery);
        probe_deadline_ = now + kShelfProbeTimeout;
    }
    return step;
}

ShelfStep Shelf::toggle(const ShelfContext& context)
{
    ShelfStep step;
    if (wanted_)
    {
        wanted_ = false;
        filter_.set_hold_after_alternate_screen(false);
    }
    else
    {
        size_ = context.size;
        if (unsupported_)
        {
            step.refused = ShelfRefusal::NoCursorReport;
            return step;
        }
        if (!shelf_layout(size_, rows_))
        {
            step.refused = ShelfRefusal::TooSmall;
            return step;
        }
        wanted_ = true;
        filter_.set_hold_after_alternate_screen(true);
    }
    // A drawing under way takes the new state when its reply comes.
    if (!query_deadline_ && (open_ || target()))
    {
        begin_query(step, context.now);
    }
    return step;
}

ShelfStep Shelf::refresh(const ShelfContext& context)
{
    ShelfStep step;
    if (query_deadline_ || (!open_ && !target()))
    {
        return step;
    }
    redraw_wanted_ = true;
    if (context.can_draw && filter_.idle() && !filter_.alternate_screen() && !filter_.origin_mode())
    {
        begin_query(step, context.now);
    }
    return step;
}

ShelfStep Shelf::input(std::string& keys, const ShelfContext& context)
{
    ShelfStep step;
    if (stale_reply_)
    {
        std::size_t none = 0;
        std::string partial;
        if (take_cursor_reply(keys, partial, none, ReplyForm::Plain))
        {
            stale_reply_ = false;
        }
        keys += partial;
    }
    // Nothing waits for a reply that was given up, so no key is held back for one.
    while (late_replies_ > 0)
    {
        std::string partial;
        const bool taken = take_cursor_reply(keys, partial, bash_queries_, ReplyForm::Any).has_value();
        keys += partial;
        if (!taken)
        {
            break;
        }
        --late_replies_;
    }
    if (probe_deadline_)
    {
        const std::optional<CursorReply> reply = take_cursor_reply(keys, partial_reply_, bash_queries_, ReplyForm::Any);
        // A lone Escape is the user's key: it is not kept waiting for the check.
        if (partial_reply_ == "\x1b")
        {
            keys += std::exchange(partial_reply_, {});
        }
        if (reply)
        {
            probe_deadline_.reset();
            answered_ = true;
            query_kind_ = reply->extended ? QueryKind::Extended : QueryKind::Plain;
            if (reply->extended)
            {
                // The plain reply to the same query follows, perhaps in this read.
                std::size_t none = 0;
                std::string partial;
                stale_reply_ = !take_cursor_reply(keys, partial, none, ReplyForm::Plain);
                keys += partial;
            }
        }
    }
    else if (query_deadline_)
    {
        const ReplyForm form = query_kind_ == QueryKind::Extended ? ReplyForm::Extended
                               : query_kind_ == QueryKind::Plain  ? ReplyForm::Plain
                                                                  : ReplyForm::Any;
        if (const std::optional<CursorReply> reply = take_cursor_reply(keys, partial_reply_, bash_queries_, form))
        {
            if (query_kind_ == QueryKind::Unknown)
            {
                query_kind_ = reply->extended ? QueryKind::Extended : QueryKind::Plain;
                if (reply->extended)
                {
                    // The plain reply to the same query follows, perhaps in this read.
                    std::size_t none = 0;
                    std::string partial;
                    stale_reply_ = !take_cursor_reply(keys, partial, none, ReplyForm::Plain);
                    keys += partial;
                }
            }
            complete(step, reply->position, context);
        }
    }
    else
    {
        std::string copy = keys;
        std::string partial;
        std::size_t none = 0;
        while (bash_queries_ > 0 && take_cursor_reply(copy, partial, none, ReplyForm::Plain))
        {
            --bash_queries_;
        }
    }
    return step;
}

ShelfStep Shelf::output(std::string_view output, const ShelfContext& context)
{
    ShelfStep step;
    if (query_deadline_)
    {
        // Held until the terminal says where the cursor is: output now would move it.
        held_output_ += output;
        return step;
    }
    step.screen = filter_.filter(output);
    follow(filter_.take_motion());
    bash_queries_ += filter_.take_cursor_queries();
    if (filter_.take_erased() && open_)
    {
        redraw_wanted_ = true;
    }
    if (filter_.take_released())
    {
        open_.reset();
        redraw_wanted_ = false;
        // Not when the program has already left again: the redraw sizes bash's terminal.
        if (filter_.alternate_screen())
        {
            resize(step, size_);
        }
    }
    held_output_ = filter_.take_remainder();
    if (!held_output_.empty())
    {
        // The program left the alternate screen: the shelf goes back before anything more.
        begin_query(step, context.now);
    }
    return step;
}

void Shelf::follow(const ScreenMotion& motion)
{
    if (motion.cleared)
    {
        displaced_ = 0;
        filler_ = 0;
        slack_ = open_ ? open_->bash_rows - 1 : 0;
    }
    if (open_)
    {
        if (motion.lowest > slack_)
        {
            displaced_ = std::min(displaced_ + motion.lowest - slack_, size_.rows - open_->bash_rows);
            slack_ = motion.lowest - motion.end;
        }
        else
        {
            slack_ -= motion.end;
        }
    }
    else if (filler_ > 0)
    {
        // Anything that may have scrolled the screen: the rows at the top are no longer sure
        // to be blank, and are then left alone. Ben's own lines below the prompt are not seen
        // here; one that scrolls also moves the cursor up, which limits the rows taken out.
        const int rows_above = size_.rows - 1 - filler_slack_;
        if (motion.untracked || motion.lowest > filler_slack_ || -motion.highest > rows_above ||
            motion.widest >= size_.columns)
        {
            filler_ = 0;
        }
        filler_slack_ -= motion.end;
    }
}

void Shelf::close(ShelfStep& step, std::optional<CursorPosition> cursor, bool at_prompt)
{
    if (open_)
    {
        if (cursor)
        {
            // The content goes back down only when the user closes the shelf, with the prompt
            // at the bottom of bash's rows: otherwise the screen was not full.
            int shift = 0;
            if (!wanted_ && at_prompt && cursor->row >= open_->bash_rows && cursor->row <= size_.rows)
            {
                shift = std::min(displaced_, size_.rows - cursor->row);
            }
            step.screen += close_shelf(
                open_->bash_rows, size_.rows, *cursor, filter_.restore_state(), static_cast<std::uint16_t>(shift));
            filler_ = shift;
            filler_slack_ = size_.rows - cursor->row - shift;
            filter_.set_column(cursor->column - 1U);
        }
        displaced_ = 0;
        open_.reset();
        filter_.set_bash_rows(std::nullopt);
    }
    resize(step, size_);
}

void Shelf::complete(ShelfStep& step, std::optional<CursorPosition> cursor, const ShelfContext& context)
{
    query_deadline_.reset();
    const std::optional<ShelfLayout> layout = target();
    if (!cursor)
    {
        if (!answered_)
        {
            // This terminal does not report the cursor: there is no shelf here.
            unsupported_ = true;
            wanted_ = false;
            filter_.set_hold_after_alternate_screen(false);
            step.refused = ShelfRefusal::NoCursorReport;
        }
        // Nothing is drawn, as the cursor could not be put back. A redraw is tried again later;
        // bash has the rows it can have meanwhile.
        redraw_wanted_ = open_.has_value();
        resize(step, open_ && layout ? WindowSize{.rows = layout->bash_rows, .columns = size_.columns} : size_);
    }
    else if (!layout)
    {
        answered_ = true;
        redraw_wanted_ = false;
        close(step, cursor, context.at_prompt);
    }
    else
    {
        answered_ = true;
        CursorPosition place = *cursor;
        if (filler_ > 0 && place.row > layout->bash_rows)
        {
            // The blank rows the last close left go, rather than into scrollback.
            const int rows = std::min(filler_, place.row - layout->bash_rows);
            step.screen += shelf_take_blank_rows(static_cast<std::uint16_t>(rows));
            place.row = static_cast<std::uint16_t>(place.row - rows);
            displaced_ += rows;
        }
        filler_ = 0;
        displaced_ += std::max(0, place.row - layout->bash_rows);
        slack_ = std::max(0, layout->bash_rows - place.row);
        if (resized_ && context.at_prompt && cursor->row < layout->bash_rows)
        {
            step.screen += shelf_clear_below(place);
        }
        // While a command runs, the next prompt clears what it left (ARCHITECTURE.md).
        resized_ = resized_ && !context.at_prompt;
        step.screen +=
            draw_shelf(*layout, size_.rows, content_(*layout, size_.columns), place, filter_.restore_state());
        open_ = layout;
        filter_.set_bash_rows(layout->bash_rows);
        redraw_wanted_ = false;
        // After the drawing, so readline's redraw for the new size comes after it.
        resize(step, WindowSize{.rows = layout->bash_rows, .columns = size_.columns});
    }
    next_redraw_ = context.now + kShelfRetry;
    step.keys = std::exchange(partial_reply_, {});
    step.output = std::exchange(held_output_, {});
}

ShelfStep Shelf::check(const ShelfContext& context)
{
    ShelfStep step;
    if (probe_deadline_ && context.now >= *probe_deadline_)
    {
        probe_deadline_.reset();
        unsupported_ = true;
        // Both forms were asked for, and a slow terminal may still send them.
        late_replies_ = 2;
        step.keys = std::exchange(partial_reply_, {});
    }
    if (query_deadline_)
    {
        if (context.now >= *query_deadline_)
        {
            complete(step, std::nullopt, context);
        }
        return step;
    }
    const bool can_draw = context.can_draw && filter_.idle() && !filter_.alternate_screen() && !filter_.origin_mode();
    if (context.size != size_)
    {
        size_ = context.size;
        // The terminal moves its lines itself, so what was pushed or left blank is not known.
        displaced_ = 0;
        filler_ = 0;
        const std::optional<ShelfLayout> layout = target();
        if (open_ && layout)
        {
            // Bash's output is kept to its new rows at once, and the shelf is drawn again. At
            // the prompt bash gets its new size once that is done; otherwise at once, as a
            // running program must not wait for it.
            open_ = layout;
            filter_.set_bash_rows(layout->bash_rows);
            resized_ = true;
            redraw_wanted_ = true;
            next_redraw_ = context.now;
            if (!context.at_prompt || !can_draw)
            {
                resize(step, WindowSize{.rows = layout->bash_rows, .columns = size_.columns});
            }
        }
        else
        {
            // Too small for a shelf, or none shown: bash gets every row.
            filter_.set_bash_rows(std::nullopt);
            resize(step, size_);
        }
    }
    if (resized_ && open_ && context.at_prompt)
    {
        redraw_wanted_ = true;
    }
    const bool differs = open_ != target();
    if ((redraw_wanted_ || differs) && can_draw && context.now >= next_redraw_)
    {
        begin_query(step, context.now);
    }
    return step;
}

std::optional<readline::Clock::time_point> Shelf::deadline(readline::Clock::time_point now) const
{
    if (query_deadline_)
    {
        return query_deadline_;
    }
    if (probe_deadline_)
    {
        return probe_deadline_;
    }
    // A time already past is not waited for: what was in the way ends with an event.
    if ((redraw_wanted_ || open_ != target()) && next_redraw_ > now)
    {
        return next_redraw_;
    }
    return std::nullopt;
}

std::string Shelf::own_screen_entered() const
{
    return open_ ? std::string("\x1b[r") : std::string();
}

std::string Shelf::own_screen_left()
{
    if (!open_)
    {
        return {};
    }
    redraw();
    return std::format(
        "\x1b"
        "7\x1b[1;{}r\x1b"
        "8",
        open_->bash_rows);
}

std::string Shelf::exit_bytes()
{
    std::string bytes = fatal_reset_bytes();
    open_.reset();
    wanted_ = false;
    filter_.set_bash_rows(std::nullopt);
    return bytes;
}

std::string Shelf::fatal_reset_bytes() const
{
    return open_ ? shelf_exit_reset(open_->bash_rows) : std::string();
}

} // namespace ben::shell
