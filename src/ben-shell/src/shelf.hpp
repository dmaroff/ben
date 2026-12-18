// The AI shelf's terminal layer (ARCHITECTURE.md, "AI shelf"). Private to ben-shell. What the
// shelf shows comes from its caller (transcript_view.hpp). It is off on a `dumb` terminal.
//
// The shelf is a band of rows across the bottom of the terminal. While it is drawn, bash's PTY
// has that many rows fewer, and the terminal's scrolling region (DECSTBM) is the rows above it,
// so bash's output scrolls above the shelf and into the terminal's own scrollback, and never
// over it. Bash's output still goes straight to the terminal: Ben keeps no copy of the screen.
//
// `ShelfOutputFilter` follows bash's output on its way to the screen, and only there: what
// execution capture sees is never changed. It changes only what would reach the shelf:
//   - a scrolling region below the bash rows, or `ESC [ r`, which means the whole screen, is
//     limited to the bash rows;
//   - an absolute cursor row (CUP, HVP, VPA) below the bash rows is the last bash row;
// and it notes what erases the shelf (ED 0 and 2, RIS, DECSTR, leaving the alternate screen)
// and the state the shelf's drawing must give back: the SGR attributes since the last reset,
// the character sets, the alternate screen and origin mode. On entering the alternate screen it
// gives the whole screen back to the program. Everything else passes unchanged and in order; a
// sequence split across reads is held until it is complete.
//
// Ben does not assume the terminal's saved-cursor slot (DECSC) is free: a program may be using
// it. Before drawing, it asks the terminal where the cursor is (`ESC [ ? 6 n`, or `ESC [ 6 n`
// where the terminal does not answer that), holds bash's output until the reply, draws with
// absolute moves, and puts the cursor back where the reply said, with the attributes the filter
// noted.
//
// Opening the shelf may scroll bash's rows up, into scrollback, and so may output while it is
// open. No terminal lets a program bring those lines back, so closing moves what is on the
// screen down by as many rows as the shelf pushed it, leaving blank rows at the top. The next
// drawing takes those blank rows out again, if nothing can have scrolled the screen since.
//
// `Shelf` holds the layout's state and decides what to do; it does no I/O. The core writes
// what a `ShelfStep` holds and gives bash's terminal the size it names.

#pragma once

