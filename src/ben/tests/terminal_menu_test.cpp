#include "terminal_menu.hpp"

#include <gtest/gtest.h>

#include <fcntl.h>
#include <poll.h>
#if defined(__APPLE__)
#include <util.h>
#else
#include <pty.h>
#endif
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <format>
#include <string>
#include <thread>
#include <vector>

namespace
{

using namespace ben::app;
using namespace std::chrono_literals;

// The keys each byte of `bytes` completes, then what a timeout completes.
std::vector<MenuKey> keys_of(std::string_view bytes, bool then_timeout = false)
{
    KeyDecoder decoder;
    std::vector<MenuKey> keys;
    for (const char byte : bytes)
    {
        if (const std::optional<MenuKey> key = decoder.feed(static_cast<unsigned char>(byte)))
        {
            keys.push_back(*key);
        }
    }
    if (then_timeout)
    {
        if (const std::optional<MenuKey> key = decoder.timeout())
        {
            keys.push_back(*key);
        }
    }
    return keys;
}

using Keys = std::vector<MenuKey>;

TEST(KeyDecoder, ReadsTheArrowKeysInEitherForm)
{
    EXPECT_EQ(keys_of("\x1b[A\x1b[B"), (Keys{MenuKey::Up, MenuKey::Down}));
    // Application mode.
    EXPECT_EQ(keys_of("\x1bOA\x1bOB"), (Keys{MenuKey::Up, MenuKey::Down}));
}

TEST(KeyDecoder, ReadsEnterAndCtrlCAndIgnoresOtherKeys)
{
    EXPECT_EQ(keys_of("\r"), Keys{MenuKey::Enter});
    EXPECT_EQ(keys_of("\n"), Keys{MenuKey::Enter});
    EXPECT_EQ(keys_of("\x03"), Keys{MenuKey::Cancel});
    // Letters, digits, a space, a tab, Backspace, Ctrl+D and a character that is not ASCII.
    EXPECT_EQ(keys_of("jkq1 \t\x7f\x08\x04\xc3\xa9"), Keys{});
}

TEST(KeyDecoder, ALoneEscapeIsKnownOnlyWhenNothingFollows)
{
    KeyDecoder decoder;
    EXPECT_EQ(decoder.feed(0x1B), std::nullopt);
    EXPECT_TRUE(decoder.pending());
    EXPECT_EQ(decoder.timeout(), MenuKey::Escape);
    EXPECT_FALSE(decoder.pending());
    // Nothing waiting: a timeout is nothing.
    EXPECT_EQ(decoder.timeout(), std::nullopt);

    // Two presses: the first is Esc at once; the second waits.
    EXPECT_EQ(keys_of("\x1b\x1b"), Keys{MenuKey::Escape});
    EXPECT_EQ(keys_of("\x1b\x1b", true), (Keys{MenuKey::Escape, MenuKey::Escape}));
    // An Esc followed by an arrow key.
    EXPECT_EQ(keys_of("\x1b\x1b[B"), (Keys{MenuKey::Escape, MenuKey::Down}));
    // An unfinished sequence is dropped, not taken for Esc.
    EXPECT_EQ(keys_of("\x1b[", true), Keys{});
    EXPECT_EQ(keys_of("\x1bO", true), Keys{});
}

TEST(KeyDecoder, OtherSequencesAreSkippedWhole)
{
    // Home, Ctrl+Up, Delete, a paste marker, Home in application mode, F1 and Right: their
    // letters and digits are never read as keys, and nothing is left waiting.
    for (std::string_view sequence : {"\x1b[H", "\x1b[1;5A", "\x1b[3~", "\x1b[200~", "\x1bOH", "\x1bOP", "\x1b[C"})
    {
        KeyDecoder decoder;
        for (const char byte : sequence)
        {
            EXPECT_EQ(decoder.feed(static_cast<unsigned char>(byte)), std::nullopt) << testing::PrintToString(sequence);
        }
        EXPECT_FALSE(decoder.pending()) << testing::PrintToString(sequence);
        EXPECT_EQ(decoder.feed('\r'), MenuKey::Enter);
    }
    // `Alt` and a letter.
    EXPECT_EQ(keys_of("\x1bx\x1b[B"), Keys{MenuKey::Down});
}

TEST(KeyDecoder, ControlKeysInsideASequenceStillWork)
{
    EXPECT_EQ(keys_of("\x1b\x03"), Keys{MenuKey::Cancel});
    EXPECT_EQ(keys_of("\x1b[1\x03"), Keys{MenuKey::Cancel});
    EXPECT_EQ(keys_of("\x1bO\r"), Keys{MenuKey::Enter});
    EXPECT_EQ(keys_of("\x1b\r"), Keys{MenuKey::Enter});
}

TEST(KeyDecoder, AnOverlongSequenceIsDropped)
{
    EXPECT_EQ(keys_of("\x1b[" + std::string(40, '1') + "A\x1b[B"), Keys{MenuKey::Down});
}

TEST(MenuSelection, MovesAndStopsAtTheEnds)
{
    MenuSelection selection(3, 0);
    selection.move_up();
    EXPECT_EQ(selection.selected(), 0U);
    selection.move_down();
    selection.move_down();
    selection.move_down();
    EXPECT_EQ(selection.selected(), 2U);
    selection.move_up();
    EXPECT_EQ(selection.selected(), 1U);

    // A choice beyond the list is kept within it.
    EXPECT_EQ(MenuSelection(3, 7).selected(), 2U);
    MenuSelection empty(0, 4);
    empty.move_down();
    empty.scroll_into_view(5);
    EXPECT_EQ(empty.selected(), 0U);
    EXPECT_EQ(empty.top(), 0U);
}

TEST(MenuSelection, ScrollsAsLittleAsPossibleToKeepTheChoiceInView)
{
    MenuSelection selection(10, 0);
    selection.scroll_into_view(4);
    EXPECT_EQ(selection.top(), 0U);
    for (int step = 0; step < 4; ++step)
    {
        selection.move_down();
    }
    selection.scroll_into_view(4);
    EXPECT_EQ(selection.selected(), 4U);
    EXPECT_EQ(selection.top(), 1U);
    selection.move_up();
    selection.move_up();
    selection.scroll_into_view(4);
    EXPECT_EQ(selection.top(), 1U) << "still in view";
    selection.move_up();
    selection.move_up();
    selection.scroll_into_view(4);
    EXPECT_EQ(selection.top(), 0U);

    // Starting at the bottom of a long list.
    MenuSelection bottom(10, 9);
    bottom.scroll_into_view(4);
    EXPECT_EQ(bottom.top(), 6U);
    // A taller terminal shows more above, never empty rows below.
    bottom.scroll_into_view(8);
    EXPECT_EQ(bottom.top(), 2U);
    bottom.scroll_into_view(20);
    EXPECT_EQ(bottom.top(), 0U);
}

TEST(MenuLayout, ChoicesFitBetweenTheTitleAndTheKeys)
{
    EXPECT_EQ(visible_choices(3, {.rows = 24, .columns = 80}), 3U);
    EXPECT_EQ(visible_choices(30, {.rows = 24, .columns = 80}), 22U);
    EXPECT_EQ(visible_choices(30, {.rows = 3, .columns = 80}), 1U);
    // Too small to fit the frame: one choice still shows.
    EXPECT_EQ(visible_choices(30, {.rows = 1, .columns = 80}), 1U);
}

TEST(MenuLayout, LinesAreCutBeforeTheLastColumn)
{
    EXPECT_EQ(fit_width("abcdef", 5), "abcd");
    EXPECT_EQ(fit_width("abcd", 5), "abcd");
    EXPECT_EQ(fit_width("abc", 5), "abc");
    // Characters, not bytes.
    EXPECT_EQ(fit_width("\xc3\xa9t\xc3\xa9 ok", 5), "\xc3\xa9t\xc3\xa9 ");
    EXPECT_EQ(fit_width("\xe2\x9c\x93\xe2\x9c\x93", 2), "\xe2\x9c\x93");
    EXPECT_EQ(fit_width("abc", 1), "");
    EXPECT_EQ(fit_width("", 10), "");
}

TEST(MenuLines, ShowTheTitleTheChoicesAndTheKeys)
{
    MenuSelection selection(3, 1);
    EXPECT_EQ(
        menu_lines(
            "Choose a provider:", {"Anthropic", "Second", "Third"}, selection, {.rows = 24, .columns = 80},
            EscapeLabel::Back),
        (std::vector<MenuLine>{
            {.text = "Choose a provider:", .highlighted = false},
            {.text = "  Anthropic", .highlighted = false},
            {.text = "> Second", .highlighted = true},
            {.text = "  Third", .highlighted = false},
            {.text = "Up/Down: move, Enter: choose, Esc: back", .highlighted = false},
        }));
}

TEST(MenuLines, EscIsNamedAsTheCallerSays)
{
    MenuSelection selection(1, 0);
    const TerminalSize size{.rows = 24, .columns = 80};
    EXPECT_EQ(
        menu_lines("Title", {"Only"}, selection, size, EscapeLabel::Back).back().text,
        "Up/Down: move, Enter: choose, Esc: back");
    EXPECT_EQ(
        menu_lines("Title", {"Only"}, selection, size, EscapeLabel::Cancel).back().text,
        "Up/Down: move, Enter: choose, Esc: cancel");
}

TEST(MenuLines, ALongListShowsTheChoicesInViewAndThePosition)
{
    std::vector<std::string> labels;
    for (int index = 0; index < 10; ++index)
    {
        labels.push_back(std::format("Model {}", index));
    }
    MenuSelection selection(10, 9);
    const std::vector<MenuLine> lines =
        menu_lines("Choose a model:", labels, selection, {.rows = 5, .columns = 80}, EscapeLabel::Back);
    EXPECT_EQ(
        lines, (std::vector<MenuLine>{
                   {.text = "Choose a model:", .highlighted = false},
                   {.text = "  Model 7", .highlighted = false},
                   {.text = "  Model 8", .highlighted = false},
                   {.text = "> Model 9", .highlighted = true},
                   {.text = "Up/Down: move, Enter: choose, Esc: back  (10 of 10)", .highlighted = false},
               }));
    EXPECT_EQ(selection.top(), 7U);
}

TEST(MenuLines, EveryLineFitsANarrowTerminal)
{
    MenuSelection selection(2, 0);
    const std::vector<MenuLine> lines = menu_lines(
        "Choose a model for Chat:", {"A very long model name", "B"}, selection, {.rows = 24, .columns = 12},
        EscapeLabel::Back);
    EXPECT_EQ(
        lines, (std::vector<MenuLine>{
                   {.text = "Choose a mo", .highlighted = false},
                   {.text = "> A very lo", .highlighted = true},
                   {.text = "  B", .highlighted = false},
                   {.text = "Up/Down: mo", .highlighted = false},
               }));
}

TEST(MenuKeys, MoveOrEndTheMenu)
{
    MenuSelection selection(3, 1);
    EXPECT_EQ(apply(MenuKey::Down, selection), std::nullopt);
    EXPECT_EQ(selection.selected(), 2U);
    EXPECT_EQ(apply(MenuKey::Up, selection), std::nullopt);
    EXPECT_EQ(selection.selected(), 1U);
    EXPECT_EQ(apply(MenuKey::Enter, selection), MenuResult(menu_result::Chosen{.index = 1}));
    EXPECT_EQ(apply(MenuKey::Escape, selection), MenuResult(menu_result::Back{}));
    EXPECT_EQ(apply(MenuKey::Cancel, selection), MenuResult(menu_result::Cancelled{}));
}

TEST(Choose, NeedsSomethingToChooseFrom)
{
    const auto result = choose("Choose:", {}, 0, EscapeLabel::Back);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), "there is nothing to choose from");
}

