// TEST-61: the AI shelf's transcript and how it is drawn.

#include "transcript.hpp"
#include "transcript_view.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <unistd.h>
#include <variant>
#include <vector>

namespace
{

using ben::shell::AssistantReply;
using ben::shell::Cancelled;
using ben::shell::CommandLine;
using ben::shell::ConversationState;
using ben::shell::Failed;
using ben::shell::layout_transcript;
using ben::shell::render_shelf;
using ben::shell::RowStyle;
using ben::shell::ShelfAppearance;
using ben::shell::ShelfFocus;
using ben::shell::Suggestion;
using ben::shell::Thinking;
using ben::shell::Transcript;
using ben::shell::TranscriptRow;
using ben::shell::TranscriptScroll;

// `count` requests, each answered with one line: two rows each, with an empty row between.
Transcript numbered(int count)
{
    Transcript transcript;
    for (int number = 1; number <= count; ++number)
    {
        const std::uint64_t id = transcript.submit(std::format("request {}", number));
        transcript.resolve(id, AssistantReply{.text = std::format("reply {}", number)});
    }
    return transcript;
}

std::vector<std::string> texts(const std::vector<TranscriptRow>& rows)
{
    std::vector<std::string> result;
    for (const TranscriptRow& row : rows)
    {
        result.push_back(row.text);
    }
    return result;
}

// What each message row says, without its border: the text between a box's sides, and the whole of
// a row drawn without one. Edges and the empty rows between boxes are left out.
std::vector<std::string> bodies(const std::vector<TranscriptRow>& rows)
{
    std::vector<std::string> result;
    for (const TranscriptRow& row : rows)
    {
        if (row.style == RowStyle::Border || row.style == RowStyle::Gap)
        {
            continue;
        }
        result.push_back(
            row.content_begin > 0 ? row.text.substr(row.content_begin, row.content_end - row.content_begin) : row.text);
    }
    return result;
}

// `text` without its escape sequences.
std::string plain(std::string_view text)
{
    std::string result;
    for (std::size_t index = 0; index < text.size(); ++index)
    {
        if (text[index] == '\x1b' && index + 1 < text.size() && text[index + 1] == '[')
        {
            index = text.find_first_of("mH", index);
            if (index == std::string_view::npos)
            {
                break;
            }
            continue;
        }
        result += text[index];
    }
    return result;
}

std::string rule(std::string_view glyph, std::size_t count)
{
    std::string text;
    for (std::size_t index = 0; index < count; ++index)
    {
        text += glyph;
    }
    return text;
}

TEST(Transcript, APendingRequestGetsOneOutcome)
{
    Transcript transcript;
    const std::uint64_t id = transcript.submit("why");
    EXPECT_TRUE(std::holds_alternative<Thinking>(transcript.exchanges().back().outcome));
    EXPECT_TRUE(transcript.resolve(id, Cancelled{}));
    // A reply that arrives after the cancellation changes nothing.
    EXPECT_FALSE(transcript.resolve(id, AssistantReply{.text = "late"}));
    EXPECT_TRUE(std::holds_alternative<Cancelled>(transcript.exchanges().back().outcome));
    EXPECT_FALSE(transcript.resolve(id + 1, Cancelled{}));
}

TEST(Transcript, KeepsTheMostRecentExchangesAndSaysWhenOlderOnesAreGone)
{
    Transcript transcript(3);
    for (int number = 1; number <= 3; ++number)
    {
        transcript.submit(std::format("request {}", number));
    }
    EXPECT_FALSE(transcript.removed_earlier());
    transcript.submit("request 4");
    ASSERT_EQ(transcript.exchanges().size(), 3U);
    EXPECT_EQ(transcript.exchanges().front().request, "request 2");
    EXPECT_EQ(transcript.exchanges().back().id, 4U);
    EXPECT_EQ(layout_transcript(transcript, 60, true).front().text, "Earlier messages were removed.");
    EXPECT_EQ(ben::shell::kMaxExchanges, 1000U);
}

Transcript one_exchange()
{
    Transcript transcript;
    const std::uint64_t id = transcript.submit("list them");
    transcript.resolve(
        id,
        AssistantReply{
            .text = "Here.",
            .commands = {Suggestion{.command = CommandLine::create("ls -la").value(), .description = "Every entry."}},
            .notes = {"A note."}});
    return transcript;
}

// Each request and each reply is a labelled box, both left-aligned, with one empty row between.
TEST(TranscriptLayout, EachMessageIsALabelledRoundedBoxAndBothSidesAreLeftAligned)
{
    const std::vector<std::string> expected{
        "╭─ YOU ────────────────╮", "│ list them            │", "╰──────────────────────╯", "",
        "╭─ BEN AI ─────────────╮", "│ Here.                │", "│ Every entry.         │", "│ A note.              │",
        "╰──────────────────────╯"};
    const std::vector<TranscriptRow> rows = layout_transcript(one_exchange(), 24, true);
    EXPECT_EQ(texts(rows), expected);
    for (const TranscriptRow& row : rows)
    {
        EXPECT_EQ(row.indent, 0U) << "left-aligned: " << row.text;
    }
    EXPECT_EQ(rows[1].style, RowStyle::Request);
    EXPECT_FALSE(rows[1].by_ben);
    EXPECT_EQ(rows[3].style, RowStyle::Gap);
    EXPECT_TRUE(rows[4].by_ben);
    EXPECT_EQ(rows[6].style, RowStyle::Description);
    EXPECT_EQ(rows[7].style, RowStyle::Status);
    EXPECT_EQ(bodies(rows), (std::vector<std::string>{"list them", "Here.", "Every entry.", "A note."}));
}

TEST(TranscriptLayout, WithoutUnicodeTheBoxesAreAscii)
{
    const std::vector<std::string> expected{
        "+- YOU --------------+", "| list them          |", "+--------------------+", "",
        "+- BEN AI -----------+", "| Here.              |", "| Every entry.       |", "| A note.            |",
        "+--------------------+"};
    EXPECT_EQ(texts(layout_transcript(one_exchange(), 22, false)), expected);
}

TEST(TranscriptLayout, ExactlyOneEmptyRowSeparatesEveryPairOfBoxes)
{
    const std::vector<TranscriptRow> rows = layout_transcript(numbered(3), 30, true);
    std::size_t boxes = 0;
    for (std::size_t index = 0; index < rows.size(); ++index)
    {
        if (rows[index].style == RowStyle::Gap)
        {
            ASSERT_GT(index, 0U);
            ASSERT_LT(index + 1, rows.size());
            EXPECT_NE(rows[index - 1].style, RowStyle::Gap) << "no two empty rows in a row";
            EXPECT_NE(rows[index + 1].style, RowStyle::Gap);
            EXPECT_TRUE(rows[index - 1].text.starts_with("╰")) << "an empty row only after a box";
            EXPECT_TRUE(rows[index + 1].text.starts_with("╭")) << "and before one";
        }
        boxes += rows[index].text.starts_with("╭") ? 1U : 0U;
    }
    EXPECT_EQ(boxes, 6U);
    EXPECT_NE(rows.front().style, RowStyle::Gap);
    EXPECT_TRUE(rows.back().text.starts_with("╰"));
}

// Long text, a long word and wide characters never touch a border, at any width from the smallest
// box up, and every box edge is exactly as wide as the shelf.
TEST(TranscriptLayout, TextWrapsInsideTheBoxWithABlankOnEachSideAtEveryWidth)
{
    Transcript transcript;
    transcript.resolve(
        transcript.submit("a long request with words and 日本語 in it, and-an-unbreakable-word-that-is-long"),
        AssistantReply{
            .text =
                "An explanation 日本語のテキスト that is long enough to need wrapping several times over.\n\nSecond.",
            .commands = {Suggestion{.command = CommandLine::create("df -h").value(), .description = "Free space."}},
            .notes = {"Note with é and 😀."}});
    for (const bool utf8 : {true, false})
    {
        for (std::size_t width = 12; width <= 100; ++width)
        {
            const std::vector<TranscriptRow> rows = layout_transcript(transcript, width, utf8);
            for (const TranscriptRow& row : rows)
            {
                if (row.style == RowStyle::Gap)
                {
                    EXPECT_TRUE(row.text.empty());
                    continue;
                }
                EXPECT_EQ(row.indent, 0U);
                EXPECT_EQ(ben::shell::text_width(row.text), width) << width << " " << row.text;
                if (row.style != RowStyle::Border)
                {
                    EXPECT_EQ(row.content_begin, utf8 ? 4U : 2U) << "a border, then a blank";
                    EXPECT_EQ(row.text.substr(row.content_begin - 1, 1), " ");
                    // After the text: padding, a blank, and the border; never the text itself.
                    const std::string_view after = std::string_view(row.text).substr(row.content_end);
                    EXPECT_TRUE(after.starts_with(' ')) << width << " " << row.text;
                    EXPECT_TRUE(after.ends_with(utf8 ? " │" : " |")) << width << " " << row.text;
                }
            }
        }
    }
}

// A terminal too narrow for a box still shows each message under its label, and nothing is wider
// than the shelf.
TEST(TranscriptLayout, WhereThereIsNoRoomForABoxALabelStandsAboveEachMessage)
{
    const Transcript transcript = one_exchange();
    EXPECT_EQ(
        texts(layout_transcript(transcript, 11, true)),
        (std::vector<std::string>{"YOU", "list them", "", "BEN AI", "Here.", "Every", "entry.", "A note."}));
    for (std::size_t width = 0; width < 12; ++width)
    {
        for (const TranscriptRow& row : layout_transcript(transcript, width, true))
        {
            EXPECT_LE(row.indent + ben::shell::text_width(row.text), width) << width << " " << row.text;
            EXPECT_EQ(row.text.find("│"), std::string::npos) << "no half a box";
        }
    }
    EXPECT_TRUE(layout_transcript(transcript, 0, true).empty());
}

// A reply with nothing to say is still a box, and so is a failure, with its hint.
TEST(TranscriptLayout, AnEmptyReplyAndAFailureAreBoxesToo)
{
    Transcript transcript;
    transcript.resolve(transcript.submit("a"), AssistantReply{});
    transcript.resolve(transcript.submit("b"), Failed{.message = "No reply.", .hint = "Try again."});
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 20, true);
    EXPECT_EQ(rows[5].text, "│                  │");
    EXPECT_EQ(rows[6].text, "╰──────────────────╯");
    EXPECT_EQ(bodies(rows), (std::vector<std::string>{"a", "", "b", "Error: No reply.", "Try again."}));
}

