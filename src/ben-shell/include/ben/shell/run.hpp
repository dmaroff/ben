// Starts the shell session: bash in a pseudo-terminal inside the user's terminal, with Ben's
// readline integration, until bash exits.

#pragma once

#include "ben/ai.hpp"
#include "ben/shell/chat_settings.hpp"

#include <cstddef>
#include <expected>
#include <functional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ben::shell
{

// The environment variable that marks a shell Ben started (SH-12). Ben sets it to
// `kActiveSessionValue` in bash's environment only, never in its own, so programs run in that
// shell inherit it and a `ben` started there can refuse to start another session. Only that
// exact value counts. It guards against starting Ben by accident inside Ben; it is not a
// security boundary, and it is unrelated to the session token.
inline constexpr std::string_view kActiveSessionEnvVar = "__BEN_SHELL_ACTIVE_SESSION__";
inline constexpr std::string_view kActiveSessionValue = "1";

// A model the model dialog offers: its ID and the line shown for it.
struct ModelOption
{
    std::string id;
    std::string label;

    bool operator==(const ModelOption&) const = default;
};

// The models offered, in the order shown, and the one highlighted when the current model is
// not among them.
struct ModelOptions
{
    std::vector<ModelOption> options;
    std::size_t default_index = 0;

    bool operator==(const ModelOptions&) const = default;
};

// What the model dialog (Alt+M) needs from the `ben` program, which reads the model list and
// keeps the settings file. Either may be empty: the dialog then says the action is not
// available.
struct ModelEditing
{
    // The models `key` may use, on a worker thread. Returns early, with an error, once `stop`
    // is requested. The error is a message to show.
    std::function<std::expected<ModelOptions, std::string>(const ai::ApiKey& key, std::stop_token stop)> list;
    // Saves `model` as the default model, on the core's thread. The error is a message to
    // show; nothing is changed then.
    std::function<std::expected<void, std::string>(const std::string& model)> save;
};

// Whether the `bash` on PATH is one Ben supports: found, and 4.4 or later (PLAT-3). The
// error is the message for the user. `ben` calls it before setup, so a user whose bash is too
// old is never asked for settings or a key first; `run` checks again before it starts bash.
[[nodiscard]] std::expected<void, std::string> check_bash();

// Checks bash's version, starts bash with the integration script in a private session
// directory, puts the terminal in raw mode and relays keys and output until bash exits or a
// SIGTERM or SIGHUP stops it. Then restores the terminal and prints `Exiting Ben...`. The `exit` line
// that bash itself prints when an interactive shell ends is not shown, so that the message follows the
// line the user typed. The error is the message for the user; the terminal is restored and bash stopped
// on every path.
//
// `settings` are checked before bash starts (CFG-1). They decide what bash inherits, who
// answers the AI shortcut, and what the model dialog shows; `editing` lets the dialog
// change the model.
[[nodiscard]] std::expected<void, std::string> run(const ChatSettings& settings, const ModelEditing& editing = {});

} // namespace ben::shell