// The menu on a real terminal: the child runs `choose` with a pseudo-terminal as its
// controlling terminal, and the test types into the other end.

constexpr std::chrono::seconds kTimeout{10};
constexpr std::string_view kTitle = "Pick one:";
constexpr std::array kCancelSignals = {SIGTERM, SIGHUP, SIGINT};

struct MenuOptions
{
    std::size_t count = 3;
    std::size_t selected = 0;
    // Each label is this long, at least.
    std::size_t label_length = 0;
    unsigned short rows = 24;
    unsigned short columns = 80;
    // Waits before showing the menu, so input can be typed ahead of it.
    bool wait_first = false;
};

std::vector<std::string> labels_for(const MenuOptions& options)
{
    std::vector<std::string> labels;
    for (std::size_t index = 0; index < options.count; ++index)
    {
        std::string label = std::format("Choice {}", index);
        if (label.size() < options.label_length)
        {
            label += " " + std::string(options.label_length - label.size() - 1, 'x');
        }
        labels.push_back(std::move(label));
    }
    return labels;
}

// What the child saw.
struct Report
{
    // "chosen", "back", "cancelled", "signalled" or "error".
    std::string kind;
    std::size_t index = 0;
    int signal = 0;
    bool terminal_restored = false;
    bool handlers_restored = false;
};

