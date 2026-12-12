#include "chat_preview.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ben::shell
{

namespace chat_action
{

void PrintTo(const Stay&, std::ostream* stream)
{
    *stream << "Stay";
}

void PrintTo(const Close& close, std::ostream* stream)
{
    *stream << "Close(consumed=" << close.consumed << ")";
}

} // namespace chat_action

// Reads `ChatPreview`'s private state, as the component's tests need.
struct ChatPreviewTestAccess
{
    using Focus = ChatPreview::Focus;

    static const std::vector<std::string>& messages(const ChatPreview& chat)
    {
        return chat.messages_;
    }

    static Focus focus(const ChatPreview& chat)
    {
        return chat.focus_;
    }

    static std::size_t highlighted(const ChatPreview& chat)
    {
        return chat.highlighted_;
    }

    static const std::string& draft(const ChatPreview& chat)
    {
        return chat.input_;
    }

    // The cursor's byte offset in the draft.
    static std::size_t cursor(const ChatPreview& chat)
    {
        return chat.cursor_;
    }

    static std::optional<std::size_t> page_top(const ChatPreview& chat)
    {
        return chat.page_top_;
    }

    static std::size_t command_top(const ChatPreview& chat)
    {
        return chat.command_top_;
    }

    // The first line in view, and how many lines there are.
    static std::size_t view_first(const ChatPreview& chat)
    {
        return chat.conversation_view_.first;
    }

    static std::size_t view_total(const ChatPreview& chat)
    {
        return chat.conversation_view_.total;
    }

    static std::string_view hints(const ChatPreview& chat)
    {
        return chat.hints();
    }

    static std::vector<std::string> command_lines(const ChatPreview& chat, std::size_t cols)
    {
        return chat.command_lines(cols);
    }

    // Each choice's command, or nothing for one that cannot be placed.
    static std::vector<std::optional<std::string>> commands(const ChatPreview& chat)
    {
        std::vector<std::optional<std::string>> commands;
        for (const ChatPreview::Choice& choice : chat.choices_)
        {
            commands.push_back(choice.command ? std::optional{choice.command->text()} : std::nullopt);
        }
        return commands;
    }
};

} // namespace ben::shell