// D-72: a suggested command is placed on the Bash line; the shelf draws no entry for it, with or
// without a description, at any width.
TEST(TranscriptLayout, ASuggestedCommandIsNeverDrawnInTheShelf)
{
    Transcript transcript;
    const std::uint64_t id = transcript.submit("why did it fail");
    transcript.resolve(
        id, AssistantReply{
                .text = "Look at the log first.",
                .commands = {
                    Suggestion{.command = CommandLine::create("journalctl -xe").value(), .description = "The log."},
                    Suggestion{.command = CommandLine::create("systemctl status ben").value(), .description = ""}}});
    for (std::size_t width = 2; width <= 100; ++width)
    {
        for (const TranscriptRow& row : layout_transcript(transcript, width, true))
        {
            EXPECT_EQ(row.text.find("journalctl"), std::string::npos) << width << " " << row.text;
            EXPECT_EQ(row.text.find("systemctl"), std::string::npos) << width << " " << row.text;
            EXPECT_EQ(row.text.find("\xe2\x80\xba"), std::string::npos) << width << " " << row.text;
            EXPECT_NE(row.text.rfind("> ", 0), 0U) << width << " " << row.text;
        }
    }
    EXPECT_EQ(
        bodies(layout_transcript(transcript, 60, true)),
        (std::vector<std::string>{"why did it fail", "Look at the log first.", "The log."}));
}

TEST(TranscriptLayout, EveryOutcomeHasItsOwnRow)
{
    Transcript transcript;
    transcript.resolve(transcript.submit("a"), Failed{.message = "No reply in time."});
    transcript.resolve(transcript.submit("b"), Cancelled{});
    transcript.submit("c");
    EXPECT_EQ(
        bodies(layout_transcript(transcript, 60, true)),
        (std::vector<std::string>{"a", "Error: No reply in time.", "b", "Cancelled", "c", "Thinking, please wait..."}));
}