// The local flags a restore puts back. On macOS the kernel sets `PENDIN`, a state flag ("retype
// pending input"), whenever a terminal goes back to canonical mode, whatever was saved; every
// other flag must be as it was.
tcflag_t local_flags(const termios& settings)
{
#if defined(__APPLE__)
    return settings.c_lflag & ~static_cast<tcflag_t>(PENDIN);
#else
    return settings.c_lflag;
#endif
}

bool same_settings(const termios& before, const termios& after)
{
    return local_flags(before) == local_flags(after) && before.c_iflag == after.c_iflag &&
           before.c_oflag == after.c_oflag && before.c_cc[VMIN] == after.c_cc[VMIN] &&
           before.c_cc[VTIME] == after.c_cc[VTIME];
}

// Runs in the child: shows the menu, then writes a report line to `report`, and exits.
[[noreturn]] void run_child(int report, const MenuOptions& options)
{
    if (options.wait_first)
    {
        std::this_thread::sleep_for(300ms);
    }
    termios before{};
    ::tcgetattr(STDIN_FILENO, &before);
    std::array<struct sigaction, kCancelSignals.size()> handlers_before{};
    for (std::size_t index = 0; index < kCancelSignals.size(); ++index)
    {
        ::sigaction(kCancelSignals[index], nullptr, &handlers_before[index]);
    }

    const std::expected<MenuResult, std::string> result =
        choose(kTitle, labels_for(options), options.selected, EscapeLabel::Back);

    termios after{};
    const bool terminal_restored = ::tcgetattr(STDIN_FILENO, &after) == 0 && same_settings(before, after);
    bool handlers_restored = true;
    for (std::size_t index = 0; index < kCancelSignals.size(); ++index)
    {
        struct sigaction now{};
        ::sigaction(kCancelSignals[index], nullptr, &now);
        handlers_restored = handlers_restored && now.sa_handler == handlers_before[index].sa_handler;
    }
    std::string kind = "error";
    std::size_t index = 0;
    int signal = 0;
    if (result)
    {
        if (const auto* chosen = std::get_if<menu_result::Chosen>(&*result))
        {
            kind = "chosen";
            index = chosen->index;
        }
        else if (std::holds_alternative<menu_result::Back>(*result))
        {
            kind = "back";
        }
        else if (const auto* signalled = std::get_if<menu_result::Signalled>(&*result))
        {
            kind = "signalled";
            signal = signalled->signal;
        }
        else
        {
            kind = "cancelled";
        }
    }
    const std::string line =
        std::format("{} {} {} {} {}\n", kind, index, signal, terminal_restored ? 1 : 0, handlers_restored ? 1 : 0);
    static_cast<void>(::write(report, line.data(), line.size()));
    ::_exit(0);
}

