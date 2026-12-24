// Ben's side of its AI requests (ARCHITECTURE.md, "AI Integration").
//
// This holds the `Provider` interface and `LocalStandIn`, a provider that answers locally,
// with the types of its two kinds of request: the classification of a request made with the
// AI shortcut (`ClassificationRequest`, D-50), and command generation from the Bash line
// (`CommandRequest`, D-35). `RequestClassifier` asks for the first. `AnthropicProvider`,
// which sends both to Anthropic's Messages API, is in anthropic.hpp.
//
// This library must not depend on `ben-shell` or `ben-data`, so it cannot reach captured
// shell context except through what its callers pass in. The build enforces this: the
// `ben-ai` target links neither (TRB-5).

#pragma once

#include "ben/fingerprint.hpp"

#include <chrono>
#include <cstddef>
#include <expected>
#include <iosfwd>
#include <optional>
#include <stop_token>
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

// What a request made with the AI shortcut asks for (CLS-1).
enum class RequestKind
{
    // A command for a task, or a command fixed or completed.
    CommandAssistance,
    // Help with a problem, answerable without the session's history.
    SessionTroubleshooting,
    // Help with something that happened in this session, which needs its history.
    SessionTroubleshootingWithHistory,
};

// The name the classification reply uses for `kind`: `command_assistance`,
// `session_troubleshooting` or `session_troubleshooting_with_history`.
[[nodiscard]] std::string_view to_string(RequestKind kind);

// A request to classify, made with the AI shortcut: the Bash line exactly as the user
// submitted it, and whether a troubleshooting conversation is active (CLS-2). It has no field
// for the fingerprint, history, output, working directory, environment or an earlier request,
// so none can travel with it. The provider adds only its fixed classification instructions,
// which are a second fixed set while a conversation is active.
class ClassificationRequest
{
public:
    explicit ClassificationRequest(std::string line, bool conversation_active = false)
        : line_(std::move(line)), conversation_active_(conversation_active)
    {
    }

    // The submitted line, as typed.
    [[nodiscard]] const std::string& line() const noexcept
    {
        return line_;
    }

    [[nodiscard]] bool conversation_active() const noexcept
    {
        return conversation_active_;
    }

    bool operator==(const ClassificationRequest&) const = default;

private:
    std::string line_;
    bool conversation_active_;
};

// A request for commands, made with the AI shortcut: the Bash line exactly as the user
// submitted it, and the machine fingerprint (ASK-3, FP-1). It has no field for anything
// else, so no history, output, working directory, environment, earlier request or reply can
// travel with it. Each request stands alone: nothing of an earlier one is kept or sent.
// The provider adds only its fixed instructions.
class CommandRequest
{
public:
    CommandRequest(std::string line, MachineFingerprint fingerprint)
        : line_(std::move(line)), fingerprint_(std::move(fingerprint))
    {
    }

    // The submitted line, as typed.
    [[nodiscard]] const std::string& line() const noexcept
    {
        return line_;
    }

    [[nodiscard]] const MachineFingerprint& fingerprint() const noexcept
    {
        return fingerprint_;
    }

    bool operator==(const CommandRequest&) const = default;

private:
    std::string line_;
    MachineFingerprint fingerprint_;
};

// How many corrections made before the current one a refinement sends (D-66c).
inline constexpr std::size_t kMaxEarlierCorrections = 5;

// A request to improve the command Ben placed on the line (SUG-14). It holds exactly what is
// sent: the original request, the earlier corrections, the current command, the new
// correction and the fingerprint. It has no field for output, history or a working directory,
// so none can be sent by mistake; a test fixes its size, so adding one stops the build.
class RefinementRequest
{
public:
    // Of `earlier`, oldest first, only the newest `kMaxEarlierCorrections` are kept.
    RefinementRequest(
        std::string original,
        std::vector<std::string> earlier,
        std::string command,
        std::string correction,
        MachineFingerprint fingerprint)
        : original_(std::move(original)), earlier_(std::move(earlier)), command_(std::move(command)),
          correction_(std::move(correction)), fingerprint_(std::move(fingerprint))
    {
        if (earlier_.size() > kMaxEarlierCorrections)
        {
            earlier_.erase(earlier_.begin(), earlier_.end() - static_cast<std::ptrdiff_t>(kMaxEarlierCorrections));
        }
    }

