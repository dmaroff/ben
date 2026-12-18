// First-run setup: the provider, the API key and the model, chosen on the terminal, tested
// with one small request, and saved only once that request works. Private to the `ben`
// program.
//
// The steps are: choose a provider (Anthropic, for now); use the saved key or type a new
// one, hidden; read the models the key may use; choose one, the saved model or the
// cheapest known one highlighted (model_choice.hpp); then "Testing selected model...". Esc
// goes back a step (in the key prompt, Enter with no key does), and from the first step
// cancels. `Ctrl+C` cancels setup, also while Ben waits for Anthropic. A failure says what
// went wrong and offers what can be done next: try again, choose another model, enter
// another key, or cancel.
//
// Nothing is saved before the test works. Then the provider and the model are saved in the
// settings file, if either changed, and after them the key, if a new one was typed. A failed
// save is reported as such, setup does not claim to have finished, and Ben does not start.
// Nothing saved before the failure is undone.
//
// `launch_or_set_up` is plain `ben`: it runs setup when settings are missing and a terminal
// can show it, then starts the shell with what setup tested.
//
// The terminal, the key prompt and Anthropic are reached through `SetupIo`, so tests can
// stand in for each of them.

#pragma once

#include "ben/anthropic.hpp"
#include "ben/shell/chat_settings.hpp"
#include "ben/shell/run.hpp"
#include "cli.hpp"
#include "config.hpp"
#include "credentials.hpp"
#include "secret_prompt.hpp"
#include "terminal_menu.hpp"

#include <expected>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ben::app
{

// `Ctrl+C`, or a signal, while Ben waited for the provider. `signal` is 0 for `Ctrl+C`.
struct Interrupted
{
    int signal = 0;

    bool operator==(const Interrupted&) const = default;
};

// The models the key may use, why there are none, or the wait was interrupted.
using ListedModels = std::variant<std::vector<ben::ai::ModelInfo>, ben::ai::ProviderError, Interrupted>;

// The test request worked.
struct Verified
{
    bool operator==(const Verified&) const = default;
};

// The test request worked, why it did not, or the wait was interrupted.
using Verification = std::variant<Verified, ben::ai::ProviderError, Interrupted>;

// Everything setup uses outside itself.
struct SetupIo
{
    // A menu; in Ben, `choose`.
    std::function<std::expected<MenuResult, std::string>(
        std::string_view title,
        const std::vector<std::string>& labels,
        std::size_t selected)>
        choose;
    // The hidden key prompt; in Ben, `read_hidden`.
    std::function<std::expected<Outcome, std::string>(std::string_view prompt)> read_key;
    // In Ben, `list_models_until_cancelled`.
    std::function<ListedModels(const ben::ai::ApiKey& key)> list_models;
    // In Ben, `verify_until_cancelled`.
    std::function<Verification(const ben::ai::ApiKey& key, const std::string& model)> verify;
};

// The alternatives of `SetupResult`: how setup ended.
namespace setup_result
{

// Tested and saved.
struct Completed
{
    ben::shell::ChatSettings settings;
};

// Esc at the first step, or `Ctrl+C`. Nothing was saved.
struct Cancelled
{
    bool operator==(const Cancelled&) const = default;
};

// A signal ended setup. Nothing was saved.
struct Signalled
{
    int signal = 0;

    bool operator==(const Signalled&) const = default;
};

} // namespace setup_result

using SetupResult = std::variant<setup_result::Completed, setup_result::Cancelled, setup_result::Signalled>;

// The fixed request the model test classifies (D-53): short, so the test costs little, and
// classified as every request made with the AI shortcut is, with structured outputs, so it
// proves the model returns a reply Ben can read. Nothing else is sent: no fingerprint
// (FP-6).
inline constexpr std::string_view kTestRequest = "list the files in this directory";

// Runs setup for the settings file at `path` and the key in `store`. Progress and failures
// are written to `messages`. The error is a message to show: the settings file or the
// credential store could not be used, the terminal failed, or saving failed.
[[nodiscard]] std::expected<SetupResult, std::string> run_setup(
    const std::filesystem::path& path,
    KeyStore& store,
    const SetupIo& io,
    std::ostream& messages);

// Runs `work` on a worker thread while watching the terminal: `Ctrl+C`, SIGTERM, SIGHUP or
// SIGINT asks it to stop through its stop token, and waits for it to finish. Without a
// terminal, `work` runs here, and only finishing ends it. `std::nullopt` when it finished
// without being interrupted. The error is a message to show.
[[nodiscard]] std::expected<std::optional<Interrupted>, std::string> run_until_cancelled(
    const std::function<void(std::stop_token)>& work);

// `list_anthropic_models`, which `Ctrl+C` stops.
[[nodiscard]] ListedModels list_models_until_cancelled(const ben::ai::ApiKey& key);
// The same through `transport`, for tests.
[[nodiscard]] ListedModels list_models_until_cancelled(const ben::ai::ApiKey& key, const ben::ai::Transport& transport);

// Classifies `kTestRequest` with `model` through `AnthropicProvider`, which `Ctrl+C` stops.
// It worked when the reply was read as Ben reads every classification, whatever the
// classification.
[[nodiscard]] Verification verify_until_cancelled(const ben::ai::ApiKey& key, const std::string& model);
// The same with `provider`, which tests make with their own transport.
[[nodiscard]] Verification verify_until_cancelled(ben::ai::AnthropicProvider& provider);

// The `SetupIo` Ben uses: the terminal menu, the hidden prompt and Anthropic.
[[nodiscard]] SetupIo terminal_setup_io();

// What the model dialog (Alt+M) uses in a running session: `list` reads the models `key`
// may use from Anthropic and offers them as setup's model menu does, in the same order and
// with the same labels and default; `save` saves a chosen model in the settings file at
// `path`, as `ben set default-model` does.
[[nodiscard]] ben::shell::ModelEditing session_model_editing(std::filesystem::path path);
// The same through `transport`, which must outlive the result, for tests.
[[nodiscard]] ben::shell::ModelEditing session_model_editing(
    std::filesystem::path path,
    const ben::ai::Transport& transport);

// Whether setup can run here: standard input and output are terminals, and so is
// `/dev/tty`, where the menus are drawn.
[[nodiscard]] bool can_run_setup();

// Plain `ben`. With every setting in place, starts the shell with them and asks Anthropic
// nothing. With some missing and `setup` given, runs setup instead of listing them, and
// starts the shell with the settings it tested and saved; cancelled or failed, the shell
// does not start. An existing settings file without `ai-shortcut` is reported before setup
// asks anything, and setup does not run (D-39). Without `setup` (no terminal), the same as
// `launch`. Setup's progress goes to `messages`; problems go to `errors`. Returns the exit
// status: after a signal, 128 plus its number.
[[nodiscard]] int launch_or_set_up(
    const std::expected<std::filesystem::path, ConfigError>& path,
    KeyStore& store,
    const std::optional<SetupIo>& setup,
    const ShellStarter& start_shell,
    std::ostream& messages,
    std::ostream& errors);

} // namespace ben::app
