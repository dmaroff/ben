#include "ben/ai.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <expected>
#include <stop_token>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace
{

using ben::ai::ClassificationRequest;
using ben::ai::ClassificationResult;
using ben::ai::LocalStandIn;
using ben::ai::Provider;
using ben::ai::ProviderError;
using ben::ai::ReplySource;
using ben::ai::RequestClassifier;
using ben::ai::RequestKind;
namespace reply_source = ben::ai::reply_source;
using namespace std::chrono_literals;

// A request is made only from the user's line: there is nothing else to fill in.
static_assert(!std::is_default_constructible_v<ClassificationRequest>);
static_assert(!std::is_convertible_v<std::string, ClassificationRequest>);
// `Provider` is an interface: it cannot be made, copied or moved through a reference to it.
static_assert(std::is_abstract_v<Provider>);
static_assert(!std::is_copy_constructible_v<Provider>);
static_assert(std::has_virtual_destructor_v<Provider>);
// A classification request is the line and nothing more (CLS-2): a field added to it, such as
// one for the fingerprint or shell context, changes its size and stops the build until it is
// reviewed.
// The line and whether a conversation is active, and nothing else (CLS-2).
struct ClassificationFields
{
    std::string line;
    bool conversation_active;
};
static_assert(sizeof(ClassificationRequest) == sizeof(ClassificationFields));
// A turn has no field for context (TRB-14, TRB-22).
// The one flag only records that a context was sent with the request (S7-3).
struct TurnFields
{
    std::string request;
    std::string explanation;
    std::optional<ben::ai::CommandSuggestion> step;
    bool used_context;
};
static_assert(sizeof(ben::ai::TroubleshootingTurn) == sizeof(TurnFields));
// Shell context cannot be made from a string by accident (D-75): it is not implicitly
// convertible, has no default value, and the one way to set it on a request is `with_context`.
static_assert(!std::is_default_constructible_v<ben::ai::AuthorizedContext>);
static_assert(!std::is_convertible_v<std::string, ben::ai::AuthorizedContext>);
static_assert(!std::is_constructible_v<ben::ai::AuthorizedContext, std::string>);
static_assert(!std::is_constructible_v<ben::ai::AuthorizedContext, std::string_view>);
static_assert(!std::is_constructible_v<
              ben::ai::TroubleshootingRequest,
              std::string,
              std::vector<ben::ai::TroubleshootingTurn>,
              ben::ai::MachineFingerprint,
              std::string>);
static_assert(!std::is_constructible_v<
              ben::ai::TroubleshootingRequest,
              std::string,
              std::vector<ben::ai::TroubleshootingTurn>,
              ben::ai::MachineFingerprint,
              ben::ai::AuthorizedContext>);
// Only a troubleshooting request can hold context. The others hold what their requirements name
// and nothing more, so a field added to one stops the build until it is reviewed.
static_assert(sizeof(ben::ai::CommandRequest) == sizeof(std::string) + sizeof(ben::ai::MachineFingerprint));
static_assert(
    sizeof(ben::ai::TroubleshootingRequest) == sizeof(std::string) + sizeof(std::vector<ben::ai::TroubleshootingTurn>) +
                                                   sizeof(std::size_t) + sizeof(ben::ai::MachineFingerprint) +
                                                   sizeof(std::optional<ben::ai::AuthorizedContext>));
// A refinement request holds what SUG-14 names and nothing more: the request, the earlier
// corrections, the command, the correction and the fingerprint.
static_assert(
    sizeof(ben::ai::RefinementRequest) ==
    3 * sizeof(std::string) + sizeof(std::vector<std::string>) + sizeof(ben::ai::MachineFingerprint));

// Records the requests it is asked to classify, and answers each with `answer`.
class RecordingClassifier final : public Provider
{
public:
    explicit RecordingClassifier(ClassificationResult answer) : answer_(std::move(answer))
    {
    }

    [[nodiscard]] ReplySource source() const override
    {
        return reply_source::LocalStandIn{};
    }

    [[nodiscard]] ClassificationResult classify(ClassificationRequest request, std::stop_token stop) const override
    {
        requests.push_back(std::move(request));
        stopped = stop.stop_requested();
        return answer_;
    }

    [[nodiscard]] ben::ai::CommandReplyResult generate_commands(
        ben::ai::CommandRequest /*request*/,
        std::stop_token /*stop*/) const override
    {
        return std::unexpected(ProviderError{.message = "not used"});
    }

    [[nodiscard]] ben::ai::CommandReplyResult refine_command(
        ben::ai::RefinementRequest /*request*/,
        std::stop_token /*stop*/) const override
    {
        return std::unexpected(ProviderError{.message = "not used"});
    }

    [[nodiscard]] ben::ai::TroubleshootingReplyResult troubleshoot(
        ben::ai::TroubleshootingRequest /*request*/,
        std::stop_token /*stop*/) const override
    {
        return std::unexpected(ProviderError{.message = "not used"});
    }

    mutable std::vector<ClassificationRequest> requests;
    mutable bool stopped = false;

private:
    ClassificationResult answer_;
};

TEST(ClassificationRequest, KeepsTheLineExactlyAsGiven)
{
    const std::string lines[] = {"", "  spaced  ", "two\nlines", std::string("nul\0byte", 8), "\xC3\xA9"};
    for (const std::string& line : lines)
    {
        EXPECT_EQ(ClassificationRequest(line).line(), line);
    }
    EXPECT_EQ(ClassificationRequest("a"), ClassificationRequest("a"));
    EXPECT_NE(ClassificationRequest("a"), ClassificationRequest("b"));
}

TEST(RequestKind, HasTheThreeNamesOfTheReply)
{
    EXPECT_EQ(ben::ai::to_string(RequestKind::CommandAssistance), "command_assistance");
    EXPECT_EQ(ben::ai::to_string(RequestKind::SessionTroubleshooting), "session_troubleshooting");
    EXPECT_EQ(
        ben::ai::to_string(RequestKind::SessionTroubleshootingWithHistory), "session_troubleshooting_with_history");
}

TEST(ReplySource, IsTheLocalStandInUnlessSaidOtherwise)
{
    EXPECT_TRUE(std::holds_alternative<reply_source::LocalStandIn>(ReplySource{}));
    EXPECT_EQ(ReplySource(reply_source::Anthropic{.model = "m"}), ReplySource(reply_source::Anthropic{.model = "m"}));
    EXPECT_NE(ReplySource(reply_source::Anthropic{.model = "m"}), ReplySource(reply_source::Anthropic{.model = "n"}));
    EXPECT_NE(ReplySource(reply_source::Anthropic{.model = "m"}), ReplySource{});
    EXPECT_EQ(ProviderError{.message = "x"}, ProviderError{.message = "x"});
}

TEST(RequestClassifier, SendsTheLineAsTypedAndReturnsTheProvidersAnswer)
{
    for (const RequestKind kind :
         {RequestKind::CommandAssistance, RequestKind::SessionTroubleshooting,
          RequestKind::SessionTroubleshootingWithHistory})
    {
        const RecordingClassifier provider(kind);
        EXPECT_EQ(RequestClassifier(provider).classify("  why did   that fail?", {}), ClassificationResult(kind));
        ASSERT_EQ(provider.requests.size(), 1U);
        EXPECT_EQ(provider.requests[0].line(), "  why did   that fail?");
    }
    const RecordingClassifier failing(std::unexpected(ProviderError{.message = "refused"}));
    EXPECT_EQ(
        RequestClassifier(failing).classify("x", {}),
        ClassificationResult(std::unexpected(ProviderError{.message = "refused"})));
    EXPECT_EQ(failing.requests.size(), 1U) << "asked once: nothing is retried";
}

TEST(RequestClassifier, ABlankLineAsksNothing)
{
    const RecordingClassifier provider(RequestKind::CommandAssistance);
    for (const std::string& line : {std::string(), std::string("   "), std::string("\t \u3000")})
    {
        const ClassificationResult result = RequestClassifier(provider).classify(line, {});
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error().message, "there is no request on the line; nothing was sent");
    }
    EXPECT_TRUE(provider.requests.empty());
}

