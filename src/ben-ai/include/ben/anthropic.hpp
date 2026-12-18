// `AnthropicProvider`: answers with Anthropic's Messages API (ARCHITECTURE.md, "AI
// Integration"). It classifies the requests made with the AI shortcut, and generates
// commands from the Bash line.
//
// Each request is one streaming request, with the same transport, key handling, limits,
// errors and `stop`. Its body holds the model, the reply limit, Ben's fixed instructions for
// that kind of request, the reply's JSON schema (structured outputs, `output_config.format`)
// and one user message. Nothing else: no earlier request or reply, no shell context and no
// tools (SEC-4). The streamed events are read as they arrive. The answer's text is
// collected, thinking and keep-alive events are skipped, and the whole reply is checked once
// the stream ends (D-11). A reply that breaks its schema, or was refused or cut off, is an
// error. Nothing is retried.
//
// A classification request (D-50, D-55) holds only the submitted line, as one text block
// (CLS-2), with at most `kClassificationMaxTokens` reply tokens. It asks for the least thinking
// the configured model allows: none where thinking can be turned off, otherwise low effort.
// A model Ben does not know gets no thinking setting. Its reply is exactly one of the three
// classifications (CLS-4).
//
// A command request (D-35) holds two text blocks: the fingerprint's fixed block and the
// submitted line (ASK-3). Its reply follows the command schema (D-34, AIR-5).
//
// The API key is sent only in the `x-api-key` header, and it is replaced by `[API key]` in
// every error message, so it never reaches the screen.
//
// `list_anthropic_models` reads the models the key may use from Anthropic's Models API, for
// setup to offer. It follows the same rules for the key and for errors.

#pragma once

#include "ben/ai.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace ben::ai
{

// The HTTP seam, private to this library (src/transport.hpp).
class Transport;

// The most tokens a command-generation reply may use.
inline constexpr std::uint32_t kDefaultMaxTokens = 2048;

// The most tokens a classification reply may use (D-55). The reply is a few tokens of JSON.
// The model's thinking, where it still thinks, counts toward this limit too.
inline constexpr std::uint32_t kClassificationMaxTokens = 512;

// The reply limit of a troubleshooting request: room for the longest explanation and for the
// model's thinking, which counts against it.
inline constexpr std::uint32_t kTroubleshootingMaxTokens = 8192;

// Sends each request to Anthropic and returns the model's answer. A request blocks for up to
// two minutes, so callers run it on a worker thread. It is safe to call from several
// threads at once: each call has its own connection. `stop` ends that wait early, so a
// program can shut down without waiting for the model.
class AnthropicProvider final : public Provider
{
public:
    // Sends over HTTPS. Without `api_key` nothing is ever sent.
    AnthropicProvider(std::optional<ApiKey> api_key, std::string model, std::uint32_t max_tokens);

    // With a transport and an overall time limit of the caller's choosing, for tests.
    AnthropicProvider(
        std::optional<ApiKey> api_key,
        std::string model,
        std::uint32_t max_tokens,
        std::unique_ptr<const Transport> transport,
        std::chrono::milliseconds request_timeout);

    // Defined where `Transport` is complete, so `unique_ptr` can destroy it.
    ~AnthropicProvider() override;

    AnthropicProvider(const AnthropicProvider&) = delete;
    AnthropicProvider& operator=(const AnthropicProvider&) = delete;

    [[nodiscard]] ReplySource source() const override;
    [[nodiscard]] ClassificationResult classify(ClassificationRequest request, std::stop_token stop) const override;
    [[nodiscard]] CommandReplyResult generate_commands(CommandRequest request, std::stop_token stop) const override;
    [[nodiscard]] CommandReplyResult refine_command(RefinementRequest request, std::stop_token stop) const override;
    [[nodiscard]] TroubleshootingReplyResult troubleshoot(TroubleshootingRequest request, std::stop_token stop)
        const override;

    // Stops every request, for good: one in progress ends soon after, usually within a
    // second, while connecting or waiting for data, and any later one sends nothing. Each
    // such request returns an error. Safe to call from any thread, more than once, and with
    // no request in progress.
    void stop();

private:
    // Sends the request `body` builds from `instructions`, and reads a command reply, with the
    // one correction attempt of AIR-9.
    [[nodiscard]] CommandReplyResult command_exchange(
        std::string_view instructions,
        const std::function<std::string(std::string_view)>& body,
        std::stop_token stop) const;
    // The request of AIR-9: sends what `body` builds, offers the reply to `accept`, and on a
    // refusal sends it once more with what `correction` makes of the instructions.
    [[nodiscard]] std::expected<void, ProviderError> corrected_exchange(
        std::string_view instructions,
        const std::function<std::string(std::string_view)>& body,
        const std::function<std::string(std::string_view, std::string_view)>& correction,
        const std::function<std::expected<void, std::string>(std::string_view)>& accept,
        std::stop_token stop) const;
    // Sends one Messages request with `body` and returns the reply's text, once the stream
    // has ended normally, or why there is none. The transfer stops when `stop` does, or the
    // provider's `stop`.
    [[nodiscard]] std::expected<std::string, ProviderError> exchange(std::string body, std::stop_token stop = {}) const;
    // `message` with the key replaced by `[API key]`.
    [[nodiscard]] std::string hide_key(std::string message) const;

    std::optional<ApiKey> api_key_;
    std::string model_;
    std::uint32_t max_tokens_;
    std::unique_ptr<const Transport> transport_;
    std::chrono::milliseconds request_timeout_;
    // Shared with each request's transfer, which checks it while it waits.
    std::stop_source stop_source_;
};

// A model the API key may use, as the Models API describes it. Untrusted data, checked
// before it is kept.
struct ModelInfo
{
    // Passes `is_valid_model_id`, so it is safe to show, save and send.
    std::string id;
    // For display: control and direction-changing characters removed, at most
    // `kMaxModelNameChars` characters. The ID when the API gives no usable name.
    std::string display_name;
    // Whether the API says the model supports structured outputs, which Ben's replies need.
    // False when it does not say.
    bool structured_outputs = false;

    bool operator==(const ModelInfo&) const = default;
};

// The longest display name kept, in characters.
inline constexpr std::size_t kMaxModelNameChars = 64;
// The most pages of models read. A longer list is an error, not a partial list.
inline constexpr std::size_t kMaxModelPages = 10;
// How long one page may take.
inline constexpr std::chrono::milliseconds kModelListTimeout = std::chrono::seconds{30};

// The models, in the API's order (newest first), or why there are none.
using ModelListResult = std::expected<std::vector<ModelInfo>, ProviderError>;

// Reads every page of `GET /v1/models` over HTTPS. Entries without a valid ID are skipped,
// and an ID seen before is not repeated. Blocks for up to `kModelListTimeout` a page; `stop`
// ends the wait early, with an error.
[[nodiscard]] ModelListResult list_anthropic_models(const ApiKey& api_key, std::stop_token stop = {});

// The same, through `transport`, for tests.
[[nodiscard]] ModelListResult list_anthropic_models(
    const ApiKey& api_key,
    const Transport& transport,
    std::stop_token stop = {});

} // namespace ben::ai