Report parse_report(const std::string& line)
{
    Report report;
    char kind[16] = {};
    int terminal = 0;
    int handlers = 0;
    if (std::sscanf(line.c_str(), "%15s %zu %d %d %d", kind, &report.index, &report.signal, &terminal, &handlers) != 5)
    {
        ADD_FAILURE() << "unexpected report: " << line;
    }
    report.kind = kind;
    report.terminal_restored = terminal == 1;
    report.handlers_restored = handlers == 1;
    return report;
}

// `text` without its escape sequences (`ESC [`, its parameters and its final byte).
std::string without_sequences(std::string_view text)
{
    std::string plain;
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        if (text[index] == '\x1b' && index + 1 < text.size() && text[index + 1] == '[')
        {
            index += 2;
            while (index < text.size() && !(text[index] >= 0x40 && text[index] <= 0x7E))
            {
                ++index;
            }
            continue;
        }
        plain += text[index];
    }
    return plain;
}

// Each drawing of the menu: the text after each "clear to the end of the screen".
std::vector<std::string> drawings(const std::string& output)
{
    std::vector<std::string> parts;
    std::size_t at = output.find("\x1b[J");
    while (at != std::string::npos)
    {
        const std::size_t next = output.find("\x1b[J", at + 3);
        parts.push_back(output.substr(at + 3, next == std::string::npos ? std::string::npos : next - (at + 3)));
        at = next;
    }
    return parts;
}

