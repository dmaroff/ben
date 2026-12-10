// Ben's side of the AI conversation (ARCHITECTURE.md, "AI Integration").
//
// For now this holds what the Chat preview needs: the request and reply types, the
// `Provider` interface and `LocalStandIn`, a provider that answers locally.
// `AnthropicProvider`, which sends the question to Anthropic's Messages API, is in
// anthropic.hpp.
//
// This library must not depend on `ben-shell` or `ben-data`, so it cannot reach captured
// shell context except through what its callers pass in. The build enforces this: the
// `ben-ai` target links neither (AUTH-8).

#pragma once

#include <chrono>
#include <cstddef>
#include <expected>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace ben::ai
{

// Whether `id` can be a model ID: not empty, and only ASCII letters, digits, `-`, `.` and
// `_`. Model IDs are shown on screen, so they must be plain text.
[[nodiscard]] bool is_valid_model_id(std::string_view id);

// Whether `text` is valid UTF-8, by the strict rules of RFC 3629: no overlong forms, no
// surrogates (U+D800 to U+DFFF) and nothing above U+10FFFF.
[[nodiscard]] bool is_valid_utf8(std::string_view text);

// `text` without leading and trailing whitespace: the Unicode White_Space characters,
// such as U+00A0 and U+3000, not only ASCII spaces. Bytes that are not UTF-8 are never whitespace.
[[nodiscard]] std::string_view trim(std::string_view text);

// An Anthropic API key. It is never empty or only whitespace.
//
// The key must never reach logs, error messages or ordinary output. Writing an `ApiKey` to
// a stream gives `ApiKey(hidden)`. That also stops GoogleTest
// from printing the object's bytes, which for a short key would include the key itself.
// `std::format` has no formatter for it, so formatting one does not compile. Only
// `secret()` gives the key, for sending or storing it.
//
// Copyable. It has no move constructor on purpose: a "moved" key is copied, so no
// `ApiKey` is ever left empty, even after `std::move`.
class ApiKey
{
public:
    // `std::nullopt` if `key` is empty, only whitespace (Unicode White_Space, as `trim`
    // removes), or not valid UTF-8.
    [[nodiscard]] static std::optional<ApiKey> create(std::string key);

    ApiKey(const ApiKey&) = default;
    ApiKey& operator=(const ApiKey&) = default;
    ~ApiKey() = default;

    // The key itself, for sending or storing it. Never show it.
    [[nodiscard]] const std::string& secret() const noexcept
    {
        return secret_;
    }

    bool operator==(const ApiKey&) const = default;

private:
    explicit ApiKey(std::string key) : secret_(std::move(key))
    {
    }

    std::string secret_;
};

// Writes `ApiKey(hidden)`, never the key.
std::ostream& operator<<(std::ostream& stream, const ApiKey& key);

// A question for the provider: exactly the text the user submitted in Chat, and nothing
// else (CHAT-2, CHAT-3). There is no field for shell history, the working directory, the
// command line or the environment, so a request cannot carry any of them.
class ChatRequest
{
public:
    explicit ChatRequest(std::string message) : message_(std::move(message))
    {
    }

    [[nodiscard]] const std::string& message() const noexcept
    {
        return message_;
    }

    bool operator==(const ChatRequest&) const = default;

private:
    std::string message_;
};

// The alternatives of `ReplySource`.
namespace reply_source
{

// `LocalStandIn`: generated on this machine. Nothing is sent.
struct LocalStandIn
{
    bool operator==(const LocalStandIn&) const = default;
};

// `AnthropicProvider`: the question is sent to Anthropic, and `model` answers it.
struct Anthropic
{
    std::string model;

    bool operator==(const Anthropic&) const = default;
};

} // namespace reply_source

// Who answers. Ben shows it before a question is submitted and with each reply, so the
// user knows whether their text leaves the machine, and a local answer is never mistaken
// for the AI's. A default-constructed `ReplySource` is `LocalStandIn`, the first
// alternative.
using ReplySource = std::variant<reply_source::LocalStandIn, reply_source::Anthropic>;

// One command the reply offers, with a short label saying what it does.
struct CommandChoice
{
    std::string label;
    std::string command;

    bool operator==(const CommandChoice&) const = default;
};

// The provider's answer: an explanation, and the commands it offers, kept apart (AIR-1,
// AIR-3). A command written in the explanation is only text; only `choices` can ever be
// placed. All of it is untrusted: callers validate the commands and sanitize everything
// before showing it.
struct Reply
{
    ReplySource source;
    std::string text;
    std::vector<CommandChoice> choices;

    bool operator==(const Reply&) const = default;
};

// The most choices a reply may offer, each with a number key from 1. Further choices are
// dropped, whatever the model returns.
inline constexpr std::size_t kMaxChoices = 3;

// Why no reply came.
struct ProviderError
{
    std::string message;

    bool operator==(const ProviderError&) const = default;
};

// A reply, or why there is none.
using ReplyResult = std::expected<Reply, ProviderError>;

// Answers one request. `reply` may block, so callers run it on a worker thread, never on
// the thread that owns the terminal. Implementations must be safe to call from several
// threads at once.
class Provider
{
public:
    virtual ~Provider() = default;

    // Who answers this provider's requests, and so where a question goes.
    [[nodiscard]] virtual ReplySource source() const = 0;

    [[nodiscard]] virtual ReplyResult reply(ChatRequest request) const = 0;

protected:
    Provider() = default;
    Provider(const Provider&) = default;
    Provider& operator=(const Provider&) = default;
};

// Answers locally, after a short pause so the wait is visible: it repeats the question.
// It stands in for the real provider while the Chat preview is built.
class LocalStandIn final : public Provider
{
public:
    LocalStandIn() = default;
    explicit LocalStandIn(std::chrono::milliseconds delay) : delay(delay)
    {
    }

    [[nodiscard]] ReplySource source() const override;
    [[nodiscard]] ReplyResult reply(ChatRequest request) const override;

    std::chrono::milliseconds delay{std::chrono::seconds{1}};
};

} // namespace ben::ai
