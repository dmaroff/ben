#include "toast.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace
{

using namespace ben::shell;
using namespace std::chrono_literals;
using readline::Clock;

constexpr WindowSize kSize{.rows = 24, .columns = 80};

// What the toast's drawing and removal look like, around the text.
std::string drawn(int shade, std::string_view text)
{
    return std::format("\033D\033M\0337\033D\r\033[2K\033[38;5;{}m{}\033[39m\0338", shade, text);
}

constexpr std::string_view kRemoved = "\033D\033M\0337\033D\r\033[J\0338";

// A terminal screen that follows what the toast writes: printing, carriage return, index,
// reverse index, saving and restoring the cursor, and clearing a row or the rest of the
// screen. Colours are ignored. Anything else fails the test.
class Screen
{
public:
    Screen(std::size_t rows, std::size_t columns) : rows_(rows, std::string(columns, ' ')), columns_(columns)
    {
    }

    void put(std::size_t row, std::string_view text)
    {
        rows_.at(row).replace(0, text.size(), text);
        row_ = row;
        column_ = text.size();
    }

    void write(std::string_view bytes)
    {
        std::size_t index = 0;
        while (index < bytes.size())
        {
            const char byte = bytes[index++];
            if (byte == '\r')
            {
                column_ = 0;
            }
            else if (byte != '\033')
            {
                ASSERT_LT(column_, columns_) << "written past the last column";
                rows_[row_][column_++] = byte;
            }
            else if (bytes[index] == '[')
            {
                const std::size_t end = bytes.find_first_of("mJK", index);
                const std::string_view sequence = bytes.substr(index, end - index + 1);
                index = end + 1;
                if (sequence == "[J")
                {
                    rows_[row_].replace(column_, std::string::npos, columns_ - column_, ' ');
                    for (std::size_t row = row_ + 1; row < rows_.size(); ++row)
                    {
                        rows_[row] = std::string(columns_, ' ');
                    }
                }
                else if (sequence == "[2K")
                {
                    rows_[row_] = std::string(columns_, ' ');
                }
                else
                {
                    ASSERT_TRUE(sequence.ends_with('m')) << sequence;
                }
            }
            else
            {
                escape(bytes[index++]);
            }
        }
    }

    [[nodiscard]] std::string row(std::size_t index) const
    {
        const std::string& text = rows_.at(index);
        return text.substr(0, text.find_last_not_of(' ') + 1);
    }

    [[nodiscard]] std::size_t cursor_row() const
    {
        return row_;
    }

    [[nodiscard]] std::size_t cursor_column() const
    {
        return column_;
    }

private:
    void escape(char final)
    {
        switch (final)
        {
            case 'D':
                if (row_ + 1 < rows_.size())
                {
                    ++row_;
                }
                else
                {
                    rows_.erase(rows_.begin());
                    rows_.emplace_back(columns_, ' ');
                }
                break;
            case 'M':
                if (row_ > 0)
                {
                    --row_;
                }
                else
                {
                    rows_.pop_back();
                    rows_.insert(rows_.begin(), std::string(columns_, ' '));
                }
                break;
            case '7':
                saved_ = {row_, column_};
                break;
            case '8':
                ASSERT_TRUE(saved_.has_value());
                row_ = saved_->first;
                column_ = saved_->second;
                break;
            default:
                FAIL() << "unexpected escape " << final;
        }
    }

    std::vector<std::string> rows_;
    std::size_t columns_;
    std::size_t row_ = 0;
    std::size_t column_ = 0;
    std::optional<std::pair<std::size_t, std::size_t>> saved_;
};

TEST(Toast, FadesInFourStepsAfterTheFirstHalfOfItsLifetime)
{
    const std::vector<std::pair<std::chrono::milliseconds, std::optional<std::size_t>>> expected = {
        {0ms, 0},
        {999ms, 0},
        {1000ms, 1},
        {1249ms, 1},
        {1250ms, 2},
        {1499ms, 2},
        {1500ms, 3},
        {1749ms, 3},
        {1750ms, 4},
        {1999ms, 4},
        {2000ms, std::nullopt},
        {5000ms, std::nullopt},
    };
    for (const auto& [elapsed, shade] : expected)
    {
        EXPECT_EQ(Toast::shade_at(elapsed, kToastLifetime), shade) << elapsed;
    }
    // Another lifetime keeps the proportions.
    EXPECT_EQ(Toast::shade_at(1999ms, 4s), 0u);
    EXPECT_EQ(Toast::shade_at(2000ms, 4s), 1u);
    EXPECT_EQ(Toast::shade_at(3500ms, 4s), 4u);
    EXPECT_EQ(Toast::shade_at(4000ms, 4s), std::nullopt);
}

TEST(Toast, IsDrawnInEachShadeAtItsDeadlineThenRemoved)
{
    Toast toast;
    const Clock::time_point start = Clock::now();
    EXPECT_FALSE(toast.visible());
    EXPECT_EQ(toast.deadline(), std::nullopt);

    EXPECT_EQ(toast.show("Now using it", kSize, start), drawn(250, "  Now using it"));
    EXPECT_TRUE(toast.visible());
    EXPECT_EQ(toast.update(start + 500ms, kSize), "") << "nothing changes before the deadline";

    std::vector<std::string> writes;
    for (std::size_t step = 0; step < 5; ++step)
    {
        const std::optional<Clock::time_point> deadline = toast.deadline();
        ASSERT_TRUE(deadline.has_value()) << step;
        EXPECT_EQ(*deadline - start, std::vector({1000ms, 1250ms, 1500ms, 1750ms, 2000ms})[step]);
        writes.push_back(toast.update(*deadline, kSize));
    }
    EXPECT_EQ(
        writes, (std::vector<std::string>{
                    drawn(247, "  Now using it"), drawn(244, "  Now using it"), drawn(241, "  Now using it"),
                    drawn(238, "  Now using it"), std::string(kRemoved)}));
    EXPECT_FALSE(toast.visible());
    EXPECT_EQ(toast.deadline(), std::nullopt);
    EXPECT_EQ(toast.update(start + 3s, kSize), "");
    EXPECT_EQ(toast.dismiss(), "");
}

TEST(Toast, ALateUpdateSkipsToTheCurrentShadeOrRemovesIt)
{
    Toast toast;
    const Clock::time_point start = Clock::now();
    static_cast<void>(toast.show("late", kSize, start));
    EXPECT_EQ(toast.update(start + 1600ms, kSize), drawn(241, "  late"));
    EXPECT_EQ(toast.update(start + 10s, kSize), kRemoved);
}

TEST(Toast, ANewToastReplacesTheOneShownAndStartsAgain)
{
    Toast toast;
    const Clock::time_point start = Clock::now();
    static_cast<void>(toast.show("first", kSize, start));
    static_cast<void>(toast.update(start + 1800ms, kSize));
    EXPECT_EQ(toast.show("second", kSize, start + 1900ms), drawn(250, "  second"))
        << "drawn over the first, on the same row";
    EXPECT_EQ(toast.deadline(), start + 2900ms);
    EXPECT_EQ(toast.update(start + 2500ms, kSize), "");
}

TEST(Toast, CanBeShownForAnotherLifetime)
{
    Toast toast;
    const Clock::time_point start = Clock::now();
    static_cast<void>(toast.show("brief", kSize, start, 400ms));
    EXPECT_EQ(toast.deadline(), start + 200ms);
    EXPECT_EQ(toast.update(start + 400ms, kSize), kRemoved);

    EXPECT_EQ(toast.show("never", kSize, start, 0ms), "") << "a lifetime of zero shows nothing";
    EXPECT_FALSE(toast.visible());
}

TEST(Toast, DismissRemovesItAtOnce)
{
    Toast toast;
    static_cast<void>(toast.show("gone soon", kSize, Clock::now()));
    EXPECT_EQ(toast.dismiss(), kRemoved);
    EXPECT_FALSE(toast.visible());
    EXPECT_EQ(toast.dismiss(), "") << "nothing left to remove";
}

TEST(Toast, AResizeRemovesIt)
{
    Toast toast;
    const Clock::time_point start = Clock::now();
    static_cast<void>(toast.show("resized", kSize, start));
    EXPECT_EQ(toast.update(start + 10ms, WindowSize{.rows = 24, .columns = 60}), kRemoved);
    EXPECT_FALSE(toast.visible());
}

TEST(Toast, OnlyTheMessageIsDrawnWithNothingThatMovesTheCursor)
{
    Toast toast;
    EXPECT_EQ(
        toast.show("a\033[2J\r\nb\tc\x07\xff\xe2\x80\xae d", kSize, Clock::now()), drawn(250, "  a[2Jbc\ufffd d"));
}

TEST(Toast, ALongMessageIsCutBeforeTheLastColumnAndATinyTerminalShowsNothing)
{
    Toast toast;
    const WindowSize narrow{.rows = 5, .columns = 10};
    EXPECT_EQ(toast.show("Now using Anthropic", narrow, Clock::now()), drawn(250, "  Now usi"));
    EXPECT_EQ(
        toast.show("\u00b7\u00b7\u00b7\u00b7\u00b7\u00b7\u00b7\u00b7\u00b7", narrow, Clock::now()),
        drawn(250, "  \u00b7\u00b7\u00b7\u00b7\u00b7\u00b7\u00b7"))
        << "cut by characters, not bytes";

    // Replacing a toast with one that cannot be shown removes it.
    EXPECT_EQ(toast.show("x", WindowSize{.rows = 5, .columns = 3}, Clock::now()), kRemoved);
    for (const WindowSize size :
         {WindowSize{.rows = 1, .columns = 80}, WindowSize{.rows = 24, .columns = 3},
          WindowSize{.rows = 0, .columns = 0}, WindowSize{.rows = 24, .columns = 1}})
    {
        EXPECT_EQ(toast.show("x", size, Clock::now()), "") << size.rows << "x" << size.columns;
        EXPECT_FALSE(toast.visible());
    }
    EXPECT_EQ(toast.show("", kSize, Clock::now()), "") << "nothing to show";
    EXPECT_EQ(toast.show("\033\r\n", kSize, Clock::now()), "") << "nothing safe to show";
}

TEST(Toast, AppearsBelowThePromptAndLeavesTheScreenAndCursorAsTheyWere)
{
    // In the middle of the screen, and on its last row, where the screen scrolls up a row as
    // a new line would.
    for (const std::size_t prompt_row : {std::size_t{2}, std::size_t{4}})
    {
        Screen screen(5, 20);
        screen.put(0, "earlier output");
        screen.put(prompt_row, "\u03b2 ~ $ ls -l");
        const std::size_t column = screen.cursor_column();
        const std::size_t row = prompt_row == 4 ? 3 : prompt_row;

        Toast toast;
        const Clock::time_point start = Clock::now();
        screen.write(
            toast.show("Now using Anthropic \u00b7 claude-sonnet-5-5", WindowSize{.rows = 5, .columns = 20}, start));
        EXPECT_EQ(screen.row(row), "\u03b2 ~ $ ls -l") << prompt_row;
        EXPECT_EQ(screen.row(row + 1), "  Now using Anthrop") << "cut before the last column";
        EXPECT_EQ(screen.cursor_row(), row);
        EXPECT_EQ(screen.cursor_column(), column);

        screen.write(toast.update(start + 1500ms, WindowSize{.rows = 5, .columns = 20}));
        EXPECT_EQ(screen.row(row + 1), "  Now using Anthrop") << "fades in place";
        screen.write(toast.dismiss());
        EXPECT_EQ(screen.row(row), "\u03b2 ~ $ ls -l");
        EXPECT_EQ(screen.row(row + 1), "") << "nothing is left behind";
        EXPECT_EQ(screen.row(0), prompt_row == 4 ? "" : "earlier output");
        EXPECT_EQ(screen.cursor_row(), row);
        EXPECT_EQ(screen.cursor_column(), column);
    }
}

TEST(LineBelow, IsDrawnSteadilyBelowTheCursorAndRemovedOnlyWhenDrawn)
{
    LineBelow line;
    EXPECT_FALSE(line.visible());
    EXPECT_EQ(line.hide(), "") << "nothing to remove";
    EXPECT_EQ(line.show(kThinkingText, kSize), drawn(250, "  Thinking, please wait..."));
    EXPECT_TRUE(line.visible());
    EXPECT_EQ(line.size(), kSize);
    // Drawn again, as after output or a resize: removed first, so it is never drawn twice.
    EXPECT_EQ(line.show(kThinkingText, kSize), std::string(kRemoved) + drawn(250, "  Thinking, please wait..."));
    EXPECT_EQ(line.hide(), kRemoved);
    EXPECT_FALSE(line.visible());
    EXPECT_EQ(line.size(), std::nullopt);
    EXPECT_EQ(line.hide(), "");
}

TEST(LineBelow, ADrawnPartIsInverseAndOnlyAsFarAsTheTextIsNotCut)
{
    LineBelow line;
    EXPECT_EQ(
        line.show("ab [cd] ef", kSize, Highlight{.begin = 3, .end = 7}), drawn(250, "  ab \x1b[7m[cd]\x1b[27m ef"));
    // Cut inside it: still closed. Beyond the cut or empty: not drawn at all.
    EXPECT_EQ(
        line.show("ab [cd] ef", WindowSize{.rows = 10, .columns = 8}, Highlight{.begin = 3, .end = 7}),
        std::string(kRemoved) + drawn(250, "  ab \x1b[7m[c\x1b[27m"));
    EXPECT_EQ(
        line.show("ab [cd] ef", kSize, Highlight{.begin = 20, .end = 30}),
        std::string(kRemoved) + drawn(250, "  ab [cd] ef"));
    EXPECT_EQ(line.show("ab", kSize, Highlight{.begin = 1, .end = 1}), std::string(kRemoved) + drawn(250, "  ab"));
}

TEST(LineBelow, IsCutToTheWidthAndNotDrawnWithoutARowForIt)
{
    LineBelow line;
    EXPECT_EQ(line.show(kThinkingText, WindowSize{.rows = 10, .columns = 12}), drawn(250, "  Thinking,"))
        << "before the last column";
    EXPECT_EQ(line.show(kThinkingText, WindowSize{.rows = 1, .columns = 80}), kRemoved)
        << "removed, and not drawn on one row";
    EXPECT_FALSE(line.visible());
    EXPECT_EQ(line.size(), (WindowSize{.rows = 1, .columns = 80})) << "the size asked for, drawn or not";
    EXPECT_EQ(line.show(kThinkingText, WindowSize{.rows = 10, .columns = 3}), "") << "no room for any of it";
    EXPECT_EQ(line.show(kThinkingText, kSize), drawn(250, "  Thinking, please wait..."));
}

TEST(LineBelow, AppearsBelowTheLineAndLeavesTheScreenAndCursorAsTheyWere)
{
    // In the middle of the screen, and on its last row, where the screen scrolls up a row.
    for (const std::size_t prompt_row : {std::size_t{2}, std::size_t{4}})
    {
        Screen screen(5, 30);
        screen.put(0, "earlier output");
        screen.put(prompt_row, "β ~ $ largest files");
        const std::size_t column = screen.cursor_column();
        const std::size_t row = prompt_row == 4 ? 3 : prompt_row;

        LineBelow line;
        screen.write(line.show(kThinkingText, WindowSize{.rows = 5, .columns = 30}));
        EXPECT_EQ(screen.row(row), "β ~ $ largest files") << prompt_row;
        EXPECT_EQ(screen.row(row + 1), "  Thinking, please wait...");
        EXPECT_EQ(screen.cursor_row(), row);
        EXPECT_EQ(screen.cursor_column(), column);

        // After a resize to a narrower terminal, drawn again at the new width.
        screen.write(line.show(kThinkingText, WindowSize{.rows = 5, .columns = 12}));
        EXPECT_EQ(screen.row(row + 1), "  Thinking,");
        EXPECT_EQ(screen.cursor_row(), row);

        screen.write(line.hide());
        EXPECT_EQ(screen.row(row), "β ~ $ largest files");
        EXPECT_EQ(screen.row(row + 1), "") << "nothing is left behind";
        EXPECT_EQ(screen.cursor_row(), row);
        EXPECT_EQ(screen.cursor_column(), column);
    }
}

TEST(LineBelow, DrawsAnyTextMadeSafe)
{
    LineBelow line;
    EXPECT_EQ(line.show("Suggestion 2 of 3", kSize), drawn(250, "  Suggestion 2 of 3"));
    EXPECT_EQ(line.show("a\x1b[2Jb\rc", kSize), std::string(kRemoved) + drawn(250, "  a[2Jbc"))
        << "nothing that moves the cursor or clears the screen";
}

// The typing effect (SUG-12).

namespace
{

constexpr auto kPace = kDefaultCommandInsertDelay;

} // namespace

TEST(TypingEffect, WritesTheStartAtOnceThenTheCommandOverTimeThenTheRest)
{
    TypingEffect typing;
    const Clock::time_point start = Clock::now();
    const std::string command = "find . -size +100M -type f";
    const std::optional<std::string> now = typing.start("\r\x1b[K\r$ " + command + "\x1b[K", command, start, kPace);
    ASSERT_EQ(now, "\r\x1b[K\r$ ");
    ASSERT_TRUE(typing.active());
    EXPECT_EQ(typing.deadline(), start + kTypingFrame);
    const auto whole = static_cast<int>(command.size()) * kPace;
    // Nothing before the first frame.
    EXPECT_EQ(typing.update(start + kTypingFrame - 1ms), "");
    std::string written;
    Clock::time_point at = start;
    std::size_t frames = 0;
    while (typing.active())
    {
        at = *typing.deadline();
        const std::string part = typing.update(at);
        written += part;
        frames += part.empty() ? 0 : 1;
        ASSERT_LT(at - start, whole + kTypingFrame) << "ends on time";
    }
    EXPECT_EQ(written, command + "\x1b[K") << "the command, then the rest, in order";
    EXPECT_GE(at - start, whole) << command.size() << " characters, each at its pace";
    EXPECT_GT(frames, 10U) << "a little at a time";
    EXPECT_EQ(typing.deadline(), std::nullopt);
}

TEST(TypingEffect, AShortCommandIsTypedAtThePaceOfACharacter)
{
    TypingEffect typing;
    const Clock::time_point start = Clock::now();
    ASSERT_TRUE(typing.start("$ ls", "ls", start, kPace));
    std::string written;
    Clock::time_point at = start;
    while (typing.active())
    {
        at = *typing.deadline();
        written += typing.update(at);
    }
    EXPECT_EQ(written, "ls");
    EXPECT_LT(at - start, 2 * kPace + kTypingFrame);
}

TEST(TypingEffect, ADelayOfZeroShowsTheCommandAtOnce)
{
    TypingEffect typing;
    EXPECT_EQ(typing.start("$ echo one", "echo one", Clock::now(), 0ms), std::nullopt);
    EXPECT_FALSE(typing.active());
    EXPECT_EQ(typing.deadline(), std::nullopt);
}

TEST(TypingEffect, ASlowPaceWritesOneCharacterAtATime)
{
    TypingEffect typing;
    const Clock::time_point start = Clock::now();
    ASSERT_TRUE(typing.start("$ ls -l", "ls -l", start, kMaxCommandInsertDelay));
    EXPECT_EQ(typing.deadline(), start + kMaxCommandInsertDelay);
    EXPECT_EQ(typing.update(start + kMaxCommandInsertDelay - 1ms), "");
    EXPECT_EQ(typing.update(start + kMaxCommandInsertDelay), "l");
    EXPECT_EQ(typing.deadline(), start + 2 * kMaxCommandInsertDelay);
    EXPECT_EQ(typing.waiting_bytes(), 0U);
    typing.append("more");
    EXPECT_EQ(typing.waiting_bytes(), 4U);
    EXPECT_EQ(typing.finish(), "s -lmore");
}

TEST(TypingEffect, FinishWritesAllThatIsLeftAtOnce)
{
    TypingEffect typing;
    const Clock::time_point start = Clock::now();
    ASSERT_TRUE(typing.start("$ echo one two", "echo one two", start, kPace));
    const std::string first = typing.update(start + 4 * kPace);
    EXPECT_FALSE(first.empty());
    typing.append("\r\n[1]+ Done");
    EXPECT_EQ(first + typing.finish(), "echo one two\r\n[1]+ Done");
    EXPECT_FALSE(typing.active());
    EXPECT_EQ(typing.finish(), "");
    EXPECT_EQ(typing.update(start + 100 * kPace), "");
    // Appending while inactive keeps nothing.
    typing.append("x");
    EXPECT_EQ(typing.finish(), "");
}

TEST(TypingEffect, CharactersAreNeverSplit)
{
    TypingEffect typing;
    const Clock::time_point start = Clock::now();
    // Two-, three- and four-byte characters.
    const std::string command = "echo \xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80 done";
    ASSERT_TRUE(typing.start("$ " + command, command, start, kPace));
    while (typing.active())
    {
        const std::string part = typing.update(*typing.deadline());
        if (!part.empty())
        {
            EXPECT_NE(static_cast<unsigned char>(part.front()) & 0xC0, 0x80) << "starts a character";
        }
    }
}

TEST(TypingEffect, TheLastCopyOfTheCommandIsTyped)
{
    TypingEffect typing;
    // The command may also be in the prompt, or in the question.
    EXPECT_EQ(typing.start("ls> \r\x1b[Kls> ls", "ls", Clock::now(), kPace), "ls> \r\x1b[Kls> ");
}

TEST(TypingEffect, ThereIsNoEffectWhenTheCommandIsNotThereWholeOrIsTooLong)
{
    TypingEffect typing;
    const Clock::time_point start = Clock::now();
    EXPECT_EQ(typing.start("\r$ ls -l\r\n--color", "ls -l --color", start, kPace), std::nullopt) << "wrapped";
    EXPECT_EQ(typing.start("$ ls", "", start, kPace), std::nullopt);
    const std::string long_command(kMaxTypedCharacters + 1, 'x');
    EXPECT_EQ(typing.start("$ " + long_command, long_command, start, kPace), std::nullopt);
    EXPECT_FALSE(typing.active());
    const std::string longest(kMaxTypedCharacters, 'x');
    EXPECT_TRUE(typing.start("$ " + longest, longest, start, kPace));
}

TEST(Toast, WithMoreLinesAllowedWrapsBetweenWordsAndRemovesEveryRow)
{
    constexpr WindowSize size{.rows = 6, .columns = 20};
    Screen screen(size.rows, size.columns);
    // The prompt on the last row but one: the screen scrolls to make room.
    screen.put(4, "$ list files");
    Toast toast;
    screen.write(toast.show("one two three four five six seven eight nine ten eleven", size, {}, kToastLifetime, 3));
    EXPECT_EQ(screen.row(2), "$ list files");
    EXPECT_EQ(screen.row(3), "  one two three");
    EXPECT_EQ(screen.row(4), "  four five six");
    EXPECT_EQ(screen.row(5), "  seven eight nine") << "what is beyond three rows is not shown";
    EXPECT_EQ(screen.cursor_row(), 2U);
    EXPECT_EQ(screen.cursor_column(), 12U);
    screen.write(toast.dismiss());
    for (std::size_t row = 3; row < size.rows; ++row)
    {
        EXPECT_EQ(screen.row(row), "") << row;
    }
    EXPECT_EQ(screen.row(2), "$ list files");
}

// With rows below that are not the toast's, such as the shelf's, only its own are cleared.
TEST(Toast, DismissingSeveralRowsLeavesTheReservedRowsBelow)
{
    constexpr WindowSize size{.rows = 6, .columns = 20};
    Screen screen(size.rows, size.columns);
    screen.put(3, "shelf");
    screen.put(0, "$ x");
    Toast toast;
    toast.set_rows_below_reserved(true);
    screen.write(toast.show("one two three four five", size, {}, kToastLifetime, 2));
    EXPECT_EQ(screen.row(1), "  one two three");
    EXPECT_EQ(screen.row(2), "  four five");
    screen.write(toast.dismiss());
    EXPECT_EQ(screen.row(1), "");
    EXPECT_EQ(screen.row(2), "");
    EXPECT_EQ(screen.row(3), "shelf");
}

} // namespace
