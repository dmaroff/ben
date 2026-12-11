// What Ben was set up with, read before bash starts (CFG-1): who answers Chat, the model,
// and the API key from the OS credential store.
//
// Plain data. `run` chooses the provider from them when the Chat preview is on.

#pragma once

#include "ben/ai.hpp"

#include <iosfwd>
#include <optional>
#include <string>

namespace ben::shell
{

// Who answers Chat's questions.
enum class ChatProvider
{
    // Anthropic's Messages API: the default once Ben is set up.
    Anthropic,
    // The local stand-in, an explicit choice for testing. Nothing is sent.
    Local,
};

struct ChatSettings
{
    ChatProvider provider;
    std::string model;
    // Empty for the local stand-in, which sends nothing.
    std::optional<ben::ai::ApiKey> api_key;
};

// `Anthropic` or `Local`.
std::ostream& operator<<(std::ostream& stream, ChatProvider provider);

// The settings for diagnostics, with the key hidden:
// `ChatSettings { provider: Anthropic, model: "claude-haiku-5-5", api_key: ApiKey(hidden) }`,
// or `api_key: none` without a key.
std::ostream& operator<<(std::ostream& stream, const ChatSettings& settings);

} // namespace ben::shell
