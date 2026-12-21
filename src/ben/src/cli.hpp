// Ben's command line: `ben`, `ben get <property>`, `ben set <property> [value]`,
// `ben unset <property>`, `ben fingerprint` and `ben --help`. Private to the `ben` program.
//
// Only plain `ben` will start bash, never inside a shell another Ben started (SH-12), and
// only once every required setting is in place and valid (CFG-1, D-39): `provider`,
// `default-model`, `ai-shortcut`, and the API key unless the provider is `local`. Nothing
// missing is taken to have a default. With a setting missing,
// plain `ben` runs Ben Setup on a terminal (setup.hpp), or otherwise names what is missing;
// an existing file without `ai-shortcut` is reported first, even on a terminal. The others
// work whatever the state of the settings, and `--help` and `fingerprint` never read them.
//
// `provider`, `default-model` and `ai-shortcut` are kept in the settings file (config.hpp), and so is the
// optional `review-editor`, the one setting `ben unset` can clear. `api-key` is
// kept in the OS credential store (CFG-5): it is typed only at a prompt that does not show
// it, never given on the command line, and `get` only says whether it is set.

#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "ben/shell/chat_settings.hpp"
#include "config.hpp"
#include "credentials.hpp"
#include "secret_prompt.hpp"
#include "terminal_menu.hpp"

