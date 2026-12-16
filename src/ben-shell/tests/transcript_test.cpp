// TEST-61: the AI shelf's transcript and how it is drawn.

#include "transcript.hpp"
#include "transcript_view.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <format>
#include <string>
#include <variant>
#include <vector>

namespace
{

using ben::shell::AssistantReply;
using ben::shell::Cancelled;
using ben::shell::CommandLine;
using ben::shell::CommandRef;
using ben::shell::CommandSelection;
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

// `count` requests, each answered with one line: two rows each.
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

// A drawn row without its SGR sequences.
std::string plain(const std::string& row)
{
    std::string result;
    for (std::size_t index = 0; index < row.size(); ++index)
    {
        if (row[index] == '\x1b')
        {
            index = row.find('m', index);
            continue;
        }
        result += row[index];
    }
    return result;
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

TEST(TranscriptLayout, RequestsAreOnTheRightAndRepliesOnTheLeft)
{
    Transcript transcript;
    const std::uint64_t id = transcript.submit("list them");
    transcript.resolve(
        id,
        AssistantReply{
            .text = "Here.",
            .commands = {Suggestion{.command = CommandLine::create("ls -la").value(), .description = "Every entry."}}});
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
    ASSERT_EQ(rows.size(), 4U);
    EXPECT_EQ(rows[0].indent + ben::shell::text_width(rows[0].text), 40U);
    EXPECT_EQ(rows[1].indent, 1U);
    EXPECT_EQ(rows[2].text, "› ls -la");
    EXPECT_EQ(rows[2].style, RowStyle::Command);
    EXPECT_EQ(rows[3].text, "Every entry.");
    EXPECT_EQ(rows[3].indent, 3U);
    EXPECT_EQ(layout_transcript(transcript, 40, false)[2].text, "> ls -la");
}

TEST(TranscriptLayout, EveryOutcomeHasItsOwnRow)
{
    Transcript transcript;
    transcript.resolve(transcript.submit("a"), Failed{.message = "No reply in time."});
    transcript.resolve(transcript.submit("b"), Cancelled{});
    transcript.submit("c");
    EXPECT_EQ(
        texts(layout_transcript(transcript, 60, true)),
        (std::vector<std::string>{"a", "Error: No reply in time.", "b", "Cancelled", "c", "Thinking, please wait..."}));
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
    // A command keeps its spaces.
    EXPECT_EQ(ben::shell::wrap_characters("echo  'a  b'", 6), (std::vector<std::string>{"echo  ", "'a  b'"}));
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
    EXPECT_EQ(texts(rows), (std::vector<std::string>{"a[2Jb c", "x]0;tyzw�"}));
}

TEST(TranscriptScroll, FollowsTheNewestUntilScrolledBackAndThenHoldsItsPlace)
{
    Transcript transcript = numbered(10);
    std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
    TranscriptScroll scroll;
    EXPECT_EQ(scroll.first_row(rows, 5), 15U);
    EXPECT_FALSE(scroll.newer_below(rows, 5));

    scroll.up(rows, 5, 4);
    EXPECT_FALSE(scroll.following());
    EXPECT_EQ(rows[scroll.first_row(rows, 5)].text, "reply 6");
    EXPECT_TRUE(scroll.newer_below(rows, 5));

    transcript.submit("another");
    rows = layout_transcript(transcript, 40, true);
    EXPECT_EQ(rows[scroll.first_row(rows, 5)].text, "reply 6") << "the view stays where it was";

    scroll.down(rows, 5, 100);
    EXPECT_TRUE(scroll.following());
    transcript.submit("one more");
    rows = layout_transcript(transcript, 40, true);
    EXPECT_FALSE(scroll.newer_below(rows, 5));
    EXPECT_EQ(rows.back().text, "Thinking, please wait...");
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
    EXPECT_EQ(scroll.first_row(rows, 5), 15U);
    // Everything fits: there is nothing to scroll to.
    scroll.up(rows, 30, 3);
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
    EXPECT_EQ(scroll.first_row(wide, 4), 0U);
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

TEST(ShelfRendering, TheSeparatorNamesTheFocusAndItsKeysInItsColor)
{
    using ben::shell::separator_row;
    const ben::shell::SeparatorColors colors{.bash = "38;5;244", .shelf = "38;5;179"};
    const std::string bash = separator_row(60, true, ShelfFocus::Bash, "F7 closes", false, colors);
    EXPECT_TRUE(bash.starts_with("\x1b[38;5;244m── Ben AI shelf · Bash focus · F7 closes ")) << bash;
    EXPECT_EQ(ben::shell::text_width(plain(bash)), 60U);
    const std::string shelf = separator_row(60, true, ShelfFocus::Shelf, "F7 closes", true, colors);
    EXPECT_TRUE(shelf.starts_with("\x1b[38;5;179m")) << shelf;
    EXPECT_NE(shelf.find("Shelf focus"), std::string::npos);
    EXPECT_NE(shelf.find("↓ newer messages"), std::string::npos);
    EXPECT_EQ(ben::shell::text_width(plain(shelf)), 60U);
    // Without colour the words say it, and ASCII stays ASCII.
    EXPECT_EQ(
        separator_row(50, false, ShelfFocus::Shelf, "F7 closes", false, {}),
        "-- Ben AI shelf - Shelf focus - F7 closes --------");
}

TEST(ShelfRendering, ANarrowSeparatorKeepsTheNewerNoteAndNeverOverflows)
{
    using ben::shell::separator_row;
    EXPECT_NE(
        separator_row(30, true, ShelfFocus::Bash, "F7 closes", true, {}).find("newer messages"), std::string::npos);
    for (std::size_t width = 0; width <= 80; ++width)
    {
        for (const bool newer : {false, true})
        {
            EXPECT_EQ(
                ben::shell::text_width(separator_row(width, true, ShelfFocus::Bash, "F7 closes", newer, {})), width);
        }
    }
}

TEST(ShelfRendering, ShowsTheSeparatorAndTheNewestRowsThatFit)
{
    const Transcript transcript = numbered(10);
    TranscriptScroll scroll;
    const ShelfAppearance appearance{.keys = "F7 closes"};
    std::vector<std::string> shelf = render_shelf(transcript, scroll, appearance, 6, 40);
    ASSERT_EQ(shelf.size(), 6U);
    EXPECT_NE(shelf[0].find("Ben AI shelf"), std::string::npos);
    EXPECT_EQ(shelf[5], " reply 10");
    EXPECT_EQ(shelf[4], std::string(29, ' ') + "request 10");

    // A short transcript starts below the separator, the rest blank.
    const Transcript one = numbered(1);
    TranscriptScroll fresh;
    shelf = render_shelf(one, fresh, appearance, 6, 40);
    ASSERT_EQ(shelf.size(), 6U);
    EXPECT_EQ(shelf[2], " reply 1");
    EXPECT_EQ(shelf[3], "");
}

// Three exchanges with commands, among rows of text: ids 1 (two commands), 8 and 9.
Transcript with_commands()
{
    const auto suggestion = [](std::string_view command)
    {
        return Suggestion{.command = CommandLine::create(command).value(), .description = "what it does"};
    };
    Transcript transcript;
    transcript.resolve(transcript.submit("first"), AssistantReply{.commands = {suggestion("one"), suggestion("two")}});
    for (int number = 0; number < 6; ++number)
    {
        transcript.resolve(transcript.submit("filler"), AssistantReply{.text = "text"});
    }
    transcript.resolve(transcript.submit("second"), AssistantReply{.commands = {suggestion("three")}});
    transcript.resolve(transcript.submit("third"), AssistantReply{.commands = {suggestion("four")}});
    return transcript;
}

constexpr std::size_t kView = 8;

TEST(CommandSelection, StartsAtTheFirstCommandOfTheNewestExchangeInView)
{
    const std::vector<TranscriptRow> rows = layout_transcript(with_commands(), 40, true);
    TranscriptScroll scroll;
    CommandSelection selection;
    selection.show(rows, scroll, kView);
    EXPECT_EQ(selection.selected(), (CommandRef{.exchange = 9, .index = 0}));
    // Kept while it is in view, and nothing where no command is.
    scroll.home(rows, kView);
    selection.show(rows, scroll, kView);
    EXPECT_EQ(selection.selected(), (CommandRef{.exchange = 1, .index = 0}));
    CommandSelection none;
    none.show(layout_transcript(numbered(3), 40, true), scroll, kView);
    EXPECT_EQ(none.selected(), std::nullopt);
}

TEST(CommandSelection, TabGoesRoundTheCommandsAndScrollsToEach)
{
    const std::vector<TranscriptRow> rows = layout_transcript(with_commands(), 40, true);
    TranscriptScroll scroll;
    CommandSelection selection;
    selection.show(rows, scroll, kView);
    const std::vector<CommandRef> forward = {
        {.exchange = 1, .index = 0},
        {.exchange = 1, .index = 1},
        {.exchange = 8, .index = 0},
        {.exchange = 9, .index = 0}};
    for (const CommandRef& expected : forward)
    {
        selection.step(rows, scroll, kView, true);
        EXPECT_EQ(selection.selected(), expected);
        EXPECT_TRUE(selection.visible(rows, scroll, kView));
    }
    selection.step(rows, scroll, kView, false);
    EXPECT_EQ(selection.selected(), (CommandRef{.exchange = 8, .index = 0}));
    EXPECT_TRUE(selection.visible(rows, scroll, kView));
}

TEST(CommandSelection, ScrollingNeverLeavesASelectionOutOfView)
{
    const std::vector<TranscriptRow> rows = layout_transcript(with_commands(), 40, true);
    TranscriptScroll scroll;
    CommandSelection selection;
    selection.show(rows, scroll, kView);
    for (std::size_t step = 0; step < 2 * rows.size(); ++step)
    {
        const bool down = step >= rows.size();
        if (down)
        {
            scroll.down(rows, kView, 1);
        }
        else
        {
            scroll.up(rows, kView, 1);
        }
        selection.follow(rows, scroll, kView, down);
        if (selection.selected())
        {
            EXPECT_TRUE(selection.visible(rows, scroll, kView)) << "step " << step;
        }
    }
    EXPECT_TRUE(selection.selected().has_value());
}

TEST(CommandSelection, IsHighlightedOnlyWhileTheShelfHasFocus)
{
    Transcript transcript = with_commands();
    TranscriptScroll scroll;
    ShelfAppearance appearance{.selected = CommandRef{.exchange = 9, .index = 0}};
    const auto highlighted = [&]
    {
        std::size_t count = 0;
        for (const std::string& row : render_shelf(transcript, scroll, appearance, 9, 40))
        {
            count += row.find("\x1b[1;7m") != std::string::npos ? 1 : 0;
        }
        return count;
    };
    EXPECT_EQ(highlighted(), 0U);
    appearance.focus = ShelfFocus::Shelf;
    EXPECT_EQ(highlighted(), 1U);
}

} // namespace