#include "ben/shell/chat_settings.hpp"
#include "model_dialog.hpp"
#include "readline/activation.hpp"
#include "terminal.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ben::shell
{

// Bash keeps at least this many rows; a shorter terminal has no shelf.
inline constexpr std::uint16_t kMinBashRows = 8;
inline constexpr std::uint16_t kMinShelfColumns = 20;

// The keys of the shelf as the settings name them (CFG-11 to CFG-13). The focus shortcut is
// recognized by the bytes `ai_shortcut_key` gives; bash binds it to nothing, only if the user
// has no binding of their own for it.
struct ShelfOptions
{
    AiShortcut focus_shortcut = kDefaultFocusShortcut;
    char dismiss_key = kDefaultShelfDismissKey;
    // The separator and the header included. A terminal that cannot spare them gives the shelf fewer.
    std::uint16_t rows = kDefaultShelfRows;
};

// What a key does while the shelf has focus (SHF-5).
enum class ShelfKey
{
    Up,
    Down,
    PageUp,
    PageDown,
    Home,
    End,
    Escape,
    Dismiss,
    Focus,
    // The AI shortcut: closes the shelf and is sent to bash as if typed there (SHF-5).
    Ask,
    // A key, a sequence or a paste that means nothing here: the core says typing needs Bash.
    Ignored,
};

// Reads the keys typed while the shelf has focus. None of the bytes go anywhere else: a key
// with no meaning, and everything inside a bracketed paste, gives nothing. An Escape, or the
// start of a sequence, at the end of a read is held until the rest comes or
// `kEscapeTimeout` passes, so a sequence split between reads is not taken for Esc.
class ShelfKeyDecoder
{
public:
    // Without `ask_bytes`, no key is read as the AI shortcut.
    ShelfKeyDecoder(std::string_view focus_bytes, char dismiss_key, std::string_view ask_bytes = {})
        : focus_(focus_bytes), dismiss_(dismiss_key), ask_(ask_bytes)
    {
    }

    // The keys that `bytes` complete, in order.
    [[nodiscard]] std::vector<ShelfKey> decode(std::string_view bytes, readline::Clock::time_point now);
    // Esc, once a lone Escape has waited long enough. Any other unfinished sequence is dropped.
    [[nodiscard]] std::optional<ShelfKey> timeout(readline::Clock::time_point now);
    [[nodiscard]] std::optional<readline::Clock::time_point> deadline() const
    {
        return deadline_;
    }
    // Whether a paste has started and not ended. Its bytes are still to be taken here, even
    // if the shelf has lost the focus: bash did not see it start, and would run its lines.
    [[nodiscard]] bool in_paste() const
    {
        return in_paste_;
    }
    // Forgets an unfinished sequence.
    void reset()
    {
        pending_.clear();
        deadline_.reset();
    }

private:
    std::string focus_;
    char dismiss_;
    std::string ask_;
    std::string pending_;
    std::optional<readline::Clock::time_point> deadline_;
    bool in_paste_ = false;
};

// Asks the terminal for the cursor's position (DSR 6). `kCursorQueryExtended` (DECXCPR) is
// answered `ESC [ ? row ; column R`, which no key can send; not every terminal answers it.
inline constexpr std::string_view kCursorQuery = "\x1b[6n";
inline constexpr std::string_view kCursorQueryExtended = "\x1b[?6n";

struct ShelfLayout
{
    std::uint16_t shelf_rows = 0;
    // Rows 1 to `bash_rows` are bash's; the shelf has the rows below.
    std::uint16_t bash_rows = 0;
    bool operator==(const ShelfLayout&) const = default;
};

// The layout for a terminal of `size` with a shelf of `rows`, or of fewer where bash needs
// them, or nothing when it is too small for a shelf.
[[nodiscard]] std::optional<ShelfLayout> shelf_layout(WindowSize size, std::uint16_t rows = kDefaultShelfRows);

// 1-based, as the terminal counts.
struct CursorPosition
{
    std::uint16_t row = 1;
    std::uint16_t column = 1;
    bool operator==(const CursorPosition&) const = default;
};

// Which replies `take_cursor_reply` looks for.
enum class ReplyForm
{
    // `ESC [ row ; column R`.
    Plain,
    // `ESC [ ? row ; column R`, or with `; page` before the `R`.
    Extended,
    // Either.
    Any,
};

struct CursorReply
{
    CursorPosition position;
    bool extended = false;
    bool operator==(const CursorReply&) const = default;
};

// Takes the terminal's reply to a cursor query out of the keys read. `partial` holds the end of
// a read that may be the start of a reply, and is put in front of the next read. The first
// `skip` plain replies are left in place, as they answer bash's own queries, and `skip` counts
// them down. Returns the first reply of `form` taken, if any; every other byte stays in `keys`,
// in order.
[[nodiscard]] std::optional<CursorReply> take_cursor_reply(
    std::string& keys,
    std::string& partial,
    std::size_t& skip,
    ReplyForm form);

// How bash's output moved the cursor on the main screen, as far as its bytes tell.
struct ScreenMotion
{
    // The whole screen was erased; the other members count from there.
    bool cleared = false;
    // Something moved or scrolled in a way not followed: an absolute row, a restored cursor,
    // a repeated character, RI, SU, IL, DL.
    bool untracked = false;
    // The furthest the cursor went below where it started, and where it ended, in rows, by
    // line feeds and relative moves. A line that wraps is not counted.
    int lowest = 0;
    int end = 0;
    // The furthest above where it started, as a negative number of rows. The terminal stops
    // the cursor at the top row, so a move past it leaves `end` wrong.
    int highest = 0;
    // The furthest right the cursor may have gone, in columns: every byte counts as one.
    std::size_t widest = 0;
};

class ShelfOutputFilter
{
public:
    // Bash's output on its way to the screen, changed as described above. A sequence that is
    // not complete at the end is held and comes out in front of the next call. When asked to
    // hold after the alternate screen, it stops after the sequence that leaves it, and
    // `take_remainder` gives the output not looked at.
    [[nodiscard]] std::string filter(std::string_view output);

    // The bash rows while the shelf is drawn, or nothing: rows and scrolling regions are then
    // left as they are.
    void set_bash_rows(std::optional<std::uint16_t> rows)
    {
        bash_rows_ = rows;
    }
    void set_hold_after_alternate_screen(bool hold)
    {
        hold_after_alternate_ = hold;
    }
    [[nodiscard]] std::string take_remainder();

    // Whether bash's output erased the screen since the last call (on the main screen only).
    [[nodiscard]] bool take_erased();
    // Whether bash's output entered the alternate screen while the shelf was drawn, so the
    // scrolling region was reset for the program.
    [[nodiscard]] bool take_released();
    // How many cursor queries bash's output sent since the last call: the terminal's replies
    // to them are bash's, not Ben's.
    [[nodiscard]] std::size_t take_cursor_queries();
    // The motion since the last call.
    [[nodiscard]] ScreenMotion take_motion();
    // Where the cursor is, when Ben has asked the terminal: 0 is the first column.
    void set_column(std::size_t column)
    {
        column_ = column;
        motion_.widest = column;
    }

    [[nodiscard]] bool alternate_screen() const
    {
        return alternate_screen_;
    }
    [[nodiscard]] bool origin_mode() const
    {
        return origin_mode_;
    }
    // Whether the output ended between sequences, so Ben's own bytes may follow.
    [[nodiscard]] bool idle() const
    {
        return state_ == State::Text && pending_.empty();
    }
    // The bytes that give back the attributes and character sets bash's output left, after
    // Ben's drawing reset them.
    [[nodiscard]] std::string restore_state() const;

private:
    enum class State
    {
        Text,
        Escape,
        // ESC ( ) * or +, then the character set.
        Charset,
        // Other intermediate bytes after ESC, then a final byte.
        EscapeIntermediate,
        Csi,
        // OSC, DCS, APC, PM and SOS: until BEL or ESC \.
        String,
        StringEscape,
    };

    // A complete CSI sequence, `ESC [` included: written as it is, or changed. Returns false
    // when the output must be held from here on.
    [[nodiscard]] bool control_sequence(std::string_view sequence, std::string& out);
    void follow_text(std::string_view text);
    void move_down(int rows);
    void clear_motion();

    State state_ = State::Text;
    // The sequence being read, held until it is complete (except strings, which pass).
    std::string pending_;
    std::string remainder_;
    std::optional<std::uint16_t> bash_rows_;
    bool hold_after_alternate_ = false;
    bool erased_ = false;
    bool released_ = false;
    std::size_t cursor_queries_ = 0;
    ScreenMotion motion_;
    std::size_t column_ = 0;
    bool alternate_screen_ = false;
    bool origin_mode_ = false;
    // DECAWM, which Ben turns off while it draws.
    bool autowrap_ = true;
    // SGR sequences since the last reset, in order.
    std::string attributes_;
    // The designations of G0 and G1, and whether G1 is shifted in (SO).
    char g0_ = 'B';
    char g1_ = 'B';
    bool shifted_ = false;
    char charset_slot_ = '(';
};

// The shelf's rows as they are drawn, the separator and the header first, for a layout on a terminal of so
// many columns. A row may hold SGR sequences, and no other control.
using ShelfContent = std::function<std::vector<std::string>(ShelfLayout, std::uint16_t columns)>;

// Sets the scrolling region to the bash rows, draws `lines` in the shelf's rows, and puts the
// cursor back at `cursor` with the state `restore` gives back. A cursor below the bash rows
// first scrolls the screen of `screen_rows` up, into scrollback, until it is in them.
[[nodiscard]] std::string draw_shelf(
    ShelfLayout layout,
    std::uint16_t screen_rows,
    const std::vector<std::string>& lines,
    CursorPosition cursor,
    std::string_view restore);

// Erases every row below the cursor's. A terminal that reflows its lines when it narrows wraps
// the shelf's old rows into the rows above the new shelf; at bash's prompt nothing of bash's is
// below the cursor, so they can go.
[[nodiscard]] std::string shelf_clear_below(CursorPosition cursor);

// Gives the whole screen back to bash: the scrolling region, the shelf's rows cleared while the
// screen of `screen_rows` still has them, everything moved `shift` rows down (which must be
// blank at the bottom), and the cursor back with it from `cursor`.
[[nodiscard]] std::string close_shelf(
    std::uint16_t bash_rows,
    std::uint16_t screen_rows,
    CursorPosition cursor,
    std::string_view restore,
    std::uint16_t shift = 0);

// Takes `rows` blank rows off the top of the screen, adding nothing to scrollback. The cursor
// is left at the top.
[[nodiscard]] std::string shelf_take_blank_rows(std::uint16_t rows);

// As `close_shelf`, without knowing where the cursor is: it uses the terminal's saved cursor,
// for when bash has exited or Ben is ending, so nothing else uses it.
[[nodiscard]] std::string shelf_exit_reset(std::uint16_t bash_rows);

// How long the terminal has to answer the cursor query, and how soon a drawing is tried again.
inline constexpr std::chrono::milliseconds kShelfQueryTimeout{300};
inline constexpr std::chrono::milliseconds kShelfRetry{100};
// How long the terminal has to answer the first check that it reports the cursor. Longer than a
// drawing's, as nothing waits for it, and a slow connection must not lose the shelf.
inline constexpr std::chrono::milliseconds kShelfProbeTimeout{1000};

// Why the shelf cannot be shown, when it cannot.
enum class ShelfRefusal
{
    TooSmall,
    // The terminal did not report the cursor position.
    NoCursorReport,
};

// What the core does next, in this order.
struct ShelfStep
{
    // Bytes for the screen: a drawing, or bash's output, filtered.
    std::string screen;
    // The size bash's terminal is given.
    std::optional<WindowSize> resize;
    // A cursor query, written after everything else.
    std::string query;
    // Keys that came with a reply that never completed: the user's.
    std::string keys;
    // Bash's output held while a query was pending, to be displayed now.
    std::string output;
    std::optional<ShelfRefusal> refused;
};

// What `Shelf` needs to know of the session to decide.
struct ShelfContext
{
    WindowSize size;
    bool at_prompt = false;
    // Nothing of Ben's own stops a drawing: no dialog, no command being typed out.
    bool can_draw = true;
    readline::Clock::time_point now{};
};

class Shelf
{
public:
    // For a terminal of `size`, which bash's terminal has now. `content` is asked for the rows
    // at each drawing.
    Shelf(WindowSize size, ShelfContent content, std::uint16_t rows = kDefaultShelfRows)
        : size_(size), pty_size_(size), content_(std::move(content)), rows_(rows)
    {
    }

    // Whether the shelf is drawn, so the scrolling region is set.
    [[nodiscard]] bool drawn() const
    {
        return open_.has_value();
    }
    // Whether the user opened it, even while it is hidden by a small terminal or a full-screen
    // program.
    [[nodiscard]] bool wanted() const
    {
        return wanted_;
    }

    // Whether the shelf is on the screen or about to be: wanted, and nothing hides it.
    [[nodiscard]] bool showable() const
    {
        return target().has_value();
    }
    // The layout the shelf is drawn with, or will be.
    [[nodiscard]] std::optional<ShelfLayout> layout() const
    {
        return target();
    }

    // Asks once whether the terminal reports the cursor, without opening the shelf or holding
    // bash's output, so it is known by the time the shelf is wanted (SHF-14).
    [[nodiscard]] ShelfStep probe(readline::Clock::time_point now);
    [[nodiscard]] bool probing() const
    {
        return probe_deadline_.has_value();
    }
    // Whether the terminal does, or nothing while that is not yet known.
    [[nodiscard]] std::optional<bool> reports_cursor() const
    {
        if (answered_)
        {
            return true;
        }
        return unsupported_ ? std::optional(false) : std::nullopt;
    }

    // Why the shelf could not be shown on a terminal of `size`, or nothing where it could.
    [[nodiscard]] std::optional<ShelfRefusal> unavailable(WindowSize size) const
    {
        if (unsupported_)
        {
            return ShelfRefusal::NoCursorReport;
        }
        return shelf_layout(size, rows_) ? std::nullopt : std::optional(ShelfRefusal::TooSmall);
    }

    // Opens or closes the shelf, at bash's prompt.
    [[nodiscard]] ShelfStep toggle(const ShelfContext& context);

    // Draws the shelf again now, for what a key changed, or as soon as it can be.
    [[nodiscard]] ShelfStep refresh(const ShelfContext& context);

    // Takes the terminal's cursor replies out of the keys read; `keys` keeps the rest. A reply
    // to Ben's query completes the drawing.
    [[nodiscard]] ShelfStep input(std::string& keys, const ShelfContext& context);

    // Bash's output, filtered, or held while a query is pending.
    [[nodiscard]] ShelfStep output(std::string_view output, const ShelfContext& context);

    // Follows the terminal's size, the query's deadline and redraws that are due.
    [[nodiscard]] ShelfStep check(const ShelfContext& context);

    // When `check` next has something to do.
    [[nodiscard]] std::optional<readline::Clock::time_point> deadline(readline::Clock::time_point now) const;

    // Draw again when next possible, after something of Ben's covered the screen.
    void redraw()
    {
        redraw_wanted_ = open_.has_value();
    }

    // Written after Ben enters its own alternate screen, so a dialog has every row: some
    // terminals keep one scrolling region for both screens.
    [[nodiscard]] std::string own_screen_entered() const;
    // Written after Ben leaves it: the region is set again at once, and the shelf is drawn
    // again. It uses DECSC, whose slot leaving the alternate screen has just used.
    [[nodiscard]] std::string own_screen_left();

    // Gives the screen back as Ben ends; empty when the shelf is not drawn.
    [[nodiscard]] std::string exit_bytes();

    // The bytes that reset the terminal if Ben dies, empty while the shelf is not drawn.
    [[nodiscard]] std::string fatal_reset_bytes() const;

private:
    // Which replies the terminal sends, learnt from its first answer.
    enum class QueryKind
    {
        Unknown,
        Extended,
        Plain,
    };

    [[nodiscard]] std::optional<ShelfLayout> target() const;
    void begin_query(ShelfStep& step, readline::Clock::time_point now);
    void complete(ShelfStep& step, std::optional<CursorPosition> cursor, const ShelfContext& context);
    void close(ShelfStep& step, std::optional<CursorPosition> cursor, bool at_prompt);
    void follow(const ScreenMotion& motion);
    void resize(ShelfStep& step, WindowSize bash_size);

    ShelfOutputFilter filter_;
    // The terminal's size, as last seen, and the size bash's terminal was last given.
    WindowSize size_;
    WindowSize pty_size_;
    ShelfContent content_;
    std::uint16_t rows_;
    bool wanted_ = false;
    // The layout on the screen.
    std::optional<ShelfLayout> open_;
    // Ben's cursor query, while its reply is awaited.
    std::optional<readline::Clock::time_point> query_deadline_;
    QueryKind query_kind_ = QueryKind::Unknown;
    bool answered_ = false;
    bool unsupported_ = false;
    std::optional<readline::Clock::time_point> probe_deadline_;
    // Replies to a check that was given up, still to be taken out of the keys if they come.
    int late_replies_ = 0;
    std::string held_output_;
    std::string partial_reply_;
    // Cursor queries in bash's output whose replies have not come yet: they are bash's.
    std::size_t bash_queries_ = 0;
    // A plain reply to the first query, sent along with the extended one, still to come.
    bool stale_reply_ = false;
    bool redraw_wanted_ = false;
    // The terminal changed size while the shelf was drawn, so the old shelf may be left in
    // bash's rows, moved there or wrapped by the terminal.
    bool resized_ = false;
    readline::Clock::time_point next_redraw_{};
    // While drawn: the rows the shelf has pushed bash's content up, and the rows below the
    // cursor before output scrolls it further.
    int displaced_ = 0;
    int slack_ = 0;
    // After closing: the blank rows left at the top of the screen, while they are sure to be
    // there, and the rows below the cursor before the screen scrolls them away.
    int filler_ = 0;
    int filler_slack_ = 0;
};

} // namespace ben::shell