namespace ben::app
{

// Exit status for an error while reading or saving settings.
inline constexpr int kExitError = 1;
// Exit status for a command line Ben does not understand.
inline constexpr int kExitUsage = 2;

inline constexpr std::string_view kHelp =
    "Ben: an AI-assisted command-line session companion. AI-assisted. Human-controlled.\n"
    "\n"
    "Usage:\n"
    "  ben                          Start a Bash session with Ben. The first time, Ben Setup\n"
    "                               asks for the provider, API key and model.\n"
    "  ben get <property>           Print a saved setting, or <Not Set>.\n"
    "  ben set <property> [value]   Save a setting. Without a value, Ben asks for it (useful\n"
    "                               for sensitive information).\n"
    "  ben unset <property>         Remove an optional saved setting (review-editor).\n"
    "  ben fingerprint              Print the machine details sent with each AI request.\n"
    "  ben --help                   Show this help.\n"
    "\n"
    "Required settings (Ben does not start while one is missing or invalid):\n"
    "  provider        Who answers: anthropic, or local (a stand-in for testing, which\n"
    "                  needs no API key). Set with `ben set provider anthropic`.\n"
    "  default-model   The Anthropic model ID, for example claude-haiku-5-5. Set with\n"
    "                  `ben set default-model <model-id>`.\n"
    "  ai-shortcut     The key that turns the request on the Bash line into a command:\n"
    "                  Ctrl+] (the default), Ctrl+Space, Ctrl+^, or F2 to F9. On a\n"
    "                  terminal, `ben set ai-shortcut` offers them in a menu.\n"
    "  api-key         Your Anthropic API key (not needed for local), kept in the OS\n"
    "                  credential store, never in the settings file. `ben set api-key`\n"
    "                  asks for it without showing what you type. `ben get api-key`\n"
    "                  prints <Not Set>, or <Set> with the key's last four characters,\n"
    "                  for example <Set> (ends in a7K2).\n"
    "\n"
    "Optional settings:\n"
    "  review-editor             The editor Review opens the text to be sent in, with its\n"
    "                            arguments, for example `vim` or `code --wait`. It comes\n"
    "                            before $VISUAL, $EDITOR, nano and vi, and is never\n"
    "                            replaced by one of them: if it cannot be run, Review says\n"
    "                            so. Set with `ben set review-editor \"code --wait\"`,\n"
    "                            remove with `ben unset review-editor`.\n"
    "\n"
    "Optional settings, edited in the file:\n"
    "  [appearance] hint_color   The colour of Ben's prompt mark, as #RRGGBB. Default\n"
    "                            #788A9B.\n"
    "  [appearance] shelf_focus_color\n"
    "                            The colour of the AI shelf's separator while the shelf\n"
    "                            has focus, as #RRGGBB. Default #C5A344.\n"
    "  focus-shortcut            The key that moves the focus between Bash and the AI\n"
    "                            shelf: F2, F3, F4, F7 (the default), F8, F9 or Ctrl+^,\n"
    "                            never the AI shortcut.\n"
    "  shelf-dismiss-key         The letter that closes the shelf while it has focus.\n"
    "                            Default q.\n"
    "  shelf-height              The shelf's rows, its separator and header included:\n"
    "                            at least 3, by default 10.\n"
    "  conversation-limit        The most exchanges one troubleshooting conversation may\n"
    "                            hold, 1 to 1000. Default 100.\n"
    "  command-insert-delay-ms   Milliseconds for each character of a command Ben puts on\n"
    "                            the line, 0 to 1000; 0 shows it at once. Default 15.\n"
    "\n"
    "The first time you run `ben` in a terminal, Ben Setup asks you to choose a provider,\n"
    "enter your API key and choose a model, tests them with one short request, and saves\n"
    "them, with ai-shortcut = \"Ctrl+]\". Without a terminal, run the `ben set` commands\n"
    "above first.\n"
    "\n"
    "Settings are saved in $XDG_CONFIG_HOME/ben/settings.toml (TOML), by default\n"
    "~/.config/ben/settings.toml.\n";

// What plain `ben` reports, with `ben: ` in front, inside a shell another Ben started (SH-12).
inline constexpr std::string_view kNestedSession = "Nested Ben sessions are not supported.";

// Whether `marker`, the value of `ben::shell::kActiveSessionEnvVar` in this process's
// environment (empty when unset), says that this process runs inside a shell Ben started.
// Only the exact value `1` does (SH-12).
[[nodiscard]] bool inside_ben_session(std::optional<std::string_view> marker);

// What a launch reports when the key, the provider or the model is missing.
inline constexpr std::string_view kKeyNotSet = "API key is not set. Run `ben set api-key` to configure it.";
inline constexpr std::string_view kProviderNotSet =
    "provider is not set. Run `ben set provider anthropic` to configure it.";
inline constexpr std::string_view kModelNotSet =
    "default model is not set. Run `ben set default-model <model-id>` to configure it.";

// What a launch, and Setup before it asks anything, report when the settings file at `path`
// exists but does not name the AI shortcut (D-39). Two lines; the caller adds `ben: `.
[[nodiscard]] std::string missing_ai_shortcut(const std::filesystem::path& path);

// The alternatives of `Command`: what the command line asks for.
namespace command
{

// Start bash with Ben.
struct Launch
{
    bool operator==(const Launch&) const = default;
};

struct Help
{
    bool operator==(const Help&) const = default;
};

// Print the machine fingerprint (D-36).
struct Fingerprint
{
    bool operator==(const Fingerprint&) const = default;
};

struct Get
{
    Property property;

    bool operator==(const Get&) const = default;
};

// Remove an optional setting from the file.
struct Unset
{
    Property property;

    bool operator==(const Unset&) const = default;
};

// `value` is empty when Ben should ask for it.
struct Set
{
    Property property;
    std::optional<std::string> value;