TEST(TranscriptLayout, AFailuresHintIsUnderItsMessage)
{
    Transcript transcript;
    transcript.resolve(transcript.submit("a"), Failed{.message = "No reply.", .hint = "Try again."});
    EXPECT_EQ(
        bodies(layout_transcript(transcript, 60, true)),
        (std::vector<std::string>{"a", "Error: No reply.", "Try again."}));
}

TEST(TranscriptLayout, WrapsByDisplayWidthBetweenWordsWhereItCan)
{
    using ben::shell::wrap_words;
    EXPECT_EQ(wrap_words("one two three", 7), (std::vector<std::string>{"one two", "three"}));
    EXPECT_EQ(wrap_words("abcdefgh ij", 3), (std::vector<std::string>{"abc", "def", "gh", "ij"}));
    EXPECT_EQ(wrap_words("first\n\nsecond", 20), (std::vector<std::string>{"first", "", "second"}));
    // Two columns each.
    EXPECT_EQ(ben::shell::text_width("日本"), 4U);
    EXPECT_EQ(wrap_words("日本語", 5), (std::vector<std::string>{"日本", "語"}));
    // A combining accent takes none and stays with its letter.
    EXPECT_EQ(ben::shell::text_width("é"), 1U);
    EXPECT_EQ(wrap_words("ééé", 2), (std::vector<std::string>{"éé", "é"}));
    EXPECT_EQ(wrap_words("日", 1), (std::vector<std::string>{"日"}));
}

TEST(TranscriptLayout, NoRowIsWiderThanTheShelfAtAnyWidth)
{
    Transcript transcript;
    const std::uint64_t id = transcript.submit("a long request with words and 日本語 in it, and-more");
    transcript.resolve(
        id, AssistantReply{
                .text = "An explanation that is long enough to need wrapping.",
                .commands = {Suggestion{
                    .command = CommandLine::create("find . -type f -size +100M -exec ls -lh {} +").value(),
                    .description = "Large files."}}});
    for (std::size_t width = 2; width <= 100; ++width)
    {
        for (const TranscriptRow& row : layout_transcript(transcript, width, true))
        {
            EXPECT_LE(row.indent + ben::shell::text_width(row.text), width) << width << " " << row.text;
        }
    }
}

TEST(TranscriptLayout, TextFromOutsideCannotControlTheTerminal)
{
    Transcript transcript;
    const std::uint64_t id = transcript.submit("a\x1b[2Jb\tc");
    transcript.resolve(id, AssistantReply{.text = "x\x1b]0;t\x07y\xe2\x80\xaez\rw\xff"});
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 60, true);
    EXPECT_EQ(bodies(rows), (std::vector<std::string>{"a[2Jb c", "x]0;tyzw�"}));
}

TEST(TranscriptScroll, FollowsTheNewestUntilScrolledBackAndThenHoldsItsPlace)
{
    Transcript transcript = numbered(10);
    std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
    TranscriptScroll scroll;
    EXPECT_EQ(scroll.first_row(rows, 5), rows.size() - 5);
    EXPECT_FALSE(scroll.newer_below(rows, 5));

    scroll.up(rows, 5, 30);
    EXPECT_FALSE(scroll.following());
    const std::uint64_t held = rows[scroll.first_row(rows, 5)].exchange;
    const std::size_t held_line = rows[scroll.first_row(rows, 5)].line;
    EXPECT_TRUE(scroll.newer_below(rows, 5));

    transcript.submit("another");
    rows = layout_transcript(transcript, 40, true);
    EXPECT_EQ(rows[scroll.first_row(rows, 5)].exchange, held) << "the view stays where it was";
    EXPECT_EQ(rows[scroll.first_row(rows, 5)].line, held_line);

    scroll.down(rows, 5, 100);
    EXPECT_TRUE(scroll.following());
    transcript.submit("one more");
    rows = layout_transcript(transcript, 40, true);
    EXPECT_FALSE(scroll.newer_below(rows, 5));
    EXPECT_EQ(bodies(rows).back(), "Thinking, please wait...");
    EXPECT_EQ(rows.back().style, RowStyle::Border);
}

TEST(TranscriptScroll, ARepliesFirstRowIsPinnedAtTheTopUntilTheUserScrolls)
{
    const Transcript transcript = numbered(10);
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
    TranscriptScroll scroll;
    scroll.show_from(rows, 4);
    EXPECT_EQ(scroll.first_row(rows, 5), 4U);
    EXPECT_TRUE(scroll.pinned());
    EXPECT_TRUE(scroll.newer_below(rows, 5));
    // A redraw keeps it.
    scroll.settle(rows, 5);
    EXPECT_EQ(scroll.first_row(rows, 5), 4U);
    // A key that moves the view unpins it.
    scroll.up(rows, 5, 1);
    EXPECT_FALSE(scroll.pinned());
    EXPECT_EQ(scroll.first_row(rows, 5), 3U);
    scroll.end();
    EXPECT_TRUE(scroll.following());
    EXPECT_FALSE(scroll.pinned());
}

// The first row of Ben's box in `exchange`.
std::size_t reply_top(const std::vector<TranscriptRow>& rows, std::uint64_t exchange)
{
    for (std::size_t index = 0; index < rows.size(); ++index)
    {
        if (rows[index].exchange == exchange && rows[index].by_ben)
        {
            return index;
        }
    }
    return rows.size();
}

