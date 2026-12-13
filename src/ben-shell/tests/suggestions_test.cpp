// Each command of a reply is checked as a `CommandLine` before it may be offered (AIR-6,
// TEST-42). Nothing is placed or run here.

#include "suggestions.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace
{

using ben::ai::command_reply::Success;
using ben::shell::CommandLine;
using ben::shell::placeable_suggestions;
using ben::shell::Suggestion;

Suggestion suggestion(const std::string& command, const std::string& description)
{
    return Suggestion{.command = CommandLine::create(command).value(), .description = description};
}

TEST(PlaceableSuggestions, KeepsCommandsThatPassInTheirOrder)
{
    const Success success{
        .commands =
            {
                {.command = "ls -lS", .description = "List files, largest first"},
                {.command = "du -sh -- * | sort -h", .description = "Sizes, smallest first"},
            },
    };
    EXPECT_EQ(
        placeable_suggestions(success), (std::vector<Suggestion>{
                                            suggestion("ls -lS", "List files, largest first"),
                                            suggestion("du -sh -- * | sort -h", "Sizes, smallest first"),
                                        }));
}

TEST(PlaceableSuggestions, ACommandThatFailsIsDroppedAndDoesNotCount)
{
    const Success success{
        .commands =
            {
                // A line break would submit the line: never offered.
                {.command = "ls\nrm -rf ~", .description = "Two lines"},
                {.command = "pwd", .description = "Show the directory"},
                // An escape sequence would change what is shown.
                {.command = "echo \x1b[2Jhi", .description = "Escape"},
                // Not UTF-8.
                {.command = "echo \xff", .description = "Bad bytes"},
                // Longer than a command line may be.
                {.command = "echo " + std::string(ben::shell::kMaxCommandLineBytes, 'x'), .description = "Long"},
                {.command = "date", .description = "Show the date"},
            },
    };
    EXPECT_EQ(
        placeable_suggestions(success), (std::vector<Suggestion>{
                                            suggestion("pwd", "Show the directory"),
                                            suggestion("date", "Show the date"),
                                        }));
}

TEST(PlaceableSuggestions, NoneLeftWhenEveryCommandFails)
{
    const Success success{.commands = {{.command = "a\tb\x07", .description = "Bell"}}};
    EXPECT_TRUE(placeable_suggestions(success).empty());
}

} // namespace