    bool operator==(const Set&) const = default;
};

struct GetApiKey
{
    bool operator==(const GetApiKey&) const = default;
};

// Ask for the key without showing it.
struct SetApiKey
{
    bool operator==(const SetApiKey&) const = default;
};

} // namespace command

using Command = std::variant<
    command::Launch,
    command::Help,
    command::Fingerprint,
    command::Get,
    command::Set,
    command::Unset,
    command::GetApiKey,
    command::SetApiKey>;

// Reads the arguments after the program's name. The error is the message to show.
[[nodiscard]] std::expected<Command, std::string> parse(const std::vector<std::string>& arguments);

// The settings for a launch, or what to tell the user instead: a broken settings file, or
// each missing required setting, with the command that sets it up. The key is read only for
// the `anthropic` provider: `local` needs none, and with no provider there is nothing to
// know it is for.
[[nodiscard]] std::expected<ben::shell::ChatSettings, std::vector<std::string>> launch_settings(
    const std::expected<std::filesystem::path, ConfigError>& path,
    const KeyStore& store);

// Starts the shell session with the settings, as `ben::shell::run` does. The error is the
// message for the user. A parameter of `launch`, so tests can stand in for the shell.
using ShellStarter = std::function<std::expected<void, std::string>(const ben::shell::ChatSettings&)>;

// Plain `ben`: checks the settings as `launch_settings` does and reports each problem, so
// bash never starts without them (CFG-1). Then starts the shell with `start_shell`, and
// reports its error, if any. Returns the exit status.
[[nodiscard]] int launch(
    const std::expected<std::filesystem::path, ConfigError>& path,
    const KeyStore& store,
    const ShellStarter& start_shell,
    std::ostream& errors);

// Starts the shell with `settings` and reports its error, if any. Returns the exit status.
[[nodiscard]] int start_session(
    const ben::shell::ChatSettings& settings,
    const ShellStarter& start_shell,
    std::ostream& errors);

// `ben fingerprint`: prints this machine's fingerprint, formatted exactly as a request sends
// it (FP-5, D-36). It reads no settings, starts no program and sends nothing. No Bash is
// running to report its version, so the Bash version is `unknown`. Returns the exit status.
[[nodiscard]] int show_fingerprint(std::ostream& output);

// `ben get api-key`: whether a key is saved, and at most its last four characters, so the
// user can tell which key it is. Never the whole key.
[[nodiscard]] int get_api_key(const KeyStore& store, std::ostream& output, std::ostream& errors);

// Asks for the key; in the program, `read_hidden`.
using KeyReader = std::function<std::expected<Outcome, std::string>()>;

// `ben set api-key`: saves the key `read_key` asks for. The store is checked first, so a
// key is never typed for nothing. A cancelled prompt saves nothing; after a signal, the exit
// status is the usual 128 plus its number.
[[nodiscard]] int set_api_key(KeyStore& store, const KeyReader& read_key, std::ostream& output, std::ostream& errors);

// Shows a menu and waits for a choice; in the program, `choose` (terminal_menu.hpp).
using MenuChooser = std::function<std::expected<MenuResult, std::string>(
    std::string_view title,
    const std::vector<std::string>& labels,
    std::size_t selected,
    EscapeLabel escape)>;

// The first menu of `ben set ai-shortcut` without a value: `Use default (Ctrl+])`, named
// from `ben::shell::kDefaultAiShortcut`, and this.
[[nodiscard]] std::string use_default_shortcut_label();
inline constexpr std::string_view kChooseAnotherShortcut = "Choose another shortcut...";

// `ben set ai-shortcut` without a value, on a terminal (CFG-10, D-42). The title shows the
// saved shortcut, or `<Not Set>`. The first menu offers the default and "Choose another
// shortcut...", which lists every supported shortcut, the saved one highlighted and marked
// `(current)`. Enter saves the choice; Esc in the list goes back to the first menu, and Esc
// there, labelled Cancel, or `Ctrl+C`, saves nothing. The settings file is read before
// anything is shown, so a broken file is reported first, but a saved shortcut that is not
// supported, such as one removed from the list, is no error here, as this replaces it: the
// title shows it, `(currently "Alt+Enter", not supported)`, and the default is chosen first,
// as when none is saved. Returns the exit status.
[[nodiscard]] int choose_ai_shortcut(
    const std::filesystem::path& path,
    const MenuChooser& choose,
    std::ostream& output,
    std::ostream& errors);

// Runs `get`, `set` or `unset` on the settings file at `path`, with `input` for a value Ben asks for.
// `set` and `unset` replace or remove a saved value that is invalid, such as a shortcut no longer
// supported; `unset` of a setting that is not saved changes nothing, not even a missing file;
// any other problem in the file is reported, and nothing is saved. Returns the exit status.
// The other commands are the caller's, and give 0 here.
[[nodiscard]] int configure(
    const Command& command,
    const std::filesystem::path& path,
    std::istream& input,
    std::ostream& output,
    std::ostream& errors);

} // namespace ben::app
