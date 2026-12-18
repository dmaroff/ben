#include "shelf.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace
{

using namespace std::chrono_literals;
using ben::shell::CursorPosition;
using ben::shell::CursorReply;
using ben::shell::ReplyForm;
using ben::shell::Shelf;
using ben::shell::ShelfContext;
using ben::shell::ShelfKey;
using ben::shell::ShelfKeyDecoder;
using ben::shell::ShelfLayout;
using ben::shell::ShelfOutputFilter;
using ben::shell::ShelfRefusal;
using ben::shell::ShelfStep;
using ben::shell::WindowSize;

// `input` through a filter with the shelf open over `bash_rows`, or closed, whole.
std::string filtered(std::string_view input, std::optional<std::uint16_t> bash_rows = 18)
{
    ShelfOutputFilter filter;
    filter.set_bash_rows(bash_rows);
    return filter.filter(input);
}

// Every way of cutting `input` in two, and byte by byte, gives the same as whole.
void expect_same_however_split(std::string_view input, std::optional<std::uint16_t> bash_rows = 18)
{
    const std::string whole = filtered(input, bash_rows);
    for (std::size_t cut = 0; cut <= input.size(); ++cut)
    {
        ShelfOutputFilter filter;
        filter.set_bash_rows(bash_rows);
        std::string out = filter.filter(input.substr(0, cut));
        out += filter.filter(input.substr(cut));
        EXPECT_EQ(out, whole) << "cut at " << cut << " of " << ::testing::PrintToString(std::string(input));
    }
    ShelfOutputFilter filter;
    filter.set_bash_rows(bash_rows);
    std::string out;
    for (const char byte : input)
    {
        out += filter.filter(std::string_view(&byte, 1));
    }
    EXPECT_EQ(out, whole) << "byte by byte";
}

TEST(ShelfLayout, TwentyTwoRowsWhenTheTerminalIsTallEnoughThenFewerThenNone)
{
    using ben::shell::kDefaultShelfRows;
    EXPECT_EQ(kDefaultShelfRows, 22U);
    // Bash keeps at least eight rows, and the shelf is the rest, up to its height.
    EXPECT_EQ(
        ben::shell::shelf_layout(WindowSize{.rows = 60, .columns = 80}),
        (ShelfLayout{.shelf_rows = 22, .bash_rows = 38}));
    EXPECT_EQ(
        ben::shell::shelf_layout(WindowSize{.rows = 30, .columns = 80}),
        (ShelfLayout{.shelf_rows = 22, .bash_rows = 8}));
    EXPECT_EQ(
        ben::shell::shelf_layout(WindowSize{.rows = 24, .columns = 80}),
        (ShelfLayout{.shelf_rows = 16, .bash_rows = 8}));
    EXPECT_EQ(
        ben::shell::shelf_layout(WindowSize{.rows = 13, .columns = 80}),
        (ShelfLayout{.shelf_rows = 5, .bash_rows = 8}));
    EXPECT_EQ(
        ben::shell::shelf_layout(WindowSize{.rows = 11, .columns = 80}),
        (ShelfLayout{.shelf_rows = 3, .bash_rows = 8}));
    // A height of the user's own overrides the default.
    EXPECT_EQ(
        ben::shell::shelf_layout(WindowSize{.rows = 24, .columns = 80}, 10),
        (ShelfLayout{.shelf_rows = 10, .bash_rows = 14}));
    EXPECT_EQ(ben::shell::shelf_layout(WindowSize{.rows = 10, .columns = 80}), std::nullopt);
    EXPECT_EQ(ben::shell::shelf_layout(WindowSize{.rows = 24, .columns = 19}), std::nullopt);
}

TEST(ShelfOutputFilter, WhileClosedEveryByteAndSequencePassesUnchanged)
{
    const std::string input = "plain \x1b[1;31mred\x1b[0m \x1b[r\x1b[40;1H\x1b[2J\x1b]0;title\x07\x1b[?1049h"
                              "\x1b(0qq\x1b(B\x1b"
                              "c\x0e\x0f\x1bP+q\x1b\\done\r\n";
    EXPECT_EQ(filtered(input, std::nullopt), input);
    expect_same_however_split(input, std::nullopt);
}

TEST(ShelfOutputFilter, WhileOpenOnlyRegionsAndRowsBelowTheBashRowsChange)
{
    // The whole screen, or a region reaching below, ends at the last bash row.
    EXPECT_EQ(filtered("\x1b[r"), "\x1b[1;18r");
    EXPECT_EQ(filtered("\x1b[;r"), "\x1b[1;18r");
    EXPECT_EQ(filtered("\x1b[5;24r"), "\x1b[5;18r");
    EXPECT_EQ(filtered("\x1b[2;10r"), "\x1b[2;10r");
    // Absolute rows below the bash rows are the last bash row, the column kept.
    EXPECT_EQ(filtered("\x1b[24;7H"), "\x1b[18;7H");
    EXPECT_EQ(filtered("\x1b[999;999H"), "\x1b[18;999H");
    EXPECT_EQ(filtered("\x1b[30f"), "\x1b[18f");
    EXPECT_EQ(filtered("\x1b[20d"), "\x1b[18d");
    EXPECT_EQ(filtered("\x1b[18;1H\x1b[H\x1b[5B\x1b[3A"), "\x1b[18;1H\x1b[H\x1b[5B\x1b[3A");
    // Private sequences, strings and text are left alone.
    EXPECT_EQ(filtered("\x1b[?25l\x1b]2;\x1b[99;1H\x07x"), "\x1b[?25l\x1b]2;\x1b[99;1H\x07x");
    // In origin mode rows count from the region, so they are left alone.
    EXPECT_EQ(filtered("\x1b[?6h\x1b[24;1H"), "\x1b[?6h\x1b[24;1H");
    expect_same_however_split("a\x1b[5;24rb\x1b[24;7Hc\x1b[rd\x1b[30fe\x1b[?6h\x1b[24;1H");
}

TEST(ShelfOutputFilter, ResetSetsTheRegionAgainWhileOpen)
{
    EXPECT_EQ(
        filtered(
            "\x1b"
            "c"),
        "\x1b"
        "c\x1b[1;18r");
    EXPECT_EQ(
        filtered(
            "\x1b"
            "c",
            std::nullopt),
        "\x1b"
        "c");
}

TEST(ShelfOutputFilter, NotesWhatErasesTheShelfOnTheMainScreenOnly)
{
    for (const std::string_view erasing :
         {"\x1b[J", "\x1b[0J", "\x1b[2J", "\x1b[?J",
          "\x1b"
          "c",
          "\x1b[!p"})
    {
        ShelfOutputFilter filter;
        std::ignore = filter.filter(erasing);
        EXPECT_TRUE(filter.take_erased()) << ::testing::PrintToString(std::string(erasing));
        EXPECT_FALSE(filter.take_erased()) << "taken once";
    }
    for (const std::string_view harmless : {"\x1b[1J", "\x1b[3J", "\x1b[K", "\x1b[2K", "text"})
    {
        ShelfOutputFilter filter;
        std::ignore = filter.filter(harmless);
        EXPECT_FALSE(filter.take_erased()) << ::testing::PrintToString(std::string(harmless));
    }
    // On the alternate screen the shelf's own rows are not touched; leaving it may reset the
    // region, so that counts.
    ShelfOutputFilter filter;
    std::ignore = filter.filter("\x1b[?1049h\x1b[2J");
    EXPECT_TRUE(filter.alternate_screen());
    EXPECT_FALSE(filter.take_erased());
    std::ignore = filter.filter("\x1b[?1049l");
    EXPECT_FALSE(filter.alternate_screen());
    EXPECT_TRUE(filter.take_erased());
    std::ignore = filter.filter("\x1b[?1;47h");
    EXPECT_TRUE(filter.alternate_screen());
}

TEST(ShelfOutputFilter, RestoresTheAttributesAndCharacterSetsBashLeft)
{
    ShelfOutputFilter filter;
    std::ignore = filter.filter("\x1b[1m\x1b[31mbold red");
    EXPECT_EQ(filter.restore_state(), "\x1b[1m\x1b[31m\x1b(B\x1b)B\x0f");
    std::ignore = filter.filter("\x1b[0m\x1b[4m");
    EXPECT_EQ(filter.restore_state(), "\x1b[4m\x1b(B\x1b)B\x0f");
    std::ignore = filter.filter("\x1b[m");
    EXPECT_EQ(filter.restore_state(), "\x1b(B\x1b)B\x0f");
    // Line drawing in G0, as `top` and dialog programs use it, and G1 shifted in.
    std::ignore = filter.filter("\x1b(0\x1b)0\x0e");
    EXPECT_EQ(filter.restore_state(), "\x1b(0\x1b)0\x0e");
    std::ignore = filter.filter("\x0f\x1b(B");
    EXPECT_EQ(filter.restore_state(), "\x1b(B\x1b)0\x0f");
}

TEST(ShelfOutputFilter, CountsBashsCursorQueriesAndKnowsWhenItIsBetweenSequences)
{
    ShelfOutputFilter filter;
    std::ignore = filter.filter("\x1b[6n x \x1b[6n\x1b[5n");
    EXPECT_EQ(filter.take_cursor_queries(), 2U);
    EXPECT_EQ(filter.take_cursor_queries(), 0U);
    EXPECT_EQ(filter.filter("abc\x1b[3"), "abc");
    EXPECT_FALSE(filter.idle());
    EXPECT_EQ(filter.filter("1m"), "\x1b[31m");
    EXPECT_TRUE(filter.idle());
}

TEST(ShelfOutputFilter, GivesTheWholeScreenToAFullScreenProgram)
{
    ShelfOutputFilter filter;
    filter.set_bash_rows(18);
    EXPECT_EQ(filter.filter("a\x1b[?1049h\x1b[24;1Hb"), "a\x1b[?1049h\x1b[r\x1b[24;1Hb");
    EXPECT_TRUE(filter.take_released());
    EXPECT_FALSE(filter.take_released()) << "taken once";
    // Not again while it stays there.
    EXPECT_EQ(filter.filter("\x1b[?1049h\x1b[?1049l"), "\x1b[?1049h\x1b[?1049l");
    EXPECT_FALSE(filter.take_released());
}

TEST(ShelfOutputFilter, HoldsWhatFollowsLeavingTheAlternateScreenWhenAsked)
{
    ShelfOutputFilter filter;
    filter.set_bash_rows(18);
    filter.set_hold_after_alternate_screen(true);
    EXPECT_EQ(filter.filter("\x1b[?1049hx\x1b[?1049l$ prompt"), "\x1b[?1049h\x1b[rx\x1b[?1049l");
    EXPECT_EQ(filter.take_remainder(), "$ prompt");
    EXPECT_EQ(filter.take_remainder(), "");
}

TEST(CursorReply, IsTakenOutOfTheKeysHoweverItIsSplit)
{
    for (const bool extended : {false, true})
    {
        const std::string input = extended ? "ab\x1b[A\x1b[?12;34;1Rcd" : "ab\x1b[A\x1b[12;34Rcd";
        for (std::size_t cut = 0; cut <= input.size(); ++cut)
        {
            std::string partial;
            std::size_t skip = 0;
            std::string first = input.substr(0, cut);
            std::optional<CursorReply> found = ben::shell::take_cursor_reply(first, partial, skip, ReplyForm::Any);
            std::string second = input.substr(cut);
            if (!found)
            {
                found = ben::shell::take_cursor_reply(second, partial, skip, ReplyForm::Any);
            }
            EXPECT_EQ(found, (CursorReply{.position = {.row = 12, .column = 34}, .extended = extended}))
                << "cut at " << cut;
            EXPECT_EQ(first + second, "ab\x1b[Acd") << "cut at " << cut;
            EXPECT_TRUE(partial.empty()) << "cut at " << cut;
        }
    }
}

TEST(CursorReply, BashsOwnRepliesOtherFormsAndOtherKeysAreLeftInPlace)
{
    std::string keys = "\x1b[3;4R\x1b[5;6R";
    std::string partial;
    std::size_t skip = 1;
    const std::optional<CursorReply> found = ben::shell::take_cursor_reply(keys, partial, skip, ReplyForm::Plain);
    ASSERT_TRUE(found);
    EXPECT_EQ(found->position, (CursorPosition{.row = 5, .column = 6}));
    EXPECT_EQ(keys, "\x1b[3;4R");
    EXPECT_EQ(skip, 0U);

    // Where the terminal answers the extended query, Ctrl+F3 (`ESC [1;5R`) is a key.
    keys = "\x1b[1;5R";
    EXPECT_EQ(ben::shell::take_cursor_reply(keys, partial, skip, ReplyForm::Extended), std::nullopt);
    EXPECT_EQ(keys, "\x1b[1;5R");

    // Arrows, function keys and a lone Escape are not replies; only a possible start of one
    // at the end waits for the next read.
    keys = "\x1b[1;5A\x1b[24~\x1bOP";
    EXPECT_EQ(ben::shell::take_cursor_reply(keys, partial, skip, ReplyForm::Any), std::nullopt);
    EXPECT_EQ(keys, "\x1b[1;5A\x1b[24~\x1bOP");
    EXPECT_TRUE(partial.empty());
    keys = "x\x1b";
    EXPECT_EQ(ben::shell::take_cursor_reply(keys, partial, skip, ReplyForm::Any), std::nullopt);
    EXPECT_EQ(keys, "x");
    EXPECT_EQ(partial, "\x1b");
}

TEST(ShelfDrawing, UsesAbsoluteMovesOnlyAndPutsTheCursorAndStateBack)
{
    const ShelfLayout layout{.shelf_rows = 3, .bash_rows = 9};
    const std::string drawn =
        ben::shell::draw_shelf(layout, 12, {"rule", "line"}, CursorPosition{.row = 4, .column = 7}, "\x1b[1m");
    EXPECT_EQ(
        drawn, "\x1b[1;9r\x1b[?7l"
               "\x1b[10;1H\x1b[0m\x1b(B\x0f\x1b[2Krule"
               "\x1b[11;1H\x1b[0m\x1b(B\x0f\x1b[2Kline"
               "\x1b[12;1H\x1b[0m\x1b(B\x0f\x1b[2K\x1b[?7h"
               "\x1b[4;7H\x1b[0m\x1b[1m");
    // Ben never uses the terminal's saved cursor while bash runs: a program may hold it.
    EXPECT_EQ(
        drawn.find(
            "\x1b"
            "7"),
        std::string::npos);
    EXPECT_EQ(drawn.find("\x1b[s"), std::string::npos);

    // A cursor in the shelf's rows: the screen scrolls up into scrollback first.
    EXPECT_TRUE(
        ben::shell::draw_shelf(layout, 12, {}, CursorPosition{.row = 12, .column = 1}, "")
            .starts_with("\x1b[r\x1b[12;1H\n\n\n\x1b[1;9r"));

    EXPECT_EQ(
        ben::shell::close_shelf(9, 12, CursorPosition{.row = 9, .column = 1}, ""),
        "\x1b[r\x1b[10;1H\x1b[0m\x1b[J\x1b[9;1H\x1b[0m");
    // A screen now too short for the shelf's rows: nothing of bash's is erased.
    EXPECT_EQ(
        ben::shell::close_shelf(18, 10, CursorPosition{.row = 10, .column = 3}, "\x1b[1m"),
        "\x1b[r\x1b[10;3H\x1b[0m\x1b[1m");
    EXPECT_EQ(ben::shell::shelf_clear_below(CursorPosition{.row = 4, .column = 9}), "\x1b[5;1H\x1b[0m\x1b[J");
    EXPECT_EQ(
        ben::shell::shelf_exit_reset(9), "\x1b"
                                         "7\x1b[r\x1b[10;1H\x1b[0m\x1b[J\x1b"
                                         "8");
}

// The `Shelf` state machine, without a terminal.
struct ShelfDriver
{
    ShelfContext context{.size = {.rows = 24, .columns = 80}, .at_prompt = true, .can_draw = true, .now = {}};
    Shelf shelf{
        context.size,
        [](ShelfLayout layout, std::uint16_t)
        {
            std::vector<std::string> rows(layout.shelf_rows);
            rows.front() = "Ben AI shelf";
            return rows;
        },
        10};

    ShelfStep type(std::string keys)
    {
        return shelf.input(keys, context);
    }

    // F7 at a prompt on row `row`, with a terminal that answers only the plain query.
    ShelfStep open(std::uint16_t row = 5)
    {
        EXPECT_FALSE(shelf.toggle(context).query.empty());
        return type("\x1b[" + std::to_string(row) + ";3R");
    }

    ShelfStep later(std::chrono::milliseconds time = std::chrono::milliseconds{200})
    {
        context.now += time;
        return shelf.check(context);
    }
};

TEST(Shelf, OpensAfterTheCursorIsKnownThenSizesBashAndCloses)
{
    ShelfDriver driver;
    const ShelfStep asked = driver.shelf.toggle(driver.context);
    EXPECT_EQ(asked.query, "\x1b[?6n\x1b[6n") << "both, until the terminal shows which it answers";
    EXPECT_TRUE(asked.screen.empty());
    EXPECT_FALSE(asked.resize);
    // Output is held until the reply.
    EXPECT_TRUE(driver.shelf.output("held", driver.context).screen.empty());

    const ShelfStep drawn = driver.type("\x1b[5;3R");
    EXPECT_TRUE(drawn.screen.starts_with("\x1b[1;14r"));
    EXPECT_EQ(drawn.resize, (WindowSize{.rows = 14, .columns = 80}));
    EXPECT_EQ(drawn.output, "held");
    EXPECT_TRUE(driver.shelf.drawn());

    EXPECT_EQ(driver.shelf.toggle(driver.context).query, "\x1b[6n") << "the plain form, once learnt";
    const ShelfStep closed = driver.type("\x1b[5;3R");
    EXPECT_TRUE(closed.screen.starts_with("\x1b[r\x1b[15;1H"));
    EXPECT_EQ(closed.resize, (WindowSize{.rows = 24, .columns = 80}));
    EXPECT_FALSE(driver.shelf.drawn());
}

TEST(Shelf, TheStartupCheckHoldsNoOutputAndNoEscape)
{
    ShelfDriver driver;
    EXPECT_EQ(driver.shelf.probe(driver.context.now).query, "\x1b[?6n\x1b[6n");
    EXPECT_TRUE(driver.shelf.probing());
    EXPECT_EQ(driver.shelf.reports_cursor(), std::nullopt);
    EXPECT_EQ(driver.shelf.output("shown", driver.context).screen, "shown");
    std::string keys = "\x1b";
    std::ignore = driver.shelf.input(keys, driver.context);
    EXPECT_EQ(keys, "\x1b") << "the user's Escape is not held for a reply";
    keys = "a\x1b[5;3Rb";
    std::ignore = driver.shelf.input(keys, driver.context);
    EXPECT_EQ(keys, "ab");
    EXPECT_EQ(driver.shelf.reports_cursor(), true);
    EXPECT_FALSE(driver.shelf.probing());
    EXPECT_FALSE(driver.shelf.drawn());
    EXPECT_TRUE(driver.shelf.probe(driver.context.now).query.empty()) << "asked once";
}

TEST(Shelf, ATerminalThatNeverAnswersTheStartupCheckHasNoShelfAndALateReplyIsNotTyped)
{
    ShelfDriver driver;
    std::ignore = driver.shelf.probe(driver.context.now);
    std::ignore = driver.later(ben::shell::kShelfProbeTimeout);
    EXPECT_EQ(driver.shelf.reports_cursor(), false);
    EXPECT_EQ(driver.shelf.toggle(driver.context).refused, ShelfRefusal::NoCursorReport);
    std::string keys = "\x1b";
    std::ignore = driver.shelf.input(keys, driver.context);
    EXPECT_EQ(keys, "\x1b");
    keys = "x\x1b[5;3Ry";
    std::ignore = driver.shelf.input(keys, driver.context);
    EXPECT_EQ(keys, "xy");
}

TEST(Shelf, LearnsTheExtendedReplyAndDropsThePlainOneThatFollows)
{
    ShelfDriver driver;
    std::ignore = driver.shelf.toggle(driver.context);
    std::string keys = "\x1b[?5;3;1R\x1b[5;3Rx";
    const ShelfStep drawn = driver.shelf.input(keys, driver.context);
    EXPECT_FALSE(drawn.screen.empty());
    EXPECT_EQ(keys, "x");
    EXPECT_EQ(driver.shelf.toggle(driver.context).query, "\x1b[?6n");

    // In two reads.
    ShelfDriver split;
    std::ignore = split.shelf.toggle(split.context);
    std::string first = "\x1b[?5;3R";
    std::ignore = split.shelf.input(first, split.context);
    std::string second = "\x1b[5;3R";
    std::ignore = split.shelf.input(second, split.context);
    EXPECT_EQ(second, "");
}

TEST(Shelf, ATerminalThatNeverReportsTheCursorHasNoShelf)
{
    ShelfDriver driver;
    std::ignore = driver.shelf.toggle(driver.context);
    std::ignore = driver.shelf.output("held", driver.context);
    const ShelfStep gave_up = driver.later(ben::shell::kShelfQueryTimeout);
    EXPECT_EQ(gave_up.refused, ShelfRefusal::NoCursorReport);
    EXPECT_EQ(gave_up.output, "held");
    EXPECT_TRUE(gave_up.screen.empty());
    EXPECT_FALSE(driver.shelf.drawn());
    EXPECT_EQ(driver.shelf.toggle(driver.context).refused, ShelfRefusal::NoCursorReport);
}

TEST(Shelf, IsRefusedOnATerminalTooSmallAndKeepsBashEightRows)
{
    ShelfDriver small;
    small.context.size = {.rows = 10, .columns = 80};
    const ShelfStep refused = small.shelf.toggle(small.context);
    EXPECT_EQ(refused.refused, ShelfRefusal::TooSmall);
    EXPECT_TRUE(refused.query.empty());

    ShelfDriver driver;
    std::ignore = driver.open();
    // Shorter: the shelf shrinks, and bash keeps 8 rows.
    driver.context.size = {.rows = 13, .columns = 80};
    std::ignore = driver.shelf.check(driver.context);
    const ShelfStep shrunk = driver.type("\x1b[5;3R");
    EXPECT_EQ(shrunk.resize, (WindowSize{.rows = 8, .columns = 80}));
    // Too short: bash gets every row, and the shelf returns when there is room again.
    driver.context.size = {.rows = 9, .columns = 80};
    const ShelfStep hidden = driver.later();
    EXPECT_EQ(hidden.resize, (WindowSize{.rows = 9, .columns = 80}));
    ASSERT_FALSE(hidden.query.empty());
    const ShelfStep closed = driver.type("\x1b[5;3R");
    EXPECT_TRUE(closed.screen.starts_with("\x1b[r\x1b[9;1H")) << "what is left of the old shelf is erased";
    EXPECT_FALSE(driver.shelf.drawn());
    EXPECT_TRUE(driver.shelf.wanted());
    driver.context.size = {.rows = 24, .columns = 80};
    std::ignore = driver.later();
    std::ignore = driver.type("\x1b[5;3R");
    EXPECT_TRUE(driver.shelf.drawn());
}

TEST(Shelf, ReleasesTheScreenToAFullScreenProgramAndComesBack)
{
    ShelfDriver driver;
    std::ignore = driver.open();
    driver.context.at_prompt = false;
    const ShelfStep entered = driver.shelf.output("\x1b[?1049h", driver.context);
    EXPECT_EQ(entered.screen, "\x1b[?1049h\x1b[r");
    EXPECT_EQ(entered.resize, (WindowSize{.rows = 24, .columns = 80}));
    EXPECT_FALSE(driver.shelf.drawn());
    EXPECT_TRUE(driver.later().query.empty()) << "nothing is drawn over the program";

    const ShelfStep left = driver.shelf.output("\x1b[?1049l$ ", driver.context);
    EXPECT_EQ(left.screen, "\x1b[?1049l");
    EXPECT_FALSE(left.query.empty()) << "drawn again before anything more is shown";
    const ShelfStep drawn = driver.type("\x1b[5;3R");
    EXPECT_EQ(drawn.resize, (WindowSize{.rows = 14, .columns = 80}));
    EXPECT_EQ(drawn.output, "$ ");
    EXPECT_TRUE(driver.shelf.drawn());
}

TEST(Shelf, AResizeDuringACommandIsClearedAtTheNextPrompt)
{
    ShelfDriver driver;
    std::ignore = driver.open();
    driver.context.at_prompt = false;
    driver.context.size = {.rows = 30, .columns = 80};
    const ShelfStep resized = driver.shelf.check(driver.context);
    EXPECT_EQ(resized.resize, (WindowSize{.rows = 20, .columns = 80})) << "a running program does not wait";
    const ShelfStep drawn = driver.type("\x1b[5;3R");
    EXPECT_EQ(drawn.screen.find("\x1b[6;1H\x1b[0m\x1b[J"), std::string::npos);

    driver.context.at_prompt = true;
    EXPECT_FALSE(driver.later().query.empty());
    EXPECT_TRUE(driver.type("\x1b[5;3R").screen.starts_with("\x1b[6;1H\x1b[0m\x1b[J"));
    EXPECT_TRUE(driver.later().query.empty()) << "once";
}

TEST(Shelf, ExitBytesAreGivenOnlyWhileDrawn)
{
    ShelfDriver driver;
    EXPECT_EQ(driver.shelf.fatal_reset_bytes(), "");
    std::ignore = driver.open();
    EXPECT_EQ(driver.shelf.fatal_reset_bytes(), ben::shell::shelf_exit_reset(14));
    EXPECT_EQ(driver.shelf.exit_bytes(), ben::shell::shelf_exit_reset(14));
    EXPECT_EQ(driver.shelf.exit_bytes(), "");
}

TEST(Shelf, BensOwnScreenHasEveryRowAndTheShelfIsDrawnAgainAfterIt)
{
    ShelfDriver driver;
    EXPECT_EQ(driver.shelf.own_screen_entered(), "");
    EXPECT_EQ(driver.shelf.own_screen_left(), "");
    std::ignore = driver.open();
    EXPECT_EQ(driver.shelf.own_screen_entered(), "\x1b[r");
    EXPECT_EQ(
        driver.shelf.own_screen_left(), "\x1b"
                                        "7\x1b[1;14r\x1b"
                                        "8");
    EXPECT_FALSE(driver.later().query.empty()) << "drawn again";
}

// F7 again: the reply to the query says the cursor is on row `row`.
ShelfStep close_at(ShelfDriver& driver, std::uint16_t row)
{
    EXPECT_FALSE(driver.shelf.toggle(driver.context).query.empty());
    return driver.type("\x1b[" + std::to_string(row) + ";3R");
}

TEST(Shelf, ClosingMovesTheContentBackByTheRowsOpeningScrolledItAway)
{
    ShelfDriver driver;
    // The prompt on the last of 24 rows: opening scrolls ten of them up.
    EXPECT_TRUE(driver.open(24).screen.starts_with("\x1b[r\x1b[24;1H\n\n\n\n\n\n\n\n\n\n"));
    const ShelfStep closed = close_at(driver, 14);
    EXPECT_NE(closed.screen.find("\x1b[J\x1b[10T\x1b[24;3H"), std::string::npos)
        << ::testing::PrintToString(closed.screen);
}

TEST(Shelf, OpeningAgainTakesTheBlankRowsOutRatherThanScrollingThemIntoScrollback)
{
    ShelfDriver driver;
    std::ignore = driver.open(24);
    std::ignore = close_at(driver, 14);
    for (int cycle = 0; cycle < 3; ++cycle)
    {
        const ShelfStep opened = driver.open(24);
        EXPECT_TRUE(opened.screen.starts_with("\x1b[r\x1b[0m\x1b[H\x1b[10M\x1b[1;14r"))
            << ::testing::PrintToString(opened.screen);
        EXPECT_EQ(opened.screen.find('\n'), std::string::npos);
        const ShelfStep closed = close_at(driver, 14);
        EXPECT_NE(closed.screen.find("\x1b[10T\x1b[24;3H"), std::string::npos)
            << ::testing::PrintToString(closed.screen);
    }
}

TEST(Shelf, BlankRowsThatMayHaveScrolledAwayAreLeftAlone)
{
    for (const std::string& output :
         {std::string("\r\n$ "), std::string(200, 'x'), std::string("\x1b[Hhi"), std::string("\x1b[2S")})
    {
        ShelfDriver driver;
        std::ignore = driver.open(24);
        std::ignore = close_at(driver, 14);
        std::ignore = driver.shelf.output(output, driver.context);
        EXPECT_EQ(driver.open(24).screen.find("\x1b[10M"), std::string::npos) << ::testing::PrintToString(output);
    }
    // Readline redrawing its own line scrolls nothing.
    ShelfDriver driver;
    std::ignore = driver.open(24);
    std::ignore = close_at(driver, 14);
    std::ignore = driver.shelf.output("\r\x1b[K\r$ echo\x1b[A\r\n", driver.context);
    EXPECT_NE(driver.open(24).screen.find("\x1b[10M"), std::string::npos);
}

TEST(Shelf, OutputWhileOpenIsCountedAndAClearForgetsIt)
{
    ShelfDriver driver;
    // Two rows below the cursor in bash's 14, on a screen that has not filled.
    EXPECT_EQ(driver.open(12).screen.find('\n'), std::string::npos);
    std::ignore = driver.shelf.output("a\r\nb\r\nc\r\nd\r\ne\r\n$ ", driver.context);
    EXPECT_NE(close_at(driver, 14).screen.find("\x1b[3T"), std::string::npos) << "five line feeds, two rows free";

    ShelfDriver cleared;
    std::ignore = cleared.open(24);
    std::ignore = cleared.shelf.output("\x1b[H\x1b[2J\x1b[3J$ ", cleared.context);
    std::ignore = cleared.later();
    std::ignore = cleared.type("\x1b[1;3R");
    const ShelfStep closed = close_at(cleared, 1);
    EXPECT_EQ(closed.screen.find('T'), std::string::npos) << ::testing::PrintToString(closed.screen);
}

TEST(Shelf, NothingMovesWhenOpeningScrolledNothing)
{
    ShelfDriver driver;
    std::ignore = driver.open(5);
    EXPECT_EQ(close_at(driver, 5).screen.find('T'), std::string::npos);
}

// One of Ben's own lines below the prompt, on the last row, scrolls one blank row away and
// leaves the cursor a row higher: only the blank rows still there are taken out.
TEST(Shelf, NoMoreBlankRowsAreTakenThanTheCursorIsBelowBashsRows)
{
    ShelfDriver driver;
    std::ignore = driver.open(24);
    std::ignore = close_at(driver, 14);
    EXPECT_TRUE(driver.open(23).screen.starts_with("\x1b[r\x1b[0m\x1b[H\x1b[9M\x1b[1;14r"));
}

TEST(Shelf, OutputThatMayScrollUnseenLeavesTheBlankRowsAlone)
{
    // Each may scroll the screen with fewer line feeds than there are rows below the cursor:
    // up past the top, where the cursor stops; a repeated character; a restored cursor.
    for (const std::string& output :
         {std::string("\x1b[99A\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n"), std::string("x\x1b[500b"),
          std::string("\x1b[u")})
    {
        ShelfDriver driver;
        // Opening scrolls two rows, so closing leaves the prompt four rows from the bottom.
        std::ignore = driver.open(17);
        std::ignore = close_at(driver, 14);
        std::ignore = driver.shelf.output(output, driver.context);
        EXPECT_EQ(driver.open(24).screen.find('M'), std::string::npos) << ::testing::PrintToString(output);
    }
}

TEST(ShelfDrawing, AProgramThatTurnedAutowrapOffGetsItBackOff)
{
    ben::shell::ShelfOutputFilter filter;
    std::ignore = filter.filter("\x1b[?7l");
    EXPECT_TRUE(filter.restore_state().ends_with("\x1b[?7l"));
    std::ignore = filter.filter("\x1b[?7h");
    EXPECT_EQ(filter.restore_state().find("\x1b[?7"), std::string::npos);
}

constexpr std::string_view kF7 = "\x1b[18~";

std::vector<ShelfKey> keys_of(std::string_view bytes)
{
    ShelfKeyDecoder decoder(kF7, 'q');
    return decoder.decode(bytes, {});
}

TEST(ShelfKeys, EveryKeyOfTheShelfIsReadInItsForms)
{
    using enum ShelfKey;
    EXPECT_EQ(keys_of("\x1b[A\x1bOA\x1b[B\x1bOB"), (std::vector{Up, Up, Down, Down}));
    EXPECT_EQ(keys_of("\x1b[5~\x1b[6~"), (std::vector{PageUp, PageDown}));
    EXPECT_EQ(keys_of("\x1b[H\x1bOH\x1b[1~\x1b[7~"), (std::vector{Home, Home, Home, Home}));
    EXPECT_EQ(keys_of("\x1b[F\x1bOF\x1b[4~\x1b[8~"), (std::vector{End, End, End, End}));
    // Nothing is chosen or placed in the shelf, so Enter and Tab mean nothing there.
    EXPECT_EQ(keys_of("\t\x1b[Z\r\n\x1bOM"), (std::vector{Ignored}));
    EXPECT_EQ(keys_of("q\x1b[18~"), (std::vector{Dismiss, Focus}));
    EXPECT_EQ(keys_of("\x1b\x1b"), (std::vector{Escape}));
}

TEST(ShelfKeys, TheAiShortcutIsReadWhateverItsBytesAre)
{
    for (const std::string_view ask : {std::string_view("\0", 1), std::string_view("\x1d"), std::string_view("\x1b\r")})
    {
        ShelfKeyDecoder decoder(kF7, 'q', ask);
        EXPECT_EQ(decoder.decode("q" + std::string(ask), {}), (std::vector{ShelfKey::Dismiss, ShelfKey::Ask}));
        // Inside a paste it is only pasted text.
        EXPECT_EQ(decoder.decode("\x1b[200~" + std::string(ask) + "\x1b[201~", {}), std::vector{ShelfKey::Ignored});
    }
}

TEST(ShelfKeys, TheConfiguredKeysAreTheOnlyOnesThatAct)
{
    ShelfKeyDecoder decoder("\x1e", 'x');
    EXPECT_EQ(
        decoder.decode("q\x1b[18~\x1ex", {}), (std::vector{ShelfKey::Ignored, ShelfKey::Focus, ShelfKey::Dismiss}));
}

TEST(ShelfKeys, KeysWithNoMeaningAreOneIgnoredKeyThatTheCoreSaysSomethingAbout)
{
    using ben::shell::ShelfKey;
    // Text, control keys such as Ctrl+U, Alt with a key or an arrow, modified arrows and other
    // function keys: a run of them is one.
    EXPECT_EQ(keys_of("abc Q\x03\x04\x15\x7f\x1bq\x1bz"), std::vector{ShelfKey::Ignored});
    EXPECT_EQ(keys_of("\x1b\x1b[A\x1b[1;5A\x1b[1;2H\x1b[24~\x1bOP\x1b[15~\x1b[?1;2R"), std::vector{ShelfKey::Ignored});
    EXPECT_EQ(keys_of("\x15/goodbye"), std::vector{ShelfKey::Ignored});
    // Between keys that mean something, each run is noted.
    EXPECT_EQ(
        keys_of("x\x1b[Ay\x1b[By"),
        (std::vector{ShelfKey::Ignored, ShelfKey::Up, ShelfKey::Ignored, ShelfKey::Down, ShelfKey::Ignored}));
}

TEST(ShelfKeys, ABracketedPasteIsOneIgnoredKeyHoweverItIsSplit)
{
    const std::string paste = "\x1b[200~q\r\t\x1b[Aq\r\x1b[201~q";
    for (std::size_t cut = 0; cut <= paste.size(); ++cut)
    {
        ShelfKeyDecoder decoder(kF7, 'q');
        std::vector<ShelfKey> keys = decoder.decode(std::string_view(paste).substr(0, cut), {});
        const std::vector<ShelfKey> rest = decoder.decode(std::string_view(paste).substr(cut), {});
        keys.insert(keys.end(), rest.begin(), rest.end());
        EXPECT_EQ(keys, (std::vector{ShelfKey::Ignored, ShelfKey::Dismiss})) << "cut at " << cut;
        EXPECT_FALSE(decoder.in_paste());
    }
}

TEST(ShelfKeys, ASplitSequenceIsOneKeyAndALoneEscapeWaits)
{
    const std::string_view up = "\x1b[A";
    const auto start = ben::shell::readline::Clock::time_point{};
    for (std::size_t cut = 1; cut < up.size(); ++cut)
    {
        ShelfKeyDecoder decoder(kF7, 'q');
        EXPECT_TRUE(decoder.decode(up.substr(0, cut), start).empty());
        EXPECT_TRUE(decoder.deadline().has_value());
        EXPECT_EQ(decoder.decode(up.substr(cut), start), std::vector{ShelfKey::Up}) << "cut at " << cut;
        EXPECT_FALSE(decoder.deadline().has_value());
    }
    ShelfKeyDecoder decoder(kF7, 'q');
    EXPECT_TRUE(decoder.decode("\x1b", start).empty());
    EXPECT_EQ(decoder.timeout(start + 1ms), std::nullopt);
    EXPECT_EQ(decoder.timeout(start + 100ms), ShelfKey::Escape);
    EXPECT_EQ(decoder.timeout(start + 200ms), std::nullopt);
    // Any other unfinished sequence is dropped, not taken for Esc.
    EXPECT_TRUE(decoder.decode("\x1b[1;", start).empty());
    EXPECT_EQ(decoder.timeout(start + 100ms), std::nullopt);
    EXPECT_EQ(decoder.decode("q", start), std::vector{ShelfKey::Dismiss});
}

TEST(ShelfLayouts, TheConfiguredHeightShrinksToLeaveBashItsRows)
{
    using ben::shell::shelf_layout;
    EXPECT_EQ(shelf_layout({.rows = 40, .columns = 80}, 15), (ShelfLayout{.shelf_rows = 15, .bash_rows = 25}));
    EXPECT_EQ(shelf_layout({.rows = 13, .columns = 80}, 15), (ShelfLayout{.shelf_rows = 5, .bash_rows = 8}));
    EXPECT_EQ(shelf_layout({.rows = 24, .columns = 80}, 3), (ShelfLayout{.shelf_rows = 3, .bash_rows = 21}));
    EXPECT_EQ(shelf_layout({.rows = 10, .columns = 80}, 15), std::nullopt);
}

} // namespace