    [[nodiscard]] const std::string& original() const noexcept
    {
        return original_;
    }

    [[nodiscard]] const std::vector<std::string>& earlier() const noexcept
    {
        return earlier_;
    }

    [[nodiscard]] const std::string& command() const noexcept
    {
        return command_;
    }

    [[nodiscard]] const std::string& correction() const noexcept
    {
        return correction_;
    }

    [[nodiscard]] const MachineFingerprint& fingerprint() const noexcept
    {
        return fingerprint_;
    }

    bool operator==(const RefinementRequest&) const = default;

private:
    std::string original_;
    std::vector<std::string> earlier_;
    std::string command_;
    std::string correction_;
    MachineFingerprint fingerprint_;
};

// The most characters (Unicode code points) a command's description may hold. A reply with a
// longer one is rejected whole, not cut, as the schema cannot enforce the limit.
inline constexpr std::size_t kMaxCommandDescriptionCharacters = 256;

// One recommended command and a short description of what it does. Both are untrusted
// text: the command must still pass `CommandLine` before it may be placed (AIR-6), and the
// description must be sanitized before it is shown.
struct CommandSuggestion
{
    std::string command;
    std::string description;

    bool operator==(const CommandSuggestion&) const = default;
};

// The alternatives of `CommandOutcome` (AIR-1, AIR-2).
namespace command_reply
{

// The one best command (D-64).
struct Success
{
    CommandSuggestion suggestion{};

    bool operator==(const Success&) const = default;
};

// No command can be given, and why.
struct Unable
{
    std::string reason;

    bool operator==(const Unable&) const = default;
};

} // namespace command_reply

// What a command-generation reply says: commands, or why there are none. The variant holds
// exactly one, so a reply cannot carry both.
using CommandOutcome = std::variant<command_reply::Success, command_reply::Unable>;

// A command-generation reply that has passed the schema checks (AIR-5), and who gave it.
struct CommandReply
{
    ReplySource source;
    CommandOutcome outcome;

    bool operator==(const CommandReply&) const = default;
};

// The most characters (code points) a troubleshooting explanation may hold (TRB-19). A longer
// one makes the reply malformed.
inline constexpr std::size_t kMaxExplanationCharacters = 4096;

// The most bytes of earlier turns one troubleshooting request sends (TRB-19).
inline constexpr std::size_t kMaxTurnBytes = 64 * 1024;

// One answered exchange of the troubleshooting conversation, as it is sent again (TRB-14): the
// request as typed, the explanation and the offered command. It has no field for output,
// history or a working directory; a test fixes its size, so adding one stops the build.
// `used_context` is only a record that the user's Send put shell context with this request
// (S7-3): it holds none of it, and it is never stored or sent as such. A follow-up tells the AI
// which of its replies it was, so the AI does not disown what the reply reported.
struct TroubleshootingTurn
{
    std::string request{};
    std::string explanation{};
    std::optional<CommandSuggestion> step{};
    bool used_context = false;

    bool operator==(const TroubleshootingTurn&) const = default;
};

// The bytes of `turn` that count against `kMaxTurnBytes`.
[[nodiscard]] std::size_t turn_bytes(const TroubleshootingTurn& turn);

// The most bytes of shell context one request sends (D-75). Bytes, so no tokenizer is needed.
inline constexpr std::size_t kMaxContextBytes = 64 * 1024;

