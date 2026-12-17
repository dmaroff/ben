// The command of a reply is checked as a `CommandLine` before it may be offered (AIR-6,
// TEST-42). Nothing is placed or run here.

#include "suggestions.hpp"

#include <gtest/gtest.h>

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{

using ben::ai::command_reply::Success;
using ben::shell::CommandLine;
using ben::shell::CommandLineError;
using ben::shell::has_execution_key;
using ben::shell::is_execution_key;
using ben::shell::placeable_suggestion;
using ben::shell::rejection_reason;
using ben::shell::Suggestion;
using ben::shell::without_execution_keys;

Suggestion suggestion(const std::string& command, const std::string& description)
{
    return Suggestion{.command = CommandLine::create(command).value(), .description = description};
}

Success success_with(std::string command, std::string description)
{
    return Success{.suggestion = {.command = std::move(command), .description = std::move(description)}};
}

TEST(PlaceableSuggestions, ACommandThatPassesIsKeptWithItsDescription)
{
    const auto placeable = placeable_suggestion(success_with("du -sh -- * | sort -h", "Sizes, smallest first"));
    ASSERT_TRUE(placeable);
    EXPECT_EQ(*placeable, suggestion("du -sh -- * | sort -h", "Sizes, smallest first"));
}

// Why it could not be placed (CMD-6). A line break would submit the line, and an escape
// sequence would change what is shown: neither is ever offered.
TEST(PlaceableSuggestions, ACommandThatFailsGivesWhy)
{
    EXPECT_FALSE(placeable_suggestion(success_with("ls\nrm -rf ~", "Two lines")));
    EXPECT_FALSE(placeable_suggestion(success_with("echo \x1b[2Jhi", "Escape")));
    EXPECT_FALSE(placeable_suggestion(success_with("echo " + std::string(ben::shell::kMaxCommandLineBytes, 'x'), "L")));
    const auto invalid = placeable_suggestion(success_with("echo \xff", "Bad bytes"));
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error(), CommandLineError(ben::shell::command_line_error::InvalidUtf8{.offset = 5}));
}

TEST(PlaceableSuggestions, EachRejectionHasAShortReasonThatNeverQuotesTheCommand)
{
    const std::pair<std::string, std::string_view> cases[] = {
        {"", "is empty"},
        {"   ", "is empty"},
        {"echo " + std::string(ben::shell::kMaxCommandLineBytes, 'x'), "is too long for the command line"},
        {"ls\nrm", "is split over several lines"},
        {"ls\rrm", "is split over several lines"},
        {"ls\u2028rm", "is split over several lines"},
        {"ls\u2029rm", "is split over several lines"},
        {"ls\u0085rm", "is split over several lines"},
        {"ls\tx", "contains a control character"},
        {"echo \x1b[2J", "contains a control character"},
        {"ls\x7f", "contains a control character"},
        {"ls\u009bx", "contains a control character"},
        {"echo \u202egnp.exe", "contains an invisible formatting character"},
        {"echo \ufeffx", "contains an invisible formatting character"},
        {"echo \xff", "is not valid text"},
    };
    for (const auto& [command, reason] : cases)
    {
        const auto created = CommandLine::create(command);
        ASSERT_FALSE(created) << ::testing::PrintToString(command);
        EXPECT_EQ(rejection_reason(created.error()), reason) << ::testing::PrintToString(command);
    }
}

} // namespace

// Suggestion mode's decisions (SUG-2 to SUG-5, TEST-38).

namespace
{

using ben::shell::Charset;
using ben::shell::cycle_direction;
using ben::shell::CycleDirection;
using ben::shell::indicator_text;
using ben::shell::only_cursor_movement;
using ben::shell::readline::EditingMode;

TEST(SuggestionMode, OnlyCtrlUpAndCtrlDownAloneInTheirReadCycle)
{
    EXPECT_EQ(cycle_direction("\x1b[1;5B"), CycleDirection::Next);
    EXPECT_EQ(cycle_direction("\x1b[1;5A"), CycleDirection::Previous);
    for (const std::string_view other :
         {"", "\x1b[B", "\x1b[A", "\x1bOB", "\x1b[1;5C", "\x1b[1;5D", "\x1b[1;3B", "\x1b[1;5B\x1b[1;5B", "a\x1b[1;5B",
          "\x1b[1;5", "\x1bOb"})
    {
        EXPECT_EQ(cycle_direction(other), std::nullopt) << ::testing::PrintToString(other);
    }
}

TEST(SuggestionMode, CursorMovementIsKnownByItsKeysInEachMode)
{
    // In every mode: Left, Right, Ctrl+Left, Ctrl+Right, Home and End, in their forms.
    for (const EditingMode mode : {EditingMode::Emacs, EditingMode::Vi})
    {
        for (const std::string_view key :
             {"\x1b[D", "\x1bOD", "\x1b[C", "\x1bOC", "\x1b[1;5D", "\x1b[1;5C", "\x1b[H", "\x1bOH", "\x1b[1~",
              "\x1b[7~", "\x1b[F", "\x1bOF", "\x1b[4~", "\x1b[8~", "\x1b[D\x1b[D\x1b[C"})
        {
            EXPECT_TRUE(only_cursor_movement(key, mode)) << ::testing::PrintToString(key);
        }
    }
    // In emacs only: C-a, C-e, C-b, C-f, M-b and M-f.
    for (const std::string_view key : {"\x01", "\x05", "\x02", "\x06", "\033b", "\033f", "\x01\033f"})
    {
        EXPECT_TRUE(only_cursor_movement(key, EditingMode::Emacs)) << ::testing::PrintToString(key);
        EXPECT_FALSE(only_cursor_movement(key, EditingMode::Vi)) << ::testing::PrintToString(key);
    }
    // Anything that may edit, or move through history, or a key with more after it.
    for (const EditingMode mode : {EditingMode::Emacs, EditingMode::Vi})
    {
        for (const std::string_view key :
             {"", "a", "h", "0", "\x7f", "\x08", "\r", "\x1b", "\x1b[A", "\x1b[B", "\x1b[3~", "\x1b[Dx", "\x1b[1;5B",
              "\033d", "\x15", "\x1b[200~"})
        {
            EXPECT_FALSE(only_cursor_movement(key, mode)) << ::testing::PrintToString(key);
        }
    }
}

TEST(SuggestionMode, TheLineBeneathACommandNamesTheConfiguredShortcut)
{
    EXPECT_EQ(indicator_text("Ctrl+]", Charset::Utf8), "Ctrl+] shows your request · or add a correction, then Ctrl+]");
    EXPECT_EQ(
        indicator_text("Ctrl+Space", Charset::Ascii),
        "Ctrl+Space shows your request - or add a correction, then Ctrl+Space");
}

} // namespace