// One run of the menu in a child process on a pseudo-terminal.
class MenuSession
{
public:
    explicit MenuSession(MenuOptions options = {}) : options_(options)
    {
        int pipe_ends[2] = {-1, -1};
        EXPECT_EQ(::pipe2(pipe_ends, O_CLOEXEC), 0);
        winsize size{.ws_row = options.rows, .ws_col = options.columns, .ws_xpixel = 0, .ws_ypixel = 0};
        child_ = ::forkpty(&master_, nullptr, nullptr, &size);
        if (child_ == 0)
        {
            ::close(pipe_ends[0]);
            run_child(pipe_ends[1], options);
        }
        EXPECT_GT(child_, 0);
        ::close(pipe_ends[1]);
        report_ = pipe_ends[0];
    }
    MenuSession(const MenuSession&) = delete;
    MenuSession& operator=(const MenuSession&) = delete;

    ~MenuSession()
    {
        if (child_ > 0)
        {
            ::kill(child_, SIGKILL);
            ::waitpid(child_, nullptr, 0);
        }
        close_terminal();
        if (report_ >= 0)
        {
            ::close(report_);
        }
    }

    void type(std::string_view bytes) const
    {
        ASSERT_EQ(::write(master_, bytes.data(), bytes.size()), static_cast<ssize_t>(bytes.size()));
    }

    void send(int signal) const
    {
        ASSERT_EQ(::kill(child_, signal), 0);
    }

    // Waits until the menu is drawn and the terminal is in raw mode, so keys reach it.
    void wait_until_shown()
    {
        const auto deadline = std::chrono::steady_clock::now() + kTimeout;
        const int terminal = ::open(::ptsname(master_), O_RDWR | O_NOCTTY | O_CLOEXEC);
        ASSERT_GE(terminal, 0);
        while (std::chrono::steady_clock::now() < deadline)
        {
            read_output(10ms);
            termios settings{};
            if (output_.find("Up/Down") != std::string::npos && ::tcgetattr(terminal, &settings) == 0 &&
                (settings.c_lflag & ICANON) == 0)
            {
                ::close(terminal);
                return;
            }
        }
        ::close(terminal);
        FAIL() << "the menu was not shown; output: " << testing::PrintToString(output_);
    }

    void close_terminal()
    {
        if (master_ >= 0)
        {
            ::close(master_);
            master_ = -1;
        }
    }

    Report finish()
    {
        std::string line;
        const auto deadline = std::chrono::steady_clock::now() + kTimeout;
        while (std::chrono::steady_clock::now() < deadline)
        {
            read_output(10ms);
            pollfd wanted{.fd = report_, .events = POLLIN, .revents = 0};
            if (::poll(&wanted, 1, 10) > 0)
            {
                char buffer[256];
                const ssize_t count = ::read(report_, buffer, sizeof buffer);
                if (count <= 0)
                {
                    break;
                }
                line.append(buffer, static_cast<std::size_t>(count));
            }
        }
        int status = 0;
        EXPECT_EQ(::waitpid(child_, &status, 0), child_);
        child_ = -1;
        EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "the child did not exit normally";
        read_output(10ms);
        return parse_report(line);
    }

    [[nodiscard]] const std::string& output() const
    {
        return output_;
    }

    // Whether the cursor was hidden and then shown again at the end.
    [[nodiscard]] bool cursor_shown_at_end() const
    {
        const std::size_t hidden = output_.rfind("\x1b[?25l");
        const std::size_t shown = output_.rfind("\x1b[?25h");
        return hidden != std::string::npos && shown != std::string::npos && shown > hidden;
    }

