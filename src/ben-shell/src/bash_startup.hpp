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
#include "transcript_view.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace ben::shell
{

// The shell Ben runs, found on `PATH`. Its version is checked before it is started.
inline constexpr std::string_view kBash = "bash";

// The environment variable that tells bash where the command pipe is.
inline constexpr std::string_view kCommandPipeEnvVar = "BEN_COMMAND_FIFO";

// The environment variable that gives bash the colour of Ben's prompt mark, as SGR
// parameters: digits and `;`, or empty for no colour.
inline constexpr std::string_view kHintStyleEnvVar = "BEN_HINT_SGR";

// The environment variable that tells bash which key is the AI shortcut, in readline's
// notation from `kAiShortcuts`, such as `\C-]`. Bash binds its safety binding for that key,
// and checks it for conflicts.
inline constexpr std::string_view kAiShortcutEnvVar = "BEN_AI_SHORTCUT";

// The environment variable with the shortcut's name, such as `Ctrl+]`, for bash's message
// about a conflict.
inline constexpr std::string_view kAiShortcutNameEnvVar = "BEN_AI_SHORTCUT_NAME";

// The environment variable that tells bash to bind the AI shelf's focus key to nothing, in
// readline's notation. Set only while the shelf is on; bash keeps a binding of the user's own.
inline constexpr std::string_view kFocusKeyEnvVar = "BEN_FOCUS_KEY";
inline constexpr std::string_view kFocusKeyNameEnvVar = "BEN_FOCUS_KEY_NAME";

// The SGR parameters for `color` on the terminal of `command`, judged from its environment:
//   - none if `NO_COLOR` is set and not empty, or `TERM` is unset, empty or `dumb`;
//   - 24-bit colour, `38;2;R;G;B`, if `COLORTERM` is `truecolor` or `24bit`;
//   - the nearest of the 256 colours, `38;5;N`, if `TERM` names a 256-colour terminal;
//   - otherwise `90`, the grey of 16-colour terminals.
[[nodiscard]] std::string hint_style(Rgb color, const ChildCommand& command);

// The SGR parameters of the shelf's separator on the terminal of `command`, as `hint_style`
// judges it: grey with bash focus, `focus_color` with shelf focus. A 16-colour terminal has
// its grey and its yellow.
[[nodiscard]] SeparatorColors separator_colors(Rgb focus_color, const ChildCommand& command);

// Keeps Ben's own settings out of bash's environment. With Anthropic selected, bash does
// not inherit `ANTHROPIC_API_KEY` either, so programs run in the shell never get an API key
// from Ben, wherever Ben's own key is kept.
void bash_environment(ChildCommand& command, const ChatSettings& settings);

// The command that starts bash with the integration script `script`, the command pipe
// `pipe` and the token file `token_file`, in this process's current directory. If that
// directory cannot be read, for example because it was deleted, bash starts in the home
// directory. The prompt mark's colour is passed in
// `BEN_HINT_SGR`, from `settings.hint_color` and `hint_style`. The nested-session marker,
// `kActiveSessionEnvVar`, is set to `1`, replacing any inherited value. With `shelf`, the AI
// shelf's focus key is named in `kFocusKeyEnvVar`.
[[nodiscard]] ChildCommand bash_command(
    const std::filesystem::path& script,
    const std::filesystem::path& pipe,
    const std::filesystem::path& token_file,
    const ChatSettings& settings,
    bool shelf = false);

} // namespace ben::shell
