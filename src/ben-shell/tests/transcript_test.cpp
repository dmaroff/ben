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
using ben::shell::CommandRef;
using ben::shell::CommandSelection;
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

TEST(TranscriptLayout, AFailuresHintIsUnderItsMessage)
{
    Transcript transcript;
    transcript.resolve(transcript.submit("a"), Failed{.message = "No reply.", .hint = "Try again."});
    EXPECT_EQ(
        texts(layout_transcript(transcript, 60, true)),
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

TEST(TranscriptScroll, ShowingAReplyFromItsStartIsNotTheUsersScrolling)
{
    const Transcript transcript = numbered(10);
    const std::vector<TranscriptRow> rows = layout_transcript(transcript, 40, true);
    TranscriptScroll scroll;
    scroll.show_from(rows, 5, 4);
    EXPECT_EQ(scroll.first_row(rows, 5), 4U);
    EXPECT_TRUE(scroll.follows_latest());
    EXPECT_TRUE(scroll.newer_below(rows, 5));
    // A key that moves the view is.
    scroll.up(rows, 5, 1);
    EXPECT_FALSE(scroll.follows_latest());
    scroll.end();
    EXPECT_TRUE(scroll.follows_latest());
    // Where the newest rows include the row asked for, the view follows them.
    scroll.show_from(rows, 5, 18);
    EXPECT_TRUE(scroll.following());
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
        "   \x1b[38;5;244mBen AI shelf · Bash focus · F7 focuses\x1b[0m");
    const std::string shelf = header_row(80, true, ShelfFocus::Shelf, "Enter places · Esc Bash", true, colors);
    EXPECT_NE(
        shelf.find("\x1b[38;5;179mBen AI shelf · Shelf focus · Enter places · Esc Bash · ↓ newer messages"),
        std::string::npos)
        << shelf;
    // Without colour the words say it, and ASCII stays ASCII.
    EXPECT_EQ(
        header_row(41, false, ShelfFocus::Shelf, "F7 closes", false, {}), " Ben AI shelf - Shelf focus - F7 closes");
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
    EXPECT_EQ(at(80, false), "Ben AI shelf · Shelf focus · Enter places · Esc Bash · q/F7 close · Tab next");
    // The note is shortened first, then keys are left out from the end.
    EXPECT_EQ(at(80, true), "Ben AI shelf · Shelf focus · Enter places · Esc Bash · q/F7 close · ↓ newer");
    EXPECT_EQ(at(60, false), "Ben AI shelf · Shelf focus · Enter places · Esc Bash");
    // Then the title, and then the rest is cut, keeping the note.
    EXPECT_EQ(at(30, false), "Shelf focus · Enter places");
    EXPECT_EQ(at(30, true), "Shelf focus · Enter… · ↓ newer");
    EXPECT_EQ(at(8, false), "Shelf f…");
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
    EXPECT_EQ(shelf[0].find("Ben AI shelf"), std::string::npos);
    EXPECT_NE(shelf[1].find("Ben AI shelf"), std::string::npos);
    EXPECT_EQ(shelf[6], " reply 10");
    EXPECT_EQ(shelf[5], std::string(29, ' ') + "request 10");

    // A short transcript starts below the header, the rest blank.
    const Transcript one = numbered(1);
    TranscriptScroll fresh;
    shelf = render_shelf(one, fresh, appearance, 7, 40);
    ASSERT_EQ(shelf.size(), 7U);
    EXPECT_EQ(shelf[3], " reply 1");
    EXPECT_EQ(shelf[4], "");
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
        for (const std::string& row : render_shelf(transcript, scroll, appearance, 10, 40))
        {
            count += row.find("\x1b[1;7m") != std::string::npos ? 1 : 0;
        }
        return count;
    };
    EXPECT_EQ(highlighted(), 0U);
    appearance.focus = ShelfFocus::Shelf;
    EXPECT_EQ(highlighted(), 1U);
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

// SHF-6, SHF-8: in a real terminal, requests keep to the right and replies to the left at each
// width, with wide characters, a proposed step and `End conversation`.
TEST(TranscriptInTmux, TheConversationIsAlignedAtEachWidth)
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
        TranscriptScroll scroll;
        const std::vector<std::string> shelf = render_shelf(transcript, scroll, ShelfAppearance{}, 11, columns);
        const std::vector<std::string> rows = shown_by_tmux(shelf, columns);
        ASSERT_EQ(rows.size(), 11U);
        EXPECT_NE(rows[1].find("Conversation active"), std::string::npos) << rows[1];
        // The last column is left free, and each request ends just before it.
        EXPECT_EQ(rows[2], std::string(columns - 1 - 13, ' ') + "writing fails");
        EXPECT_EQ(rows[3], " The disk 磁盘 may be full.");
        EXPECT_EQ(rows[4], " › df -h");
        EXPECT_EQ(rows[5], "   Free space");
        // Four wide characters and eight narrow ones: sixteen columns.
        EXPECT_EQ(rows[6], std::string(columns - 1 - 16, ' ') + "ディスク is full");
        EXPECT_EQ(rows[7], " Cancelled");
        EXPECT_EQ(rows[8], " [ End conversation ]");
    }
}

} // namespace
