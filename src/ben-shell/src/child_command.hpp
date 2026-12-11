// What to start in the PTY: the program, its arguments, its environment and its working
// directory. Private to ben-shell.
//
// Plain data with a few helpers. `ShellSession::spawn` turns it into a process: it looks
// the program up on the command's own `PATH` and chooses the directory with
// `resolve_directory`.

#pragma once

#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell
{

struct ChildCommand
{
    // The program as given, such as `bash`. Also the child's `argv[0]`.
    std::string program;
    // The arguments after `argv[0]`.
    std::vector<std::string> arguments;
    // The child's whole environment, by name.
    std::map<std::string, std::string, std::less<>> environment;
    // Where the child starts. Without one, or if it is not a directory, the child starts in
    // the home directory.
    std::optional<std::filesystem::path> directory;

    // A command for `program` with this process's environment. `SHELL` is added if it is
    // missing: the user's login shell, if it is executable, otherwise `/bin/sh`.
    [[nodiscard]] static ChildCommand inherit(std::string program);

    // The value of `name` in the child's environment, if set.
    [[nodiscard]] std::optional<std::string_view> environment_value(std::string_view name) const;
};

// Where the child starts: `directory` if it is a directory, otherwise the child's `HOME`,
// otherwise the account's home directory, otherwise `/`.
[[nodiscard]] std::filesystem::path resolve_directory(const ChildCommand& command);

// The file to execute for `command`: `program` itself if it is absolute, `directory`/`program`
// if it starts with `.` or `..`, otherwise the first executable match in the child's `PATH`,
// with relative entries taken from `directory`. The error says why nothing could be started.
[[nodiscard]] std::expected<std::filesystem::path, std::string> resolve_executable(
    const ChildCommand& command,
    const std::filesystem::path& directory);

} // namespace ben::shell
