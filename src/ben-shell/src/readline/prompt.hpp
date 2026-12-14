// Whether bash is at its prompt, from bash's authenticated `prompt` and `start` messages,
// and whether the user's input is inside a bracketed paste (ARCHITECTURE.md, "Execution
// Capture"). Private to ben-shell.
//
// The integration script appends a hook to `PROMPT_COMMAND` that sends `prompt` just before
// each prompt, and adds one to `PS0` that sends `start` when readline accepts a line, before
// the command runs. The messages travel in bash's output, so they arrive in order with the
// output around them. Only authenticated messages are parsed here, so output that imitates
// them changes nothing.
//
// The state always lags bash slightly: after the user presses Enter, `start` arrives a
// moment later, and until then the state is still `AtPrompt`. Code that acts on the state
// must allow for that.

#pragma once

#include "session_token.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace ben::shell::readline
{

// A message about the prompt, sent by the integration script.
enum class ShellMessage
{
    // Sent from `PROMPT_COMMAND`: the prompt is about to be shown.
    Prompt,
    // Sent from `PS0`: readline accepted a line, and the command is about to run.
    Start,
};

// Parses the fields that follow the token. Anything else, such as a line reply, is not a
// prompt message.
[[nodiscard]] std::optional<ShellMessage> parse_shell_message(const AuthenticatedPayload& payload);

// Where bash is, as far as its messages have told Ben.
enum class PromptState
{
    // Before the first prompt, or for the whole session if the integration is disabled.
    Unknown,
    // Bash has shown its prompt, and readline is reading a command line.
    AtPrompt,
    // Readline accepted a line, and the command is running.
    Executing,
};

// The state after `message`. Each message sets the state outright, whatever came before, so
// a missed message is corrected by the next one.
[[nodiscard]] PromptState state_after(ShellMessage message);

// Whether the user's input is inside a bracketed paste. The terminal wraps pasted text in
// `ESC [200~` and `ESC [201~` when the program reading it asked for that (readline asks at
// every prompt). A key inside a paste is pasted text, never a shortcut (SH-4).
//
// It only watches the bytes: the core forwards every byte unchanged. A marker can be split
// across reads, so it is matched one byte at a time, keeping the part matched so far.
class PasteTracker
{
public:
    // Follows the markers in `bytes`, the next bytes the user typed or pasted.
    void observe(std::string_view bytes);

    // Whether the bytes observed so far end inside a paste.
    [[nodiscard]] bool in_paste() const
    {
        return in_paste_;
    }

    bool operator==(const PasteTracker&) const = default;

private:
    bool in_paste_ = false;
    // The bytes of a marker matched so far, if the input could still be one.
    std::string partial_;
};

} // namespace ben::shell::readline