// A new reply is shown with the rows above it filling the view, not with blank rows under it
// (the first real-API check of D-73). `numbered(n)` has eight rows per exchange, less the gap.
TEST(TranscriptScroll, ANewReplyIsAtTheBottomOfTheViewWithEarlierRowsAboveIt)
{
    const Transcript transcript = numbered(10);
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
    TranscriptScroll scroll;
    scroll.show_from(rows, reply_top(rows, 10));
    // Twelve rows: the newest reply and its request fit with room to spare, and the room is used.
    EXPECT_EQ(scroll.first_row(rows, 12), rows.size() - 12);
    EXPECT_FALSE(scroll.newer_below(rows, 12));
    scroll.settle(rows, 12);
    EXPECT_EQ(scroll.first_row(rows, 12), rows.size() - 12) << "a redraw does not move it";
    // The request of the newest exchange is in view, and so is the end of the one before it.
    EXPECT_EQ(rows[scroll.first_row(rows, 12)].exchange, 9U);
    // Earlier turns are above, a key away: the view stops being pinned.
    scroll.up(rows, 12, 1);
    EXPECT_FALSE(scroll.pinned());
    EXPECT_EQ(scroll.first_row(rows, 12), rows.size() - 13);
}

TEST(TranscriptScroll, AConversationThatFitsIsShownFromItsTopWithNothingBelow)
{
    for (const int count : {1, 2, 3})
    {
        SCOPED_TRACE(count);
        const Transcript transcript = numbered(count);
        const std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
        for (const std::size_t height : {rows.size(), rows.size() + 1, rows.size() + 20})
        {
            TranscriptScroll scroll;
            scroll.show_from(rows, reply_top(rows, static_cast<std::uint64_t>(count)));
            EXPECT_EQ(scroll.first_row(rows, height), 0U) << height;
            EXPECT_FALSE(scroll.newer_below(rows, height));
        }
        // One row short: the first row scrolls out, the reply stays whole.
        TranscriptScroll scroll;
        scroll.show_from(rows, reply_top(rows, static_cast<std::uint64_t>(count)));
        EXPECT_EQ(scroll.first_row(rows, rows.size() - 1), 1U);
    }
}

// A reply taller than the view is shown from its first row, which a short one is not.
TEST(TranscriptScroll, AReplyTallerThanTheViewStartsAtItsFirstRow)
{
    Transcript transcript = numbered(2);
    std::string long_text;
    for (int number = 0; number < 30; ++number)
    {
        long_text += "a line of the explanation\n";
    }
    const std::uint64_t id = transcript.submit("third");
    transcript.resolve(id, AssistantReply{.text = long_text + "last"});
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 60, true);
    TranscriptScroll scroll;
    scroll.show_from(rows, reply_top(rows, id));
    EXPECT_EQ(scroll.first_row(rows, 10), reply_top(rows, id));
    EXPECT_TRUE(scroll.newer_below(rows, 10));
    // Taller than the view by one row: still from the top, and the last row is below.
    const std::size_t reply_rows = rows.size() - reply_top(rows, id);
    EXPECT_EQ(scroll.first_row(rows, reply_rows - 1), reply_top(rows, id));
    EXPECT_EQ(scroll.first_row(rows, reply_rows), reply_top(rows, id)) << "exactly the reply";
    EXPECT_EQ(scroll.first_row(rows, reply_rows + 3), rows.size() - reply_rows - 3) << "room above it is used";
}

TEST(TranscriptScroll, SecondAndLaterRepliesEachEndTheView)
{
    Transcript transcript;
    TranscriptScroll scroll;
    for (std::uint64_t number = 1; number <= 6; ++number)
    {
        const std::uint64_t id = transcript.submit(std::format("question {}", number));
        transcript.resolve(id, AssistantReply{.text = std::format("answer {}", number)});
        // A request returns the view to the newest exchange, and the reply then pins it.
        scroll.end();
        const std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
        scroll.show_from(rows, reply_top(rows, id));
        const std::size_t first = scroll.first_row(rows, 12);
        EXPECT_EQ(first, rows.size() > 12 ? rows.size() - 12 : 0U) << number;
        EXPECT_EQ(rows.size() - first <= 12, true);
        // The newest reply is always whole and last.
        EXPECT_EQ(bodies(rows).back(), std::format("answer {}", number));
        EXPECT_FALSE(scroll.newer_below(rows, 12));
        // And so is its question, while there is room for it.
        if (rows.size() >= 7)
        {
            EXPECT_LE(first, rows.size() - 7) << number;
        }
    }
}

// What the user scrolled to stays put through redraws: only a new reply or request moves it.
TEST(TranscriptScroll, ManualScrollingIsKeptThroughRedraws)
{
    const Transcript transcript = numbered(10);
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
    TranscriptScroll scroll;
    scroll.show_from(rows, reply_top(rows, 10));
    scroll.up(rows, 12, 20);
    const std::size_t held = scroll.first_row(rows, 12);
    for (int redraw = 0; redraw < 3; ++redraw)
    {
        scroll.settle(rows, 12);
        EXPECT_EQ(scroll.first_row(rows, 12), held);
    }
    EXPECT_TRUE(scroll.newer_below(rows, 12));
    // A new question returns to the newest exchange.
    scroll.end();
    EXPECT_EQ(scroll.first_row(rows, 12), rows.size() - 12);
}

// The view is recalculated from the rows at each size: the reply stays whole and last where it fits,
// and starts at its first row where it no longer does.
TEST(TranscriptScroll, AResizeKeepsTheNewestReplyInViewWithoutBlankRows)
{
    Transcript transcript = numbered(3);
    const std::uint64_t id = transcript.submit("why");
    transcript.resolve(
        id, AssistantReply{.text = "This explanation is long enough that it takes more rows in a narrow terminal."});
    TranscriptScroll scroll;
    scroll.show_from(layout_transcript(transcript, 60, true), reply_top(layout_transcript(transcript, 60, true), id));
    for (const std::size_t width : {60U, 24U, 14U, 60U, 40U})
    {
        SCOPED_TRACE(width);
        const std::vector<TranscriptRow> rows = layout_transcript(transcript, width, true);
        for (const std::size_t height : {6U, 9U, 14U})
        {
            scroll.settle(rows, height);
            const std::size_t first = scroll.first_row(rows, height);
            const std::size_t top = reply_top(rows, id);
            EXPECT_EQ(first, std::min(top, rows.size() > height ? rows.size() - height : 0U)) << height;
            // Blank rows only where the whole transcript is shorter than the view.
            EXPECT_TRUE(rows.size() - first >= std::min(height, rows.size())) << height;
            EXPECT_LE(first, top);
        }
    }
}