    // Whether every drawing of the menu fits the terminal: no more lines than it has rows,
    // and no line reaching its last column.
    void expect_drawings_fit() const
    {
        const std::vector<std::string> parts = drawings(output_);
        ASSERT_FALSE(parts.empty());
        for (const std::string& part : parts)
        {
            const std::string plain = without_sequences(part);
            std::size_t lines = 1;
            std::size_t start = 0;
            while (start <= plain.size())
            {
                std::size_t end = plain.find('\n', start);
                std::string line = plain.substr(start, end == std::string::npos ? std::string::npos : end - start);
                std::erase(line, '\r');
                EXPECT_LT(line.size(), options_.columns) << testing::PrintToString(line);
                if (end == std::string::npos)
                {
                    break;
                }
                ++lines;
                start = end + 1;
            }
            EXPECT_LE(lines, options_.rows) << testing::PrintToString(part);
        }
    }

private:
    void read_output(std::chrono::milliseconds wait)
    {
        if (master_ < 0)
        {
            return;
        }
        pollfd wanted{.fd = master_, .events = POLLIN, .revents = 0};
        while (::poll(&wanted, 1, static_cast<int>(wait.count())) > 0 && (wanted.revents & POLLIN) != 0)
        {
            char buffer[4096];
            const ssize_t count = ::read(master_, buffer, sizeof buffer);
            if (count <= 0)
            {
                return;
            }
            output_.append(buffer, static_cast<std::size_t>(count));
            wait = 0ms;
        }
    }

    MenuOptions options_;
    pid_t child_ = -1;
    int master_ = -1;
    int report_ = -1;
    std::string output_;
};

TEST(MenuTerminal, ArrowKeysAndEnterChooseAndTheTerminalIsRestored)
{
    MenuSession session;
    session.wait_until_shown();
    // One key at a time, so each is drawn before the next.
    for (std::string_view key : {"\x1b[B", "\x1b[B", "\x1b[A", "\x1b[B", "\r"})
    {
        session.type(key);
        std::this_thread::sleep_for(20ms);
    }
    const Report report = session.finish();

    EXPECT_EQ(report.kind, "chosen");
    EXPECT_EQ(report.index, 2U);
    EXPECT_TRUE(report.terminal_restored);
    EXPECT_TRUE(report.handlers_restored);
    EXPECT_TRUE(session.cursor_shown_at_end());
    // The menu is erased, leaving the title and the choice. The terminal turns "\n" into
    // "\r\n".
    EXPECT_TRUE(session.output().ends_with("\x1b[JPick one: Choice 2\r\r\n\x1b[?25h"))
        << testing::PrintToString(session.output());
    // The choice was highlighted when it was drawn.
    EXPECT_NE(session.output().find("\x1b[7m> Choice 2\x1b[0m"), std::string::npos);
}

TEST(MenuTerminal, StartsAtTheGivenChoiceAndStopsAtTheEnds)
{
    {
        MenuSession session({.count = 3, .selected = 2});
        session.wait_until_shown();
        session.type("\x1b[B\x1b[B\r");
        const Report report = session.finish();
        EXPECT_EQ(report.kind, "chosen");
        EXPECT_EQ(report.index, 2U);
    }
    {
        MenuSession session({.count = 3, .selected = 2});
        session.wait_until_shown();
        session.type("\x1bOA\x1bOA\x1bOA\x1bOA\r");
        const Report report = session.finish();
        EXPECT_EQ(report.kind, "chosen");
        EXPECT_EQ(report.index, 0U);
    }
}

TEST(MenuTerminal, EscGoesBackAndCtrlCCancels)
{
    {
        MenuSession session;
        session.wait_until_shown();
        session.type("\x1b[B\x1b");
        const Report report = session.finish();
        EXPECT_EQ(report.kind, "back");
        EXPECT_TRUE(report.terminal_restored);
        EXPECT_TRUE(session.cursor_shown_at_end());
        // Erased, with nothing left behind.
        EXPECT_TRUE(session.output().ends_with("\x1b[J\x1b[?25h")) << testing::PrintToString(session.output());
    }
    {
        MenuSession session;
        session.wait_until_shown();
        session.type("\x03");
        const Report report = session.finish();
        EXPECT_EQ(report.kind, "cancelled");
        EXPECT_TRUE(report.terminal_restored);
        EXPECT_TRUE(report.handlers_restored);
        EXPECT_TRUE(session.cursor_shown_at_end());
    }
}

