// How Ben starts bash: the command line, the environment and the directory. Private to
// ben-shell.
//
// Bash is started with `--init-file <integration script>`, so the script runs instead of
// `~/.bashrc` and reads it itself. Bash learns where the command pipe and the token file
// are from the environment. The integration script removes those variables before
// `~/.bashrc` runs.

#pragma once

#include "ben/shell/chat_settings.hpp"
#include "child_command.hpp"

#include <filesystem>
#include <string_view>

namespace ben::shell
{

// The shell Ben runs, found on `PATH`. Its version is checked before it is started.
inline constexpr std::string_view kBash = "bash";

// The environment variable that tells bash where the command pipe is.
inline constexpr std::string_view kCommandPipeEnvVar = "BEN_COMMAND_FIFO";

// Keeps Ben's own settings out of bash's environment. With Anthropic selected, bash does
// not inherit `ANTHROPIC_API_KEY` either, so programs run in the shell never get an API key
// from Ben, wherever Ben's own key is kept.
void bash_environment(ChildCommand& command, const ChatSettings& settings);

// The command that starts bash with the integration script `script`, the command pipe
// `pipe` and the token file `token_file`, in this process's current directory. If that
// directory cannot be read, for example because it was deleted, bash starts in the home
// directory. Bash is asked to bind the activation key only if `chat_preview` is set; an
// inherited `BEN_ACTIVATION` is never passed on.
[[nodiscard]] ChildCommand bash_command(const std::filesystem::path& script, const std::filesystem::path& pipe,
                                        const std::filesystem::path& token_file, const ChatSettings& settings,
                                        bool chat_preview);

} // namespace ben::shell