// The shelf as drawn: the same position when it is opened again with F7, rows filled from the top
// and the newest reply ending the view.
TEST(ShelfRendering, TheNewestReplyEndsTheViewAndReopeningShowsTheSame)
{
    const Transcript transcript = numbered(5);
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 39, true);
    TranscriptScroll scroll;
    scroll.show_from(rows, reply_top(rows, 5));
    const ShelfAppearance appearance{.keys = "F7 closes"};
    const std::vector<std::string> first = render_shelf(transcript, scroll, appearance, 14, 40);
    ASSERT_EQ(first.size(), 14U);
    EXPECT_EQ(plain(first[13]), "╰" + rule("─", 37) + "╯");
    EXPECT_EQ(plain(first[12]), "│ reply 5" + std::string(29, ' ') + "│");
    EXPECT_EQ(plain(first[7]), "╭─ YOU " + rule("─", 31) + "╮") << "the request is above its reply";
    // The rows above are the end of the exchange before: no blank rows but the one between boxes.
    EXPECT_EQ(plain(first[2]), "");
    EXPECT_NE(plain(first[3]), "");
    EXPECT_NE(plain(first[4]), "");
    // Closing and opening the shelf again draws the same rows.
    EXPECT_EQ(render_shelf(transcript, scroll, appearance, 14, 40), first);
    // Taller than the transcript: from the top, the blank rows below.
    const std::vector<std::string> tall = render_shelf(transcript, scroll, appearance, 60, 40);
    EXPECT_EQ(plain(tall[2]), "╭─ YOU " + rule("─", 31) + "╮");
    EXPECT_EQ(plain(tall[2 + rows.size()]), "");
}

TEST(TranscriptScroll, AResizeKeepsThePinnedReplyAtTheTop)
{
    Transcript transcript;
    transcript.resolve(transcript.submit("first"), AssistantReply{.text = "old reply"});
    std::string long_text;
    for (int number = 0; number < 30; ++number)
    {
        long_text += "a line of the explanation\n";
    }
    const std::uint64_t id = transcript.submit("second");
    transcript.resolve(id, AssistantReply{.text = long_text + "last"});
    TranscriptScroll scroll;
    std::vector<TranscriptRow> rows = layout_transcript(transcript, 80, true);
    std::size_t first_reply = 0;
    for (std::size_t index = 0; index < rows.size(); ++index)
    {
        if (rows[index].exchange == id && bodies({rows[index]}).size() == 1 &&
            bodies({rows[index]})[0].starts_with("a line"))
        {
            first_reply = index;
            break;
        }
    }
    scroll.show_from(rows, first_reply);
    for (const std::size_t width : {80U, 30U, 80U})
    {
        rows = layout_transcript(transcript, width, true);
        scroll.settle(rows, 9);
        EXPECT_EQ(bodies({rows[scroll.first_row(rows, 9)]}).at(0).substr(0, 6), "a line") << width;
        EXPECT_EQ(rows[scroll.first_row(rows, 9)].exchange, id) << width;
    }
}

TEST(TranscriptScroll, HomeEndAndEitherEndOfTheTranscript)
{
    const Transcript transcript = numbered(10);
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
    TranscriptScroll scroll;
    scroll.home(rows, 5);
    EXPECT_EQ(scroll.first_row(rows, 5), 0U);
    scroll.up(rows, 5, 3);
    EXPECT_EQ(scroll.first_row(rows, 5), 0U);
    scroll.end();
    EXPECT_EQ(scroll.first_row(rows, 5), rows.size() - 5);
    // Everything fits: there is nothing to scroll to.
    scroll.up(rows, 100, 3);
    EXPECT_TRUE(scroll.following());
}

TEST(TranscriptScroll, KeepsTheSameExchangeThroughRewrappingAndRemoval)
{
    Transcript transcript(10);
    for (int number = 1; number <= 10; ++number)
    {
        transcript.resolve(
            transcript.submit(std::format("request {}", number)),
            AssistantReply{.text = "a reply long enough to wrap on a narrow terminal"});
    }
    std::vector<TranscriptRow> wide = layout_transcript(transcript, 80, true);
    TranscriptScroll scroll;
    scroll.up(wide, 4, 8);
    const std::uint64_t exchange = wide[scroll.first_row(wide, 4)].exchange;

    const std::vector<TranscriptRow> narrow = layout_transcript(transcript, 20, true);
    EXPECT_EQ(narrow[scroll.first_row(narrow, 4)].exchange, exchange);
    wide = layout_transcript(transcript, 80, true);
    EXPECT_EQ(wide[scroll.first_row(wide, 4)].exchange, exchange);

    // The anchored exchange is removed: the view goes to the oldest left.
    for (int number = 0; number < 9; ++number)
    {
        transcript.submit("newer");
    }
    wide = layout_transcript(transcript, 80, true);
    // The notice that earlier messages were removed, and the empty row after it, come first.
    EXPECT_EQ(wide[0].text, "Earlier messages were removed.");
    EXPECT_EQ(wide[scroll.first_row(wide, 4)].style, RowStyle::Gap);
    EXPECT_EQ(scroll.first_row(wide, 4), 1U);
}

TEST(TranscriptScroll, AResizeThatShowsTheNewestFollowsAgain)
{
    const Transcript transcript = numbered(4);
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
    TranscriptScroll scroll;
    scroll.up(rows, 3, 2);
    EXPECT_FALSE(scroll.following());
    scroll.settle(rows, 5);
    EXPECT_TRUE(scroll.following());
}

TEST(ShelfRendering, TheSeparatorIsAnUnbrokenRuleInTheColorOfTheFocus)
{
    using ben::shell::separator_row;
    const ben::shell::SeparatorColors colors{.bash = "38;5;244", .shelf = "38;5;179"};
    EXPECT_EQ(separator_row(4, true, ShelfFocus::Bash, colors), "\x1b[38;5;244m────\x1b[0m");
    EXPECT_EQ(separator_row(4, true, ShelfFocus::Shelf, colors), "\x1b[38;5;179m────\x1b[0m");
    EXPECT_EQ(separator_row(5, false, ShelfFocus::Shelf, {}), "-----");
    EXPECT_EQ(separator_row(0, true, ShelfFocus::Shelf, colors), "");
}