namespace
{

using ben::shell::ChatAction;
using ben::shell::ChatPreview;
using ben::shell::kEscapeTimeout;
using ben::shell::wrap;
using ben::shell::readline::Clock;
using Access = ben::shell::ChatPreviewTestAccess;
using Focus = Access::Focus;
namespace ai = ben::ai;
namespace chat_action = ben::shell::chat_action;

const ChatAction kStay = chat_action::Stay{};

// Keys whose action does not matter to the test.
void press(ChatPreview& chat, std::string_view keys, Clock::time_point now)
{
    static_cast<void>(chat.input(keys, now));
}

ai::CommandChoice choice(std::string label, std::string command)
{
    return ai::CommandChoice{.label = std::move(label), .command = std::move(command)};
}

ai::ReplySource haiku()
{
    return ai::reply_source::Anthropic{.model = "claude-haiku-5-5"};
}

bool contains(std::string_view text, std::string_view part)
{
    return text.find(part) != std::string_view::npos;
}

// The rows a render draws, by row number from 1, and the row the cursor ends on.
std::pair<std::vector<std::string>, std::size_t> screen_rows(std::string_view screen, std::size_t rows)
{
    std::vector<std::string> shown(rows + 1);
    std::size_t cursor = 0;
    // Each part starts with the row of a cursor move, `<row>;1H`, then its text.
    std::size_t start = screen.find("\x1b[");
    while (start != std::string_view::npos)
    {
        const std::size_t next = screen.find("\x1b[", start + 2);
        const std::string_view part =
            screen.substr(start + 2, next == std::string_view::npos ? std::string_view::npos : next - start - 2);
        if (const std::size_t separator = part.find(";1H"); separator != std::string_view::npos)
        {
            cursor = std::stoul(std::string(part.substr(0, separator)));
            // The last move only places the cursor.
            if (separator + 3 < part.size())
            {
                shown.at(cursor) = std::string(part.substr(separator + 3));
            }
        }
        start = next;
    }
    return {shown, cursor};
}

// The input line a render draws, without its prompt, and the column the cursor ends on, from
// 1: after the line, unless a last move places it.
std::pair<std::string, std::size_t> input_line(std::string_view screen)
{
    const std::size_t move = screen.rfind("\x1b[");
    const std::string_view last = screen.substr(move + 2);
    if (const std::size_t prompt = last.find(";1H> "); prompt != std::string_view::npos)
    {
        const std::string_view text = last.substr(prompt + 5);
        const auto characters = std::ranges::count_if(
            text,
            [](char byte)
            {
                return (static_cast<unsigned char>(byte) & 0xC0) != 0x80;
            });
        return {std::string(text), 3 + static_cast<std::size_t>(characters)};
    }
    const std::size_t line = screen.rfind(";1H> ", move);
    const std::size_t column = last.find(';') + 1;
    return {
        std::string(screen.substr(line + 5, move - line - 5)),
        std::stoul(std::string(last.substr(column, last.size() - column - 1)))};
}

std::vector<std::string> rows_between(const std::vector<std::string>& rows, std::size_t from, std::size_t to)
{
    return {rows.begin() + static_cast<std::ptrdiff_t>(from), rows.begin() + static_cast<std::ptrdiff_t>(to)};
}

TEST(ChatPreview, PastedTextIsKeptOnlyAsSafePlainTextAndNeverSubmits)
{
    ChatPreview chat;
    // A paste holding line breaks, an escape sequence that would clear the screen, a C1
    // control (U+009B), a bidirectional override (U+202E) and the activation key.
    const std::string paste = "\x1b[200~rm -rf x\r\necho \x1b[2Jhi\xC2\x9B\xE2\x80\xAE"
                              "txt\x1d!\x1b[201~";
    EXPECT_EQ(chat.input(paste, Clock::now()), kStay);
    EXPECT_TRUE(Access::messages(chat).empty()) << "a paste never submits";

    EXPECT_EQ(chat.input("\r", Clock::now()), kStay);
    EXPECT_EQ(Access::messages(chat), std::vector<std::string>{"you: rm -rf x  echo hitxt!"});
    const std::string screen = chat.render(80, 24);
    // Only Ben's own positioning sequences, and no character that was dropped. Clearing,
    // then the title, the hints, the question, the waiting line and the input.
    EXPECT_EQ(std::ranges::count(screen, '\x1b'), 2 + 5);
    EXPECT_FALSE(contains(screen, "\xC2\x9B"));
    EXPECT_FALSE(contains(screen, "\xE2\x80\xAE"));
}

TEST(ChatPreview, EscapeAloneClosesAndASequenceSplitAcrossReadsDoesNot)
{
    const Clock::time_point start = Clock::now();
    const Clock::time_point soon = start + kEscapeTimeout / 2;
    const Clock::time_point later = start + kEscapeTimeout;

    // An arrow key whose bytes arrive in two reads, the second within the timeout.
    ChatPreview chat;
    EXPECT_EQ(chat.input("draft\x1b", start), kStay);
    EXPECT_EQ(chat.escape_deadline(), later);
    EXPECT_EQ(chat.input("[A", soon), kStay);
    EXPECT_FALSE(chat.check_escape_timeout(later + kEscapeTimeout));

    // Escape alone: nothing follows, so it closes Chat when the timeout passes.
    EXPECT_EQ(chat.input("\x1b", start), kStay);
    EXPECT_FALSE(chat.check_escape_timeout(soon));
    EXPECT_TRUE(chat.check_escape_timeout(later));
    // A key that arrives after the timeout, before it was checked, is not part of it.
    EXPECT_EQ(chat.input("\x1b", start), kStay);
    EXPECT_EQ(chat.input("[A", later), ChatAction{chat_action::Close{.consumed = 0}});

    // An ESC inside a bracketed paste is pasted text, even at the end of a read.
    EXPECT_EQ(chat.input("\x1b[200~x\x1b", start), kStay);
    EXPECT_EQ(chat.escape_deadline(), std::nullopt);
    EXPECT_FALSE(chat.check_escape_timeout(later));
    EXPECT_EQ(chat.input("[201~", soon), kStay);

    // The draft survives all of this.
    EXPECT_TRUE(chat.render(80, 24).ends_with("> draftx"));
}

TEST(ChatPreview, ChatNamesAnthropicBeforeAnythingIsSentAndLabelsItsReply)
{
    ChatPreview chat(haiku());
    EXPECT_TRUE(contains(chat.render(80, 24), "questions are sent to Anthropic (claude-haiku-5-5)."));

    press(chat, "why?\r", Clock::now());
    EXPECT_TRUE(contains(chat.render(80, 24), "Sending your question to Anthropic..."));

    // Line breaks become lines, and a long line wraps at a space.
    chat.show_reply(
        ai::Reply{
            .source = haiku(),
            .text = "Because.\n\x1b[2JSee the manual page for every option it takes.",
            .choices = {},
        });
    EXPECT_EQ(
        Access::messages(chat), (std::vector<std::string>{
                                    "you: why?",
                                    "claude (Anthropic, claude-haiku-5-5): Because.",
                                    "[2JSee the manual page for every option it takes.",
                                }));
    // At 40 columns, where the hints take two rows.
    const std::string shown = chat.render(40, 24);
    EXPECT_TRUE(contains(shown, "[2JSee the manual page for every option\x1b[9;1Hit takes.")) << shown;
    EXPECT_FALSE(contains(shown, "Sending"));
}

TEST(ChatPreview, EachRepliedQuestionBecomesATurnWithItsCommandsKeptApart)
{
    ChatPreview chat(haiku());
    EXPECT_TRUE(chat.history().empty());
    press(chat, "list files\r", Clock::now());
    EXPECT_TRUE(chat.history().empty()) << "no turn until the reply comes";
    // Kept as the provider sent it: what Chat shows is made safe separately.
    chat.show_reply(
        ai::Reply{
            .source = haiku(),
            .text = "Use ls.\x1b[2J",
            .choices = {choice("A", "ls"), choice("B", "ls -a"), choice("C", "ls -l"), choice("D", "ls -R")},
        });
    const ai::Turn first{
        .question = "list files",
        .explanation = "Use ls.\x1b[2J",
        .choices = {choice("A", "ls"), choice("B", "ls -a"), choice("C", "ls -l")},
    };
    EXPECT_EQ(chat.history(), std::vector<ai::Turn>{first}) << "at most three choices, as Chat lists them";

    // A question that gets no reply is not kept, and neither is a reply to no question.
    press(chat, "and this?\r", Clock::now());
    chat.show_reply(std::unexpected(ai::ProviderError{.message = "network down"}));
    chat.show_reply(ai::Reply{.source = haiku(), .text = "unasked", .choices = {}});
    EXPECT_EQ(chat.history(), std::vector<ai::Turn>{first});

    // A new model keeps the conversation.
    chat.set_source(ai::reply_source::Anthropic{.model = "claude-opus-5-5"});
    press(chat, "again?\r", Clock::now());
    chat.show_reply(ai::Reply{.source = haiku(), .text = "Yes.", .choices = {}});
    EXPECT_EQ(
        chat.history(),
        (std::vector<ai::Turn>{first, ai::Turn{.question = "again?", .explanation = "Yes.", .choices = {}}}));
}

TEST(ChatPreview, OnlyTheTurnsThatFitTheHistoryBudgetAreKept)
{
    ChatPreview chat(haiku());
    const std::string long_reply(20'000, 'r');
    for (const std::string question : {"one", "two", "three"})
    {
        press(chat, question + "\r", Clock::now());
        chat.show_reply(ai::Reply{.source = haiku(), .text = long_reply, .choices = {}});
    }
    ASSERT_EQ(chat.history().size(), 2U) << "60,000 characters do not fit in 50,000";
    EXPECT_EQ(chat.history()[0].question, "two");
    EXPECT_EQ(chat.history()[1].question, "three");
    EXPECT_EQ(chat.history()[1].explanation, long_reply) << "whole";
}

TEST(ChatPreview, TheChooserTakesOnlyItsOwnKeysAndSelectsWithoutPlacing)
{
    const Clock::time_point now = Clock::now();
    ChatPreview chat(haiku());
    // With no choices, Tab does nothing, and numbers are text.
    press(chat, "\t12", now);
    EXPECT_TRUE(chat.render(80, 24).ends_with("> 12"));
    press(chat, "\r", now);
    EXPECT_EQ(chat.take_submitted(), "12");

    chat.show_reply(
        ai::Reply{
            .source = haiku(),
            .text = "Try `rm -rf /tmp/x` first.\nOr pick one below.",
            .choices =
                {
                    choice("List files", "ls -la"),
                    choice("Two lines", "echo a\necho b"),
                    choice("Disk use", "du -sh ."),
                    // Past the cap: Chat drops it, whichever provider sent it.
                    choice("Fourth", "pwd"),
                },
        });
    // The explanation is conversation; only the reply's choices are commands.
    EXPECT_EQ(
        rows_between(Access::messages(chat), 1, Access::messages(chat).size()),
        (std::vector<std::string>{
            "claude (Anthropic, claude-haiku-5-5): Try `rm -rf /tmp/x` first.",
            "Or pick one below.",
        }));
    EXPECT_EQ(Access::commands(chat), (std::vector<std::optional<std::string>>{"ls -la", std::nullopt, "du -sh ."}));

    // In the input, a number is text, and Down moves nothing.
    press(chat, "3\x1b[B", now);
    EXPECT_EQ(Access::focus(chat), Focus::Input);
    EXPECT_EQ(Access::highlighted(chat), 0U);
    EXPECT_EQ(Access::draft(chat), "3");

    // In the list: numbers jump, arrows move within the list, other keys do nothing.
    const auto keys = [&](std::string_view bytes)
    {
        press(chat, bytes, now);
        return std::pair{Access::focus(chat), Access::highlighted(chat)};
    };
    using Expected = std::pair<Focus, std::size_t>;
    // The draft "3" stays behind in the hidden input.
    EXPECT_EQ(keys("\t"), Expected(Focus::Choices, 0));
    EXPECT_EQ(keys("3"), Expected(Focus::Choices, 2));
    EXPECT_EQ(keys("4"), Expected(Focus::Choices, 2)) << "there is no fourth choice";
    EXPECT_EQ(keys("9"), Expected(Focus::Choices, 2)) << "nor a ninth";
    EXPECT_EQ(keys("\x1b[B"), Expected(Focus::Choices, 2)) << "already the last";
    EXPECT_EQ(keys("\x1bOA"), Expected(Focus::Choices, 1)) << "Up in application mode";
    EXPECT_EQ(keys("\x1b[1;5A"), Expected(Focus::Choices, 1)) << "Ctrl+Up is not Up";
    EXPECT_EQ(keys("\x10x"), Expected(Focus::Choices, 1)) << "Ctrl+P and text do nothing";
    EXPECT_EQ(Access::draft(chat), "3");
    // The prompt is hidden while the list has focus.
    EXPECT_FALSE(contains(chat.render(80, 24), "> 3"));

    // On a short screen, the highlighted choice stays in view, with the cursor on it, below
    // the two rows of hints.
    press(chat, "1", now);
    std::string screen = chat.render(80, 8);
    EXPECT_TRUE(contains(screen, "\x1b[5;1H> 1. List files")) << screen;
    EXPECT_TRUE(screen.ends_with("\x1b[5;1H")) << "the cursor is on the highlighted choice";

    // Enter on a valid choice shows its command, and submits and places nothing.
    press(chat, "\r", now);
    EXPECT_EQ(Access::focus(chat), Focus::Command);
    screen = chat.render(80, 24);
    EXPECT_TRUE(contains(screen, "Choice 1 of 3: List files"));
    EXPECT_TRUE(contains(screen, "Bash placement is off in this preview."));
    EXPECT_EQ(chat.take_submitted(), std::nullopt);
    // Enter returns to the list. An invalid choice shows its reason instead.
    press(chat, "\r2\r", now);
    screen = chat.render(80, 24);
    EXPECT_TRUE(contains(screen, "Cannot be placed: the command contains the prohibited character U+000A"));
    EXPECT_FALSE(contains(screen, "placement is off"));

    // Tab brings back the input with its draft, where numbers are text again.
    press(chat, "\t5", now);
    EXPECT_EQ(Access::focus(chat), Focus::Input);
    EXPECT_EQ(Access::draft(chat), "35");
    EXPECT_TRUE(chat.render(80, 24).ends_with("> 35"));
}

TEST(ChatPreview, AShortNarrowScreenKeepsTheHintsAndTheHighlightedChoiceAndShowsWholeCommands)
{
    const Clock::time_point now = Clock::now();
    const std::uint16_t cols = 30;
    const std::uint16_t rows = 12;
    ChatPreview chat(ai::reply_source::LocalStandIn{});
    press(chat, "which files are big?\r", now);
    press(chat, "my draft", now);
    // A long command with doubled spaces, which must survive exactly.
    std::string long_command = "find . -type f  -size +10M ";
    for (int repeat = 0; repeat < 6; ++repeat)
    {
        long_command += "-not -path './.git/*'  ";
    }
    long_command += "-print";
    chat.show_reply(
        ai::Reply{
            .source = ai::reply_source::LocalStandIn{},
            .text = "Several ways.\nThe first is usually enough.\nThe others narrow it.",
            .choices =
                {
                    choice("Largest files under this directory, biggest first", "du -ah . | sort -rh | head -n 20"),
                    choice(
                        "Only files over ten megabytes, with their sizes shown",
                        "find . -type f -size +10M -exec ls -lh {} +"),
                    choice("Everything over ten megabytes except anything in the Git directory", long_command),
                },
        });

    // Every hint is shown, wrapped onto as many rows as it needs, in either focus.
    const auto hints_shown = [&]
    {
        const auto [shown, cursor] = screen_rows(chat.render(cols, rows), rows);
        const std::vector<std::string> hints = wrap(Access::hints(chat), cols);
        ASSERT_GT(hints.size(), 2U) << "the hints need several rows";
        EXPECT_EQ(rows_between(shown, 2, 2 + hints.size()), hints);
    };
    hints_shown();
    press(chat, "\t", now);
    hints_shown();

    // Down, Up and a number key each bring the highlighted choice into view, with the cursor
    // on its label, whose words wrap under it.
    const auto highlighted = [&](std::string_view keys)
    {
        press(chat, keys, now);
        auto [shown, cursor] = screen_rows(chat.render(cols, rows), rows);
        const std::size_t number = Access::highlighted(chat) + 1;
        EXPECT_TRUE(shown[cursor].starts_with(std::format("> {}. ", number))) << ::testing::PrintToString(shown);
        return shown;
    };
    highlighted("\x1b[B");
    highlighted("\x1b[A");
    std::vector<std::string> shown = highlighted("3");
    EXPECT_EQ(Access::highlighted(chat), 2U) << "the last choice";
    // Its label wraps at spaces, lined up under its first words, and its command starts
    // below, broken only at the edge.
    EXPECT_EQ(
        rows_between(shown, 8, shown.size()), (std::vector<std::string>{
                                                  "> 3. Everything over ten",
                                                  "     megabytes except anything",
                                                  "     in the Git directory",
                                                  "     find . -type f  -size +10",
                                                  "     M -not -path './.git/*'  ",
                                              }));
    // With more rows, the list shows a long command's first lines and how many more.
    shown = screen_rows(chat.render(cols, 24), 24).first;
    const auto listed = std::ranges::find_if(
        shown,
        [](const std::string& row)
        {
            return row.ends_with("f  -size +10");
        });
    ASSERT_NE(listed, shown.end());
    const auto listed_index = static_cast<std::size_t>(listed - shown.begin());
    EXPECT_EQ(
        rows_between(shown, listed_index, listed_index + 3), (std::vector<std::string>{
                                                                 "     find . -type f  -size +10",
                                                                 // The doubled space stays, even at the edge.
                                                                 "     M -not -path './.git/*'  ",
                                                                 "     (5 more lines)",
                                                             }));

    // Enter shows the whole command, longer than the screen: its rows, read in order, are
    // exactly the command.
    press(chat, "\r", now);
    const std::vector<std::string> lines = Access::command_lines(chat, cols);
    ASSERT_GT(lines.size(), std::size_t{rows}) << "longer than the screen";
    EXPECT_EQ(lines[0], "Choice 3 of 3: Everything over");
    const auto heading = std::ranges::find(lines, "Exact command:");
    ASSERT_NE(heading, lines.end());
    const auto start = static_cast<std::size_t>(heading - lines.begin()) + 1;
    const auto blank = std::find(lines.begin() + static_cast<std::ptrdiff_t>(start), lines.end(), "");
    const auto end = static_cast<std::size_t>(blank - lines.begin());
    std::string joined;
    for (std::size_t index = start; index < end; ++index)
    {
        joined += lines[index];
    }
    EXPECT_EQ(joined, long_command) << "shown whole and unchanged";
    // It opens with the command's start in view, without scrolling.
    shown = screen_rows(chat.render(cols, rows), rows).first;
    EXPECT_NE(std::ranges::find(shown, lines[start]), shown.end()) << ::testing::PrintToString(shown);

    // Down scrolls a line at a time. The rows in view are always the next lines, and the last
    // row says which they are, until the end.
    const std::size_t top = 3 + wrap(Access::hints(chat), cols).size();
    const std::size_t view = rows - top;
    for (std::size_t scrolled = 0; scrolled < lines.size(); ++scrolled)
    {
        shown = screen_rows(chat.render(cols, rows), rows).first;
        const std::size_t first = std::min(scrolled, lines.size() - view);
        EXPECT_EQ(Access::command_top(chat), first);
        EXPECT_EQ(rows_between(shown, top, top + view), rows_between(lines, first, first + view));
        EXPECT_EQ(shown[rows], std::format("Lines {}-{} of {}.", first + 1, first + view, lines.size()));
        press(chat, "\x1b[B", now);
    }
    // Down past the end stays there, so Up moves back at once. The core redraws after every
    // input, as here.
    static_cast<void>(chat.render(cols, rows));
    EXPECT_EQ(Access::command_top(chat), lines.size() - view);
    press(chat, "\x1b[A", now);
    static_cast<void>(chat.render(cols, rows));
    EXPECT_EQ(Access::command_top(chat), lines.size() - view - 1);

    // Tab returns to the draft, untouched, and nothing was submitted.
    press(chat, "\t", now);
    EXPECT_EQ(Access::focus(chat), Focus::Input);
    EXPECT_TRUE(chat.render(cols, rows).ends_with("> my draft"));
    EXPECT_EQ(chat.take_submitted(), "which files are big?");
    EXPECT_EQ(chat.take_submitted(), std::nullopt);
}

TEST(ChatPreview, PageUpAndDownScrollALongAnswerWithoutChangingTheHighlightOrTheDraft)
{
    const Clock::time_point now = Clock::now();
    const std::uint16_t cols = 40;
    const std::uint16_t rows = 12;
    ChatPreview chat(ai::reply_source::LocalStandIn{});
    press(chat, "explain\r", now);
    std::string answer;
    for (int number = 1; number <= 20; ++number)
    {
        answer += std::format("{}answer line {}", number == 1 ? "" : "\n", number);
    }
    chat.show_reply(
        ai::Reply{
            .source = ai::reply_source::LocalStandIn{},
            .text = answer,
            .choices = {choice("First", "pwd"), choice("Second", "ls -la"), choice("Third", "du -sh .")},
        });
    press(chat, "my draft", now);
    const auto screen = [&]
    {
        auto [shown, cursor] = screen_rows(chat.render(cols, rows), rows);
        // The hints are always there.
        const std::vector<std::string> hints = wrap(Access::hints(chat), cols);
        EXPECT_EQ(rows_between(shown, 2, 2 + hints.size()), hints);
        return std::pair{shown, cursor};
    };
    const auto any_row = [](const std::vector<std::string>& shown, auto predicate)
    {
        return std::ranges::any_of(shown, predicate);
    };
    auto [shown, cursor] = screen();
    EXPECT_NE(std::ranges::find(shown, "     du -sh ."), shown.end()) << "the newest lines";

    // In the input: Page Down at the newest lines does nothing; Page Up shows earlier lines
    // and says which, and the draft stays.
    press(chat, "\x1b[6~", now);
    EXPECT_EQ(Access::page_top(chat), std::nullopt);
    press(chat, "\x1b[5~", now);
    std::tie(shown, cursor) = screen();
    EXPECT_TRUE(shown[rows - 1].starts_with("Lines ")) << ::testing::PrintToString(shown);
    EXPECT_EQ(shown[rows], "> my draft");

    // Tab opens the list on its highlighted choice. Down highlights the second.
    press(chat, "\t", now);
    std::tie(shown, cursor) = screen();
    EXPECT_TRUE(shown[cursor].starts_with("> 1. First")) << ::testing::PrintToString(shown);
    press(chat, "\x1b[B", now);
    std::tie(shown, cursor) = screen();
    EXPECT_TRUE(shown[cursor].starts_with("> 2. Second")) << ::testing::PrintToString(shown);

    // Page Up, to the top: the question and the answer's start, the highlight unchanged and
    // out of view, and the cursor on the first row. The keys come in one read, as when held
    // down, with no render between them.
    std::string ten_pages;
    for (int page = 0; page < 10; ++page)
    {
        ten_pages += "\x1b[5~";
    }
    press(chat, ten_pages, now);
    std::tie(shown, cursor) = screen();
    const std::size_t top = 3 + wrap(Access::hints(chat), cols).size();
    EXPECT_EQ(shown[top], "you: explain");
    EXPECT_EQ(Access::highlighted(chat), 1U);
    EXPECT_FALSE(any_row(
        shown,
        [](const std::string& row)
        {
            return row.starts_with("> ");
        }));
    EXPECT_EQ(cursor, top);
    const std::size_t view = rows - top;
    EXPECT_EQ(shown[rows], std::format("Lines 1-{} of {}.", view, Access::view_total(chat)));

    // Page Down, a screen less one line at a time, to the end and no further.
    std::size_t previous = 0;
    for (int page = 0; page < 10; ++page)
    {
        press(chat, "\x1b[6~", now);
        screen();
        const std::size_t first = Access::view_first(chat);
        EXPECT_TRUE(first == previous + view - 1 || first == Access::view_total(chat) - view) << first;
        previous = first;
    }
    std::tie(shown, cursor) = screen();
    EXPECT_EQ(shown[rows - 1], "     du -sh .");
    EXPECT_EQ(Access::highlighted(chat), 1U) << "paging never changes the highlight";

    // A number brings its choice back into view, and so do Up and Down.
    press(chat, "\x1b[5~\x1b[5~3", now);
    std::tie(shown, cursor) = screen();
    EXPECT_TRUE(shown[cursor].starts_with("> 3. Third")) << ::testing::PrintToString(shown);
    EXPECT_FALSE(shown[rows].starts_with("Lines "));
    for (const std::string_view key : {"\x1b[A", "\x1b[B"})
    {
        press(chat, "\x1b[5~\x1b[5~\x1b[5~", now);
        press(chat, key, now);
        std::tie(shown, cursor) = screen();
        const std::size_t number = Access::highlighted(chat) + 1;
        EXPECT_TRUE(shown[cursor].starts_with(std::format("> {}. ", number))) << ::testing::PrintToString(shown);
    }

    // Page keys with modifiers, and F5 (`ESC [ 15 ~`), are other keys.
    for (const std::string_view key : {"\x1b[5;5~", "\x1b[6;2~", "\x1b[15~"})
    {
        press(chat, key, now);
        EXPECT_EQ(Access::page_top(chat), std::nullopt) << ::testing::PrintToString(key);
    }

    // The full-command view is unchanged: Page keys do nothing there.
    press(chat, "\r\x1b[5~", now);
    EXPECT_EQ(Access::focus(chat), Focus::Command);
    EXPECT_EQ(Access::command_top(chat), 0U);
    EXPECT_EQ(Access::page_top(chat), std::nullopt);

    // Tab returns to the draft, untouched, and nothing more was submitted.
    press(chat, "\t", now);
    std::tie(shown, cursor) = screen();
    EXPECT_EQ(shown[rows], "> my draft");
    EXPECT_EQ(chat.take_submitted(), "explain");
    EXPECT_EQ(chat.take_submitted(), std::nullopt);

    // A new question, and its reply, are shown wherever the conversation was paged to.
    press(chat, "\x1b[5~", now);
    screen();
    press(chat, "\r", now);
    EXPECT_EQ(Access::page_top(chat), std::nullopt);
    screen();
    press(chat, "\x1b[5~", now);
    EXPECT_TRUE(Access::page_top(chat).has_value());
    chat.show_reply(ai::Reply{.source = ai::reply_source::LocalStandIn{}, .text = "done", .choices = {}});
    std::tie(shown, cursor) = screen();
    EXPECT_EQ(Access::page_top(chat), std::nullopt);
    EXPECT_TRUE(any_row(
        shown,
        [](const std::string& row)
        {
            return row.ends_with("done");
        }));
}

TEST(ChatPreview, CursorKeysMoveByWholeCharactersAndTextGoesInAtTheCursor)
{
    const Clock::time_point now = Clock::now();
    ChatPreview chat;
    // Characters of one, two, three and four bytes.
    const std::string text = "a\u00E9\u20AC\U0001F600b";
    press(chat, text, now);
    EXPECT_EQ(Access::cursor(chat), text.size());

    // Right at the end and Left at the start stay where they are.
    press(chat, "\x1b[C", now);
    EXPECT_EQ(Access::cursor(chat), text.size());
    press(chat, "\x1b[H\x1b[D", now);
    EXPECT_EQ(Access::cursor(chat), 0U);

    // Right steps over whole characters: after `a`, then after the two-byte `é`.
    press(chat, "\x1b[C\x1b[C", now);
    EXPECT_EQ(Access::cursor(chat), 3U);
    press(chat, "X", now);
    EXPECT_EQ(Access::draft(chat), "a\u00E9X\u20AC\U0001F600b");
    EXPECT_EQ(Access::cursor(chat), 4U);

    // Left steps back over `b` and the four-byte character, then the three-byte one.
    press(chat, "\x1b[F\x1b[D\x1b[D", now);
    EXPECT_EQ(Access::cursor(chat), 7U);
    press(chat, "\x1b[D", now);
    EXPECT_EQ(Access::cursor(chat), 4U);

    // The other forms of Home and End, and the arrows in application mode.
    for (const std::string_view home : {"\x1bOH", "\x1b[1~", "\x1b[7~"})
    {
        press(chat, "\x1b[F", now);
        press(chat, home, now);
        EXPECT_EQ(Access::cursor(chat), 0U) << home.substr(1);
    }
    for (const std::string_view end : {"\x1bOF", "\x1b[4~", "\x1b[8~"})
    {
        press(chat, "\x1b[H", now);
        press(chat, end, now);
        EXPECT_EQ(Access::cursor(chat), Access::draft(chat).size()) << end.substr(1);
    }
    press(chat, "\x1bOD\x1bOD\x1bOC", now);
    EXPECT_EQ(Access::cursor(chat), 11U);

    // What is sent is the text as shown, and the next draft starts empty.
    press(chat, "\r", now);
    EXPECT_EQ(chat.take_submitted(), "a\u00E9X\u20AC\U0001F600b");
    EXPECT_EQ(Access::cursor(chat), 0U);
    press(chat, "new", now);
    EXPECT_EQ(Access::draft(chat), "new");
}

TEST(ChatPreview, BackspaceDeletesTheCharacterBeforeTheCursorAndDeleteTheOneAtIt)
{
    const Clock::time_point now = Clock::now();
    ChatPreview chat;
    // On an empty draft, neither does anything.
    press(chat, "\x7f\x1b[3~", now);
    EXPECT_EQ(Access::draft(chat), "");

    press(chat, "a\u00E9\u20AC\U0001F600b", now);
    // Delete at the end, and Backspace at the start, do nothing.
    press(chat, "\x1b[3~", now);
    press(chat, "\x1b[H\x7f\x08", now);
    EXPECT_EQ(Access::draft(chat), "a\u00E9\u20AC\U0001F600b");

    // Delete removes whole characters at the cursor, which stays.
    press(chat, "\x1b[C\x1b[3~", now);
    EXPECT_EQ(Access::draft(chat), "a\u20AC\U0001F600b");
    EXPECT_EQ(Access::cursor(chat), 1U);

    // Backspace, as either byte, removes whole characters before it, which moves back.
    press(chat, "\x1b[C\x1b[C\x7f", now);
    EXPECT_EQ(Access::draft(chat), "a\u20ACb");
    EXPECT_EQ(Access::cursor(chat), 4U);
    press(chat, "\x08", now);
    EXPECT_EQ(Access::draft(chat), "ab");
    EXPECT_EQ(Access::cursor(chat), 1U);
}

TEST(ChatPreview, SplitModifiedAndPastedEditingKeys)
{
    const Clock::time_point start = Clock::now();
    const Clock::time_point soon = start + kEscapeTimeout / 2;
    ChatPreview chat;
    press(chat, "abcd", start);

    // Left and Delete whose bytes arrive in two reads.
    EXPECT_EQ(chat.input("\x1b", start), kStay);
    EXPECT_EQ(chat.input("[D", soon), kStay);
    EXPECT_EQ(chat.input("\x1b[3", start), kStay);
    EXPECT_EQ(chat.input("~", soon), kStay);
    EXPECT_EQ(Access::draft(chat), "abc");
    EXPECT_EQ(Access::cursor(chat), 3U);

    // With modifiers they are other keys, which do nothing: Ctrl+Left, Shift+Home, Ctrl+Delete,
    // and F5, whose parameter starts with the digit of Home.
    press(chat, "\x1b[1;5D\x1b[1;2H\x1b[3;5~\x1b[15~", start);
    EXPECT_EQ(Access::draft(chat), "abc");
    EXPECT_EQ(Access::cursor(chat), 3U);

    // A paste goes in at the cursor. Keys inside it are skipped, and its line break is a space.
    press(chat, "\x1b[D\x1b[200~X\x1b[DY\r\nZ\x1b[201~", start);
    EXPECT_EQ(Access::draft(chat), "abXY  Zc");
    EXPECT_EQ(Access::cursor(chat), 7U);

    // A key in the middle of a character drops what had arrived of it.
    press(chat, "\xC3\x1b[C\xA9", start);
    EXPECT_EQ(Access::draft(chat), "abXY  Zc");
    EXPECT_EQ(Access::cursor(chat), 8U);
}

TEST(ChatPreview, TheDraftAndItsCursorWaitWhileTheChoicesHaveFocusAndTheLimitHolds)
{
    const Clock::time_point now = Clock::now();
    ChatPreview chat(haiku());
    press(chat, "q\r", now);
    static_cast<void>(chat.take_submitted());
    chat.show_reply(
        ai::Reply{
            .source = haiku(),
            .text = "Pick one.",
            .choices = {choice("List files", "ls -la"), choice("Disk use", "du -sh .")},
        });

    press(chat, "abc\x1b[D\t", now);
    ASSERT_EQ(Access::focus(chat), Focus::Choices);
    // In the list, the editing keys do nothing.
    press(chat, "\x1b[B\x1b[D\x1b[H\x1b[3~", now);
    EXPECT_EQ(Access::highlighted(chat), 1U);
    EXPECT_EQ(Access::draft(chat), "abc");
    EXPECT_EQ(Access::cursor(chat), 2U);
    // Back in the input, typing goes where the cursor was.
    press(chat, "\tX", now);
    EXPECT_EQ(Access::draft(chat), "abXc");

    // A full draft takes nothing more, wherever the cursor is.
    ChatPreview full;
    press(full, std::string(2000, 'a'), now);
    press(full, "\x1b[Hb\x1b[F\x1b[Dc", now);
    EXPECT_EQ(Access::draft(full), std::string(2000, 'a'));
    EXPECT_EQ(Access::cursor(full), 1999U);
}

TEST(ChatPreview, TheInputScrollsSidewaysToKeepTheCursorInView)
{
    const Clock::time_point now = Clock::now();
    // 20 columns leave 17 characters for the input before the cursor's own column.
    const std::string text = "abcdefghijklmnopqrstuvwxyz0123";
    ChatPreview chat;
    press(chat, text, now);
    // At the end: the last characters, and the cursor after them, with no move of its own.
    const std::string at_end = chat.render(20, 5);
    EXPECT_EQ(input_line(at_end), std::pair(std::string("nopqrstuvwxyz0123"), std::size_t{20}));

    // Home shows the start, as much as fits, with the cursor on the first character.
    press(chat, "\x1b[H", now);
    EXPECT_EQ(input_line(chat.render(20, 5)), std::pair(std::string("abcdefghijklmnopqr"), std::size_t{3}));
    // Moving within the view does not scroll it.
    press(chat, "\x1b[C\x1b[C\x1b[C\x1b[C\x1b[C", now);
    EXPECT_EQ(input_line(chat.render(20, 5)), std::pair(std::string("abcdefghijklmnopqr"), std::size_t{8}));

    // Back at the end, the screen is the same as before Home.
    press(chat, "\x1b[F", now);
    EXPECT_EQ(chat.render(20, 5), at_end);
    // Left past the view's start scrolls only as far as the cursor.
    for (int step = 0; step < 20; ++step)
    {
        press(chat, "\x1b[D", now);
    }
    EXPECT_EQ(input_line(chat.render(20, 5)), std::pair(std::string("klmnopqrstuvwxyz01"), std::size_t{3}));

    // Deleting at the end brings earlier text back into view instead of leaving room unused.
    press(chat, "\x1b[F\x7f\x7f\x7f", now);
    EXPECT_EQ(input_line(chat.render(20, 5)), std::pair(std::string("klmnopqrstuvwxyz0"), std::size_t{20}));

    // Moving away and back, at the end, draws exactly what typing alone does.
    ChatPreview typed;
    press(typed, "hello", now);
    ChatPreview moved;
    press(moved, "hello\x1b[D\x1b[H\x1b[F", now);
    EXPECT_EQ(moved.render(80, 24), typed.render(80, 24));
}

TEST(ChatPreview, TypedKeysEditSubmitAndReturnToTheShell)
{
    ChatPreview chat;
    // Text with a multi-byte character split across reads, an arrow key, Backspace.
    EXPECT_EQ(chat.input("caf\xC3", Clock::now()), kStay);
    EXPECT_EQ(chat.input("\xA9s\x1b[A\x7f\r", Clock::now()), kStay);
    EXPECT_EQ(Access::messages(chat), std::vector<std::string>{"you: caf\xC3\xA9"});
    // Ctrl+], then keys typed after it in the same read, which are not Chat's.
    EXPECT_EQ(chat.input("x\x1dls\r", Clock::now()), ChatAction{chat_action::Close{.consumed = 2}});
}

} // namespace