TEST(MenuTerminal, EscapeSequencesSplitAcrossReadsAreStillArrowKeys)
{
    MenuSession session;
    session.wait_until_shown();
    for (std::string_view part : {"\x1b", "[", "B", "\x1b", "O", "B", "\x1b", "[", "A"})
    {
        session.type(part);
        std::this_thread::sleep_for(20ms);
    }
    session.type("\r");
    const Report report = session.finish();
    EXPECT_EQ(report.kind, "chosen");
    EXPECT_EQ(report.index, 1U);
}

TEST(MenuTerminal, ALongListScrollsWithinASmallTerminalWithoutWrapping)
{
    MenuSession session({.count = 20, .selected = 19, .label_length = 50, .rows = 6, .columns = 30});
    session.wait_until_shown();
    for (int step = 0; step < 6; ++step)
    {
        session.type("\x1b[A");
        std::this_thread::sleep_for(10ms);
    }
    session.type("\r");
    const Report report = session.finish();

    EXPECT_EQ(report.kind, "chosen");
    EXPECT_EQ(report.index, 13U);
    session.expect_drawings_fit();
    // The highlighted choice was in view at the start and at the end.
    EXPECT_NE(session.output().find("> Choice 19"), std::string::npos);
    EXPECT_NE(session.output().find("> Choice 13"), std::string::npos);
    // Choices far above the highlight were never drawn.
    EXPECT_EQ(session.output().find("Choice 5 "), std::string::npos);
}

TEST(MenuTerminal, SignalsFromElsewhereEndTheMenuAndRestoreTheTerminal)
{
    for (int signal : {SIGTERM, SIGINT, SIGHUP})
    {
        MenuSession session;
        session.wait_until_shown();
        session.send(signal);
        const Report report = session.finish();

        EXPECT_EQ(report.kind, "signalled") << signal;
        EXPECT_EQ(report.signal, signal);
        EXPECT_TRUE(report.terminal_restored) << signal;
        EXPECT_TRUE(report.handlers_restored) << signal;
        EXPECT_TRUE(session.cursor_shown_at_end()) << signal;
    }
}

TEST(MenuTerminal, AHangupEndsTheMenu)
{
    MenuSession session;
    session.wait_until_shown();
    session.close_terminal();
    const Report report = session.finish();
    EXPECT_TRUE((report.kind == "signalled" && report.signal == SIGHUP) || report.kind == "cancelled")
        << report.kind << " " << report.signal;
    EXPECT_TRUE(report.handlers_restored);
}

TEST(MenuTerminal, KeysTypedBeforeTheMenuAreDiscarded)
{
    MenuSession session({.wait_first = true});
    // An Enter typed early must not choose before the menu is seen.
    session.type("\r");
    session.wait_until_shown();
    session.type("\x1b[B\r");
    const Report report = session.finish();
    EXPECT_EQ(report.kind, "chosen");
    EXPECT_EQ(report.index, 1U);
}

TEST(MenuTerminal, NeedsATerminal)
{
    int pipe_ends[2] = {-1, -1};
    ASSERT_EQ(::pipe2(pipe_ends, O_CLOEXEC), 0);
    const pid_t child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0)
    {
        // A new session has no controlling terminal, so /dev/tty cannot be opened.
        ::setsid();
        ::close(pipe_ends[0]);
        const auto result = choose(kTitle, {"One"}, 0, EscapeLabel::Back);
        const char* text = !result && result.error() == "a terminal is needed to choose" ? "ok\n" : "wrong\n";
        static_cast<void>(::write(pipe_ends[1], text, std::strlen(text)));
        ::_exit(0);
    }
    ::close(pipe_ends[1]);
    char buffer[16] = {};
    const ssize_t count = ::read(pipe_ends[0], buffer, sizeof buffer - 1);
    ::close(pipe_ends[0]);
    ::waitpid(child, nullptr, 0);
    EXPECT_EQ(std::string(buffer, count > 0 ? static_cast<std::size_t>(count) : 0), "ok\n");
}

} // namespace