TEST(ShelfRendering, TheHeaderNamesTheFocusAndItsKeysCentred)
{
    using ben::shell::header_row;
    const ben::shell::SeparatorColors colors{.bash = "38;5;244", .shelf = "38;5;179"};
    EXPECT_EQ(
        header_row(45, true, ShelfFocus::Bash, "F7 focuses", false, colors),
        "   \x1b[38;5;244mBen AI Shelf · Bash active · F7 focuses\x1b[0m");
    const std::string shelf = header_row(80, true, ShelfFocus::Shelf, "Enter places · Esc Bash", true, colors);
    EXPECT_NE(
        shelf.find("\x1b[38;5;179mBen AI Shelf · Viewer active · Enter places · Esc Bash · ↓ newer messages"),
        std::string::npos)
        << shelf;
    // Without colour the words say it, and ASCII stays ASCII.
    EXPECT_EQ(
        header_row(43, false, ShelfFocus::Shelf, "F7 closes", false, {}), " Ben AI Shelf - Viewer active - F7 closes");
}

TEST(ShelfRendering, TheHeadersSayWhatEachKeyDoesAndWhichKeysCloseTheShelf)
{
    using ben::shell::header_row;
    const std::string_view bash = "F7 to browse conversation · Ctrl+] to ask AI";
    const std::string_view viewer = "Esc/F7/q to close shelf · ↑↓/PgUp/PgDn to scroll";
    const auto at = [](std::size_t width, ShelfFocus focus, std::string_view keys, std::string_view first, bool utf8,
                       bool newer = false, std::string_view state = {})
    {
        const std::string row = header_row(width, utf8, focus, keys, newer, {}, state, first);
        return row.substr(std::min(row.find_first_not_of(' '), row.size()));
    };
    EXPECT_EQ(
        at(100, ShelfFocus::Bash, bash, "F7 to browse", true),
        "Ben AI Shelf · Bash active · F7 to browse conversation · Ctrl+] to ask AI");
    EXPECT_EQ(
        at(100, ShelfFocus::Shelf, viewer, "Esc/F7/q to close", true),
        "Ben AI Shelf · Viewer active · Esc/F7/q to close shelf · ↑↓/PgUp/PgDn to scroll");
    // All three dismissal keys are in the viewer header, and nothing says that Esc or F7 "return" to Bash.
    EXPECT_NE(at(100, ShelfFocus::Shelf, viewer, "", true).find("Esc/F7/q to close shelf"), std::string::npos);
    // The state and the note stay: the keys at the end go first, then the short form, then the title.
    EXPECT_EQ(
        at(90, ShelfFocus::Bash, bash, "F7 to browse", true, true, "Conversation active"),
        "Ben AI Shelf · Bash active · Conversation active · F7 to browse conversation · ↓ newer");
    EXPECT_EQ(at(50, ShelfFocus::Bash, bash, "F7 to browse", true), "Ben AI Shelf · Bash active · F7 to browse");
    EXPECT_EQ(at(45, ShelfFocus::Bash, bash, "F7 to browse", true), "Ben AI Shelf · Bash active · F7 to browse");
    EXPECT_EQ(at(38, ShelfFocus::Bash, bash, "F7 to browse", true), "Bash active · F7 to browse");
    EXPECT_EQ(at(30, ShelfFocus::Bash, bash, "F7 to browse", true), "Bash active · F7 to browse");
    // Narrower than that, the rest is cut rather than wrapped.
    EXPECT_EQ(at(30, ShelfFocus::Shelf, viewer, "Esc/F7/q to close", true), "Viewer active · Esc/F7/q to c…");
    EXPECT_EQ(at(34, ShelfFocus::Shelf, viewer, "Esc/F7/q to close", true), "Viewer active · Esc/F7/q to close");
    // ASCII fallback: the words are the same, the separators and arrows are not.
    EXPECT_EQ(
        at(100, ShelfFocus::Shelf, "Esc/F7/q to close shelf - Up/Down/PgUp/PgDn to scroll", "", false),
        "Ben AI Shelf - Viewer active - Esc/F7/q to close shelf - Up/Down/PgUp/PgDn to scroll");
    EXPECT_EQ(at(34, ShelfFocus::Shelf, viewer, "Esc/F7/q to close", false), "Viewer active - Esc/F7/q to close");
    // One row at every width.
    for (std::size_t width = 0; width <= 120; ++width)
    {
        for (const bool utf8 : {false, true})
        {
            const std::string row = header_row(
                width, utf8, ShelfFocus::Shelf, viewer, true, {}, "Conversation active", "Esc/F7/q to close");
            EXPECT_LE(ben::shell::text_width(row), width) << width;
            EXPECT_EQ(row.find('\n'), std::string::npos);
        }
    }
}

TEST(ShelfRendering, ANarrowHeaderIsAbbreviatedAndNeverOverflows)
{
    using ben::shell::header_row;
    const std::string_view keys = "Enter places · Esc Bash · q/F7 close · Tab next";
    const auto at = [keys](std::size_t width, bool newer)
    {
        const std::string row = header_row(width, true, ShelfFocus::Shelf, keys, newer, {});
        return row.substr(std::min(row.find_first_not_of(' '), row.size()));
    };
    EXPECT_EQ(at(80, false), "Ben AI Shelf · Viewer active · Enter places · Esc Bash · q/F7 close · Tab next");
    // The note is shortened first, then keys are left out from the end.
    EXPECT_EQ(at(80, true), "Ben AI Shelf · Viewer active · Enter places · Esc Bash · q/F7 close · ↓ newer");
    EXPECT_EQ(at(60, false), "Ben AI Shelf · Viewer active · Enter places · Esc Bash");
    // Then the title, and then the rest is cut, keeping the note.
    EXPECT_EQ(at(30, false), "Viewer active · Enter places");
    EXPECT_EQ(at(30, true), "Viewer active · Ent… · ↓ newer");
    EXPECT_EQ(at(8, false), "Viewer …");
    for (std::size_t width = 0; width <= 100; ++width)
    {
        for (const bool newer : {false, true})
        {
            for (const bool utf8 : {false, true})
            {
                EXPECT_LE(ben::shell::text_width(header_row(width, utf8, ShelfFocus::Shelf, keys, newer, {})), width)
                    << width;
            }
        }
    }
}

