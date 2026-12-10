#include "child_command.hpp"

#include <gtest/gtest.h>

#include <sys/stat.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "session_dir.hpp"

namespace
{

using ben::shell::ChildCommand;
using ben::shell::resolve_directory;
using ben::shell::resolve_executable;
namespace fs = std::filesystem;

// Creates `path` with `mode`.
void make_file(const fs::path& path, mode_t mode)
{
    std::ofstream(path) << "#!/bin/sh\n";
    ::chmod(path.c_str(), mode);
}

TEST(ChildCommand, InheritsTheEnvironment)
{
    ::setenv("BEN_TEST_INHERITED", "a=b", 1);
    const ChildCommand command = ChildCommand::inherit("bash");
    ::unsetenv("BEN_TEST_INHERITED");
    EXPECT_EQ(command.program, "bash");
    EXPECT_EQ(command.environment_value("BEN_TEST_INHERITED"), "a=b");
    EXPECT_EQ(command.environment_value("HOME"), std::getenv("HOME"));
}

TEST(ChildCommand, KeepsTheInheritedShellOrAddsOne)
{
    const char* original = std::getenv("SHELL");
    const std::string saved = original != nullptr ? original : "";

    ::setenv("SHELL", "/not/executable", 1);
    EXPECT_EQ(ChildCommand::inherit("bash").environment_value("SHELL"), "/not/executable");

    ::unsetenv("SHELL");
    const ChildCommand command = ChildCommand::inherit("bash");
    const std::optional<std::string_view> added = command.environment_value("SHELL");
    ASSERT_TRUE(added.has_value());
    EXPECT_EQ(::access(std::string(*added).c_str(), X_OK), 0) << *added;

    if (original != nullptr)
    {
        ::setenv("SHELL", saved.c_str(), 1);
    }
}

TEST(ChildCommand, StartsInItsDirectoryOrTheHomeDirectory)
{
    const ben::shell::SessionDir dir = ben::shell::SessionDir::create().value();
    ChildCommand command;
    command.program = "bash";
    command.directory = dir.path();
    command.environment["HOME"] = "/home-from-the-environment";
    EXPECT_EQ(resolve_directory(command), dir.path());

    command.directory = dir.path() / "absent";
    EXPECT_EQ(resolve_directory(command), "/home-from-the-environment");

    command.directory.reset();
    EXPECT_EQ(resolve_directory(command), "/home-from-the-environment");

    command.environment.erase("HOME");
    EXPECT_FALSE(resolve_directory(command).empty());
}

TEST(ChildCommand, FindsTheProgramOnItsOwnPath)
{
    const ben::shell::SessionDir dir = ben::shell::SessionDir::create().value();
    fs::create_directory(dir.path() / "first");
    fs::create_directory(dir.path() / "second");
    fs::create_directory(dir.path() / "first" / "tool");
    make_file(dir.path() / "second" / "tool", 0600);
    fs::create_directory(dir.path() / "third");
    make_file(dir.path() / "third" / "tool", 0700);

    ChildCommand command;
    command.program = "tool";
    command.environment["PATH"] = "first:" + (dir.path() / "second").string() + ":third";
    EXPECT_EQ(resolve_executable(command, dir.path()), dir.path() / "third" / "tool");

    command.environment["PATH"] = "first:second";
    const auto missing = resolve_executable(command, dir.path());
    ASSERT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error(), "Unable to spawn tool because:\n" + (dir.path() / "first" / "tool").string() +
                                   " exists but is a directory.\n" + (dir.path() / "second" / "tool").string() +
                                   " exists but is not executable.\nNo viable candidates found in PATH "
                                   "\"first:second\"");

    command.environment.erase("PATH");
    EXPECT_EQ(resolve_executable(command, dir.path()).error(),
              "Unable to spawn tool because:\nUnable to resolve the PATH");
}

TEST(ChildCommand, TakesAPathWithADirectoryAsItIs)
{
    const ben::shell::SessionDir dir = ben::shell::SessionDir::create().value();
    make_file(dir.path() / "tool", 0700);

    ChildCommand command;
    command.program = (dir.path() / "tool").string();
    EXPECT_EQ(resolve_executable(command, "/"), dir.path() / "tool");

    command.program = "./tool";
    EXPECT_EQ(resolve_executable(command, dir.path()), dir.path() / "./tool");
    command.program = "./absent";
    EXPECT_EQ(resolve_executable(command, dir.path()).error(),
              "Unable to spawn " + (dir.path() / "./absent").string() + " because it does not exist");

    command.program = (dir.path() / "absent").string();
    EXPECT_EQ(resolve_executable(command, "/").error(),
              "Unable to spawn " + command.program +
                  " because it doesn't exist on the filesystem (ENOENT: No such file or directory)");
}

} // namespace