TEST(RequestClassifier, PassesItsStopToTheProvider)
{
    const RecordingClassifier provider(RequestKind::CommandAssistance);
    std::stop_source stop;
    stop.request_stop();
    static_cast<void>(RequestClassifier(provider).classify("x", stop.get_token()));
    EXPECT_TRUE(provider.stopped);
}

TEST(LocalStandIn, ClassifiesEveryRequestAsCommandAssistanceAtOnce)
{
    const LocalStandIn stand_in(1h);
    EXPECT_EQ(stand_in.source(), ReplySource(reply_source::LocalStandIn{}));
    EXPECT_EQ(
        stand_in.classify(ClassificationRequest("why did my last command fail"), {}),
        ClassificationResult(RequestKind::CommandAssistance));
    std::stop_source stop;
    stop.request_stop();
    EXPECT_FALSE(stand_in.classify(ClassificationRequest("x"), stop.get_token()).has_value());
}

TEST(LocalStandIn, WaitsBeforeGivingCommands)
{
    EXPECT_EQ(LocalStandIn().delay, std::chrono::milliseconds(1s));
    const LocalStandIn stand_in(50ms);
    const auto start = std::chrono::steady_clock::now();
    ASSERT_TRUE(stand_in.generate_commands(ben::ai::CommandRequest("x", {}), {}).has_value());
    EXPECT_GE(std::chrono::steady_clock::now() - start, 50ms);
}

} // namespace