TEST(ShelfRendering, ShowsTheSeparatorTheHeaderAndTheNewestRowsThatFit)
{
    const Transcript transcript = numbered(10);
    TranscriptScroll scroll;
    const ShelfAppearance appearance{.keys = "F7 closes"};
    std::vector<std::string> shelf = render_shelf(transcript, scroll, appearance, 7, 40);
    ASSERT_EQ(shelf.size(), 7U);
    EXPECT_EQ(ben::shell::text_width(shelf[0]), 40U);
    EXPECT_EQ(shelf[0].find("Ben AI Shelf"), std::string::npos);
    EXPECT_NE(shelf[1].find("Ben AI Shelf"), std::string::npos);
    // The newest five rows: the end of the request's box, the empty row, and the reply's box.
    EXPECT_EQ(plain(shelf[2]), "╰" + rule("─", 37) + "╯");
    EXPECT_EQ(plain(shelf[3]), "");
    EXPECT_EQ(plain(shelf[4]), "╭─ BEN AI " + rule("─", 28) + "╮");
    EXPECT_EQ(plain(shelf[5]), "│ reply 10" + std::string(28, ' ') + "│");
    EXPECT_EQ(plain(shelf[6]), "╰" + rule("─", 37) + "╯");
    // The borders are dim and the message is in the terminal's own colour.
    EXPECT_EQ(shelf[5], "\x1b[2m│ \x1b[0mreply 10\x1b[2m" + std::string(27, ' ') + " │\x1b[0m");

    // A short transcript starts below the header, the rest blank.
    const Transcript one = numbered(1);
    TranscriptScroll fresh;
    shelf = render_shelf(one, fresh, appearance, 12, 40);
    ASSERT_EQ(shelf.size(), 12U);
    EXPECT_EQ(plain(shelf[2]), "╭─ YOU " + rule("─", 31) + "╮");
    EXPECT_EQ(plain(shelf[3]), "│ request 1" + std::string(27, ' ') + "│");
    EXPECT_EQ(plain(shelf[9]), "");
}

// What `command` writes to its standard output, or nothing if it cannot be run.
std::string output_of(const std::string& command)
{
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> pipe(::popen(command.c_str(), "r"), &::pclose);
    std::string output;
    if (pipe)
    {
        char buffer[512];
        while (std::fgets(buffer, sizeof buffer, pipe.get()) != nullptr)
        {
            output += buffer;
        }
    }
    return output;
}

// The rows a real terminal of `columns` shows for the shelf, drawn there by `tmux` on a server
// of its own with no configuration.
std::vector<std::string> shown_by_tmux(const std::vector<std::string>& shelf, std::size_t columns)
{
    const std::filesystem::path file =
        std::filesystem::temp_directory_path() / std::format("ben-shelf-{}-{}", ::getpid(), columns);
    {
        std::ofstream out(file);
        for (std::size_t row = 0; row < shelf.size(); ++row)
        {
            out << std::format("\x1b[{};1H", row + 1) << shelf[row];
        }
    }
    const std::string tmux = std::format("LC_ALL=C.UTF-8 tmux -u -L ben-shelf-{} -f /dev/null", ::getpid());
    const std::string started =
        std::format("{} new-session -d -x {} -y {} 'cat {}; sleep 10'", tmux, columns, shelf.size(), file.string());
    static_cast<void>(std::system(started.c_str()));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    std::string captured = output_of(tmux + " capture-pane -p");
    static_cast<void>(std::system((tmux + " kill-server").c_str()));
    std::filesystem::remove(file);
    std::vector<std::string> rows;
    for (std::size_t end = captured.find('\n'); end != std::string::npos; end = captured.find('\n'))
    {
        rows.push_back(captured.substr(0, end));
        captured.erase(0, end + 1);
    }
    return rows;
}

// SHF-6, SHF-8: in a real terminal, each message is a box at each width, both sides left-aligned,
// with wide characters wrapped inside the borders and the turns kept apart.
TEST(TranscriptInTmux, TheConversationIsInBoxesAtEachWidth)
{
    if (std::system("command -v tmux > /dev/null 2>&1") != 0)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    Transcript transcript;
    const std::uint64_t first = transcript.submit("writing fails");
    transcript.resolve(
        first, AssistantReply{
                   .text = "The disk 磁盘 may be full.",
                   .commands = {Suggestion{.command = *CommandLine::create("df -h"), .description = "Free space"}}});
    const std::uint64_t second = transcript.submit("ディスク is full");
    transcript.resolve(second, Cancelled{});
    transcript.set_conversation(ConversationState::Active);

    for (const std::size_t columns : {80U, 50U})
    {
        SCOPED_TRACE(columns);
        // The last column is left free, so the last character never waits to wrap.
        const std::size_t width = columns - 1;
        const auto edge = [width](std::string_view left, std::string_view label, std::string_view right)
        {
            const std::string start = std::string(left) + (label.empty() ? "" : "─ " + std::string(label) + " ");
            return start + rule("─", width - ben::shell::text_width(start) - 1) + std::string(right);
        };
        const auto line = [width](std::string_view text)
        {
            return "│ " + std::string(text) + std::string(width - 4 - ben::shell::text_width(text), ' ') + " │";
        };
        TranscriptScroll scroll;
        const std::vector<std::string> shelf = render_shelf(transcript, scroll, ShelfAppearance{}, 18, columns);
        const std::vector<std::string> rows = shown_by_tmux(shelf, columns);
        ASSERT_EQ(rows.size(), 18U);
        EXPECT_NE(rows[1].find("Conversation active"), std::string::npos) << rows[1];
        const std::vector<std::string> expected{
            edge("╭", "YOU", "╮"), line("writing fails"), edge("╰", "", "╯"), "", edge("╭", "BEN AI", "╮"),
            line("The disk 磁盘 may be full."), line("Free space"), edge("╰", "", "╯"), "", edge("╭", "YOU", "╮"),
            // Four wide characters and eight narrow ones: sixteen columns.
            line("ディスク is full"), edge("╰", "", "╯"), "", edge("╭", "BEN AI", "╮"), line("Cancelled"),
            edge("╰", "", "╯")};
        EXPECT_EQ(std::vector<std::string>(rows.begin() + 2, rows.end()), expected);
    }
}