// Shell context (commands, output, directories) that the user has seen in full and sent (SEC-6,
// TRB-4, D-75). It is the only way captured context can reach a request: a `std::string` does
// not convert to it, it has no default value, and `TroubleshootingRequest` takes nothing else.
// Prepared text that the user has not approved is therefore a `std::string` and cannot be sent
// by mistake.
//
// C++ cannot stop a caller from making one: the compiler only checks types. What the type does
// is make the step explicit and greppable: `from_approved_text` is meant to be called only from
// the core's Send step (S6d), after the user has seen the text in full and chosen Send.
//
// The text is kept byte for byte, never changed (D-75: what is shown is what is sent). The
// factory refuses what it would have to change: text that is empty or blank, over
// `kMaxContextBytes`, not valid UTF-8, or holding a control character other than a line feed
// or a tab.
//
// The text is untrusted shell output. Writing an `AuthorizedContext` to a stream, for example
// a GoogleTest failure, gives only its size, never the text.
class AuthorizedContext
{
public:
    // The context for `text`, which the user approved, or why it cannot be sent.
    [[nodiscard]] static std::expected<AuthorizedContext, std::string> from_approved_text(std::string text);

    // The approved text, exactly as it was shown.
    [[nodiscard]] const std::string& text() const noexcept
    {
        return text_;
    }

    bool operator==(const AuthorizedContext&) const = default;

private:
    explicit AuthorizedContext(std::string text) : text_(std::move(text))
    {
    }

    std::string text_;
};

// Writes `AuthorizedContext(hidden, N bytes)`, never the text.
std::ostream& operator<<(std::ostream& stream, const AuthorizedContext& context);

// A troubleshooting request (TRB-14): the line as typed, the earlier turns of the
// conversation, oldest first, and the machine fingerprint. Nothing else can travel with it,
// except the context the user approved with Send, set only through `with_context` (D-75). A
// request is made without one, and an earlier turn never holds one (TRB-14, D-59).
class TroubleshootingRequest
{
public:
    // Of `earlier`, the newest whole turns that fit in `kMaxTurnBytes` are kept, with no gap.
    TroubleshootingRequest(std::string line, std::vector<TroubleshootingTurn> earlier, MachineFingerprint fingerprint);

    // This request with `context` attached. The only way a context is set.
    [[nodiscard]] TroubleshootingRequest with_context(AuthorizedContext context) &&
    {
        context_ = std::move(context);
        return std::move(*this);
    }

    // The approved context, if one was attached.
    [[nodiscard]] const std::optional<AuthorizedContext>& context() const noexcept
    {
        return context_;
    }

    [[nodiscard]] const std::string& line() const noexcept
    {
        return line_;
    }

    [[nodiscard]] const std::vector<TroubleshootingTurn>& earlier() const noexcept
    {
        return earlier_;
    }

    // How many of the oldest turns were left out, which the shelf says (TRB-19).
    [[nodiscard]] std::size_t left_out() const noexcept
    {
        return left_out_;
    }

    [[nodiscard]] const MachineFingerprint& fingerprint() const noexcept
    {
        return fingerprint_;
    }

    bool operator==(const TroubleshootingRequest&) const = default;

private:
    std::string line_;
    std::vector<TroubleshootingTurn> earlier_;
    std::size_t left_out_ = 0;
    MachineFingerprint fingerprint_;
    std::optional<AuthorizedContext> context_{};
};

// A troubleshooting reply that has passed the schema checks (AIR-8): an explanation and at
// most one proposed step. Both are untrusted text, as in `CommandSuggestion`.
struct TroubleshootingReply
{
    ReplySource source{};
    std::string explanation{};
    std::optional<CommandSuggestion> step{};

    bool operator==(const TroubleshootingReply&) const = default;
};

// Why no reply came.
struct ProviderError
{
    std::string message;

    bool operator==(const ProviderError&) const = default;
};

// The request's classification, or why there is none. A reply that is not exactly one of the
// three classifications, or was refused or cut off, is an error (CLS-4).
using ClassificationResult = std::expected<RequestKind, ProviderError>;

// A command-generation reply, or why there is none. A reply that breaks the schema, was
// refused or was cut off is an error: it offers nothing.
using CommandReplyResult = std::expected<CommandReply, ProviderError>;

