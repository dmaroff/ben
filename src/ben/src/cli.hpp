// Ben's command line: `ben`, `ben get <property>`, `ben set <property> [value]`,
// `ben fingerprint` and `ben --help`. Private to the `ben` program.
//
// Only plain `ben` will start bash, and only once it is set up (CFG-1): with a setting
// missing, it runs Ben Setup on a terminal (setup.hpp), or otherwise names what is missing.
// The others work whatever the state of the settings, and `--help` and `fingerprint` never
// read them.
//
// `provider` and `default-model` are kept in the settings file (config.hpp). `api-key` is
// kept in the OS credential store (CFG-5): it is typed only at a prompt that does not show
// it, never given on the command line, and `get` only says whether it is set.

#pragma once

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
    "  ben set <property> [value]   Save a setting.\n"
    "  ben set <property>           Save a setting without a value, Ben asks for it (useful for sensitive "
    "information).\n"
    "  ben fingerprint              Print the machine details sent with each AI request.\n"
    "  ben --help                   Show this help.\n"
    "\n"
    "Properties:\n"
    "  provider        Who answers in Chat: anthropic, or local (a stand-in for testing,\n"
    "                  which needs no API key).\n"
    "  default-model   The Anthropic model ID, for example claude-haiku-5-5.\n"
    "  api-key         Your Anthropic API key, kept in the OS credential store, never in\n"
    "                  the settings file. `ben set api-key` asks for it without showing\n"
    "                  what you type. `ben get api-key` prints <Not Set>, or <Set> with\n"
    "                  the key's last four characters, for example <Set> (ends in a7K2).\n"
    "\n"
    "The first time you run `ben` in a terminal, Ben Setup asks you to choose a provider,\n"
    "enter your API key and choose a model, tests them with one short request, and saves\n"
    "them. Without a terminal, run `ben set api-key` and `ben set default-model <model-id>`\n"
    "first.\n"
    "\n"
    "Settings are saved in $XDG_CONFIG_HOME/ben/settings.toml (TOML), by default\n"
    "~/.config/ben/settings.toml.\n";

// What a launch reports when the key or the model is missing.
inline constexpr std::string_view kKeyNotSet = "API key is not set. Run `ben set api-key` to configure it.";
inline constexpr std::string_view kModelNotSet =
    "default model is not set. Run `ben set default-model <model-id>` to configure it.";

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
    command::GetApiKey,
    command::SetApiKey>;

// Reads the arguments after the program's name. The error is the message to show.
[[nodiscard]] std::expected<Command, std::string> parse(const std::vector<std::string>& arguments);

// The settings for a launch, or what to tell the user instead: a broken settings file, or
// each missing setting, with the command that sets it up. The `local` provider needs no
// key, so the credential store is not read for it.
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

// Runs `get` or `set` on the settings file at `path`, with `input` for a value Ben asks for.
// Returns the exit status. The other commands are the caller's, and give 0 here.
[[nodiscard]] int configure(
    const Command& command,
    const std::filesystem::path& path,
    std::istream& input,
    std::ostream& output,
    std::ostream& errors);

} // namespace ben::app