// A long reply wraps inside its box in a narrow terminal, and no row of any size is wider than the
// terminal, so nothing wraps or scrolls the screen by itself.
TEST(TranscriptInTmux, ALongReplyWrapsInsideItsBoxAndNeverOverflowsASmallTerminal)
{
    if (std::system("command -v tmux > /dev/null 2>&1") != 0)
    {
        GTEST_SKIP() << "tmux is needed as the test's terminal";
    }
    Transcript transcript;
    transcript.resolve(
        transcript.submit("why"),
        AssistantReply{
            .text = "Check the free space on every mounted disk 磁盘 before anything else, then the inodes."});
    for (const std::size_t columns : {30U, 14U})
    {
        SCOPED_TRACE(columns);
        TranscriptScroll scroll;
        const std::vector<std::string> shelf = render_shelf(transcript, scroll, ShelfAppearance{}, 40, columns);
        const std::vector<std::string> rows = shown_by_tmux(shelf, columns);
        ASSERT_EQ(rows.size(), 40U);
        std::size_t boxes = 0;
        // Below the separator, which has the last column too, and the header.
        for (const std::string& row : std::vector<std::string>(rows.begin() + 2, rows.end()))
        {
            EXPECT_LE(ben::shell::text_width(row), columns - 1) << row;
            if (row.starts_with("│"))
            {
                EXPECT_TRUE(row.ends_with("│")) << row;
                EXPECT_EQ(ben::shell::text_width(row), columns - 1) << row;
            }
            boxes += row.starts_with("╭") ? 1U : 0U;
        }
        EXPECT_EQ(boxes, 2U);
    }
}

// The context preview of the Send step (S6d, D-75)

TEST(ContextPreview, IsABoxAfterTheExchangesHoldingTheTextAsItIsAndNeverEntersTheTranscript)
{
    const Transcript transcript = one_exchange();
    const std::string text = "[1] $ make\n      cc: error:   unknown option\n\n[2] $ ls  -l\n";
    const std::vector<TranscriptRow> without = layout_transcript(transcript, 60, true);
    const std::vector<TranscriptRow> with = layout_transcript(transcript, 60, true, text);
    ASSERT_GT(with.size(), without.size());
    // What was there is unchanged, and the box follows after a gap.
    EXPECT_TRUE(
        std::equal(
            without.begin(), without.end(), with.begin(),
            [](const auto& a, const auto& b)
            {
                return a.text == b.text;
            }));
    EXPECT_EQ(with[without.size()].style, RowStyle::Gap);
    EXPECT_NE(with[without.size() + 1].text.find("CONTEXT TO SEND"), std::string::npos);
    // The text keeps its blanks and its empty line: it is read as it will be sent.
    std::string drawn;
    for (std::size_t index = without.size(); index < with.size(); ++index)
    {
        ASSERT_EQ(
            with[index].exchange, index == without.size() ? with[index].exchange : ben::shell::kContextPreviewExchange);
        if (with[index].content_end > with[index].content_begin || with[index].content_begin > 0)
        {
            drawn +=
                with[index].text.substr(with[index].content_begin, with[index].content_end - with[index].content_begin);
            drawn += '\n';
        }
    }
    EXPECT_NE(drawn.find("cc: error:   unknown option"), std::string::npos) << drawn;
    EXPECT_NE(drawn.find("[2] $ ls  -l"), std::string::npos);
    // None of it is in the transcript, which the layout only read.
    EXPECT_EQ(transcript.exchanges().size(), 1U);
}

TEST(ContextPreview, IsDrawnCompleteOnEveryWidthAndWithoutABoxWhereThereIsNoRoom)
{
    const std::string text = "0123456789abcdefghij0123456789abcdefghij 0123456789 end-of-it";
    for (const std::size_t width : {5U, 8U, 11U, 12U, 20U, 33U, 80U})
    {
        for (const bool utf8 : {true, false})
        {
            std::string joined;
            for (const TranscriptRow& row : layout_transcript(Transcript{}, width, utf8, text))
            {
                if (row.exchange != ben::shell::kContextPreviewExchange || row.style != RowStyle::Request)
                {
                    continue;
                }
                joined += row.content_begin > 0
                              ? row.text.substr(row.content_begin, row.content_end - row.content_begin)
                              : row.text;
                // A box never ends a word with a blank of its own.
            }
            std::string squeezed;
            std::ranges::copy_if(
                joined, std::back_inserter(squeezed),
                [](char byte)
                {
                    return byte != ' ';
                });
            std::string expected;
            std::ranges::copy_if(
                text, std::back_inserter(expected),
                [](char byte)
                {
                    return byte != ' ';
                });
            EXPECT_EQ(squeezed, expected) << "width " << width;
        }
    }
}

TEST(ContextPreview, ShowsOnTheShelfAndIsGoneWithoutIt)
{
    const Transcript transcript = one_exchange();
    TranscriptScroll scroll;
    ShelfAppearance appearance;
    const std::vector<std::string> with =
        render_shelf(transcript, scroll, appearance, 30, 60, "SECRET-LOOKING-PREVIEW");
    const std::vector<std::string> without = render_shelf(transcript, scroll, appearance, 30, 60);
    const auto shows = [](const std::vector<std::string>& lines, std::string_view text)
    {
        return std::ranges::any_of(
            lines,
            [text](const std::string& line)
            {
                return line.contains(text);
            });
    };
    EXPECT_TRUE(shows(with, "CONTEXT TO SEND"));
    EXPECT_TRUE(shows(with, "SECRET-LOOKING-PREVIEW"));
    EXPECT_FALSE(shows(without, "CONTEXT TO SEND"));
    EXPECT_FALSE(shows(without, "SECRET-LOOKING-PREVIEW"));
}

} // namespace