namespace
{

using ben::shell::readline::EditingMode;
using ben::shell::readline::PasteTracker;

// D-28: the keys that run the line by readline's default bindings, measured on bash 5.3.
TEST(ExecutionKeys, EnterAndCtrlJInEveryModeCtrlOInEmacsOnly)
{
    for (const EditingMode mode : {EditingMode::Emacs, EditingMode::Vi})
    {
        EXPECT_TRUE(is_execution_key('\r', mode));
        EXPECT_TRUE(is_execution_key('\n', mode));
        for (const char other : {'a', ' ', '\x1b', '\x03', '\x0e', '\x10', '\x18', '\x1d'})
        {
            EXPECT_FALSE(is_execution_key(other, mode)) << static_cast<int>(other);
        }
    }
    // operate-and-get-next in emacs; self-insert in vi insert mode, unbound in vi command mode.
    EXPECT_TRUE(is_execution_key('\x0f', EditingMode::Emacs));
    EXPECT_FALSE(is_execution_key('\x0f', EditingMode::Vi));
    EXPECT_TRUE(has_execution_key("ls\x0f", EditingMode::Emacs));
    EXPECT_FALSE(has_execution_key("ls\x0f", EditingMode::Vi));
    EXPECT_TRUE(has_execution_key("\x1b[200~a\nb\x1b[201~", EditingMode::Vi)) << "a paste included";
    EXPECT_FALSE(has_execution_key("ls -l", EditingMode::Emacs));
}

TEST(ExecutionKeys, RemovedOutsideAPasteAndKeptInsideOne)
{
    EXPECT_EQ(without_execution_keys("\r a\n\017b", PasteTracker{}, EditingMode::Emacs), " ab");
    EXPECT_EQ(without_execution_keys("\r a\n\017b", PasteTracker{}, EditingMode::Vi), " a\017b");
    EXPECT_EQ(
        without_execution_keys("x\x1b[200~a\nb\x0f\x1b[201~\r", PasteTracker{}, EditingMode::Emacs),
        "x\x1b[200~a\nb\x0f\x1b[201~");
    // A paste that began before these bytes.
    PasteTracker pasting;
    pasting.observe("\x1b[200~");
    EXPECT_EQ(without_execution_keys("a\nb\x1b[201~\r", pasting, EditingMode::Emacs), "a\nb\x1b[201~");
}

} // namespace

// What makes a line a refinement, and what ends Ben's ownership of a command (SUG-13).

namespace
{

using ben::shell::correction_of;
using ben::shell::leaves_the_line;
using ben::shell::readline::PasteTracker;

TEST(Refinement, ACorrectionIsTheCommandThenASpaceThenText)
{
    EXPECT_EQ(correction_of("ls -l and hidden", "ls -l"), "and hidden");
    EXPECT_EQ(correction_of("ls -l  twice spaced ", "ls -l"), " twice spaced ");
    for (const std::string_view line :
         {"", "ls -l", "ls -l ", "ls -l    ", "ls -la more", "ls -lmore", "ls -l\tmore", "ls more", " ls -l more",
          "LS -L more"})
    {
        EXPECT_EQ(correction_of(line, "ls -l"), std::nullopt) << ::testing::PrintToString(line);
    }
    EXPECT_EQ(correction_of(" more", ""), std::nullopt) << "no command is owned";
}

TEST(Refinement, HistoryAndLineClearingKeysLeaveTheLine)
{
    for (const std::string_view key :
         {"\x1b[A", "\x1bOA", "\x1b[B", "\x1bOB", "\x1b[5~", "\x1b[6~", "\x10", "\x0e", "\x12", "\x13", "\x15", "\x0b",
          "\x1bp", "\x1bn", "\x1b<", "\x1b>", "more\x15", "\x1b[200~x\x1b[201~\x15"})
    {
        EXPECT_TRUE(leaves_the_line(key, PasteTracker{})) << ::testing::PrintToString(key);
    }
    for (const std::string_view key :
         {"", " and hidden", "\x1b[D", "\x1b[C", "\x1b[H", "\x1b[F", "\x1b[1;5D", "\x7f", "\x08", "\t", "\r", "\x01",
          "\x05", "\x17", "\x1b", "\x1b[200~a\x15\x1b[A\x1b[201~"})
    {
        EXPECT_FALSE(leaves_the_line(key, PasteTracker{})) << ::testing::PrintToString(key);
    }
    // A paste that began before these bytes.
    PasteTracker pasting;
    pasting.observe("\x1b[200~");
    EXPECT_FALSE(leaves_the_line("\x15\x1b[201~", pasting));
}

} // namespace