// A troubleshooting reply, or why there is none, as `CommandReplyResult`.
using TroubleshootingReplyResult = std::expected<TroubleshootingReply, ProviderError>;

// Answers one request. `classify` and `generate_commands` may block, so callers run them on a
// worker thread, never on the thread that owns the terminal. Implementations must be safe
// to call from several threads at once.
class Provider
{
public:
    virtual ~Provider() = default;

    // Who answers this provider's requests, and so where a question goes.
    [[nodiscard]] virtual ReplySource source() const = 0;

    // Classifies the request on the Bash line (D-50). Stateless: the request is all that is
    // sent, with the provider's fixed instructions. `stop` cancels it as it does
    // `generate_commands`.
    [[nodiscard]] virtual ClassificationResult classify(ClassificationRequest request, std::stop_token stop) const = 0;

    // Recommends commands for the request on the Bash line (D-35). Stateless: the request is
    // all that is sent, with the provider's fixed instructions. Nothing is run or placed here.
    // `stop` cancels this request alone: once it is requested, nothing more is sent, a wait in
    // progress ends as soon as the implementation can end it, and an error is returned.
    [[nodiscard]] virtual CommandReplyResult generate_commands(CommandRequest request, std::stop_token stop) const = 0;

    // Recommends an improved command for a refinement (SUG-14), with a reply of the same form
    // as `generate_commands` gives, and `stop` as there. It is not classified first.
    [[nodiscard]] virtual CommandReplyResult refine_command(RefinementRequest request, std::stop_token stop) const = 0;

    // Explains a problem and proposes at most one step (TRB-9), with `stop` as
    // `generate_commands`. Nothing is run or placed here.
    [[nodiscard]] virtual TroubleshootingReplyResult troubleshoot(TroubleshootingRequest request, std::stop_token stop)
        const = 0;

protected:
    Provider() = default;
    Provider(const Provider&) = default;
    Provider& operator=(const Provider&) = default;
};

// Answers locally: every request is `command_assistance` (D-55), at once, and a command
// request gets two fixed commands after a short pause, so the wait is visible. It stands in
// for the real provider for testing, and sends nothing.
class LocalStandIn final : public Provider
{
public:
    LocalStandIn() = default;
    explicit LocalStandIn(std::chrono::milliseconds delay) : delay(delay)
    {
    }

    [[nodiscard]] ReplySource source() const override;
    // `command_assistance`, unless `stop` was already requested.
    [[nodiscard]] ClassificationResult classify(ClassificationRequest request, std::stop_token stop) const override;
    // Waits for `delay`, or until `stop`, before answering.
    [[nodiscard]] CommandReplyResult generate_commands(CommandRequest request, std::stop_token stop) const override;
    // As `generate_commands`, with another fixed command.
    [[nodiscard]] CommandReplyResult refine_command(RefinementRequest request, std::stop_token stop) const override;
    // A fixed explanation, saying how many earlier turns came, and one fixed step.
    [[nodiscard]] TroubleshootingReplyResult troubleshoot(TroubleshootingRequest request, std::stop_token stop)
        const override;

    std::chrono::milliseconds delay{std::chrono::seconds{1}};
};

// Classifies the requests made with the AI shortcut (CLS, D-50), through the session's
// provider, so its key, model, transport and `stop` are the ones command generation uses
// (CLS-3). It has no access to either history or the shell (CLS-7): only the line it is
// given is sent. The provider is borrowed, and must outlive the classifier.
class RequestClassifier
{
public:
    explicit RequestClassifier(const Provider& provider) : provider_(&provider)
    {
    }

    // The classification of `line`, sent as typed. A blank line is refused, with nothing
    // sent. Blocks like the provider's `classify`; nothing is retried.
    [[nodiscard]] ClassificationResult classify(
        std::string line,
        std::stop_token stop,
        bool conversation_active = false) const;

private:
    const Provider* provider_;
};

} // namespace ben::ai
