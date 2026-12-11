// What Ben was set up with, read before bash starts (CFG-1): who answers Chat, the model,
// the API key from the OS credential store, and the colour of Ben's prompt mark.
//
// Plain data. `run` chooses the provider from them when the Chat preview is on.

#pragma once

#include "ben/ai.hpp"

#include <cstdint>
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

// A colour: red, green and blue, 0 to 255 each.
struct Rgb
{
    std::uint8_t red = 0;
    std::uint8_t green = 0;
    std::uint8_t blue = 0;

    bool operator==(const Rgb&) const = default;
};

// The colour of Ben's prompt mark when the settings file sets none: `#788A9B`.
inline constexpr Rgb kDefaultHintColor{.red = 0x78, .green = 0x8A, .blue = 0x9B};

struct ChatSettings
{
    ChatProvider provider;
    std::string model;
    // Empty for the local stand-in, which sends nothing.
    std::optional<ben::ai::ApiKey> api_key;
    // The colour of the mark Ben puts in front of the prompt (`[appearance] hint_color`).
    Rgb hint_color = kDefaultHintColor;
};

// `Anthropic` or `Local`.
std::ostream& operator<<(std::ostream& stream, ChatProvider provider);

// The settings for diagnostics, with the key hidden:
// `ChatSettings { provider: Anthropic, model: "claude-haiku-5-5", api_key: ApiKey(hidden) }`,
// or `api_key: none` without a key.
std::ostream& operator<<(std::ostream& stream, const ChatSettings& settings);

} // namespace ben::shell
