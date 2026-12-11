#include "ben/anthropic.hpp"

#include "transport.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace
{

using ben::ai::AnthropicProvider;
using ben::ai::ApiKey;
using ben::ai::BodySink;
using ben::ai::ChatRequest;
using ben::ai::CommandChoice;
using ben::ai::HttpRequest;
using ben::ai::Reply;
using ben::ai::ReplyResult;
using ben::ai::Transport;
using ben::ai::TransportError;
using nlohmann::json;
using namespace std::chrono_literals;

static_assert(!std::is_copy_constructible_v<AnthropicProvider>);
static_assert(std::is_base_of_v<ben::ai::Provider, AnthropicProvider>);

// A made-up key. It never leaves the test process.
constexpr std::string_view kKey = "sk-ant-test-secret";
constexpr std::string_view kModel = "claude-haiku-5-5";

// What the fake transport answers.
struct FakeResponse
{
    // Set: no response came, for this reason.
    std::optional<std::string> unreachable{};
    int status = 200;
    // The body, in the pieces it arrives in.
    std::vector<std::string> pieces{};
    // A pause before each piece after the first.
    std::chrono::milliseconds pause{0};
    // Set: the connection fails after the pieces, for this reason.
    std::optional<std::string> interrupted{};
    // Set: no response comes until the request is stopped.
    bool until_stopped = false;
};

// The requests the fake transport was given. The test owns it; the transport only adds to it.
struct Sent
{
    std::mutex lock;
    std::vector<HttpRequest> requests;
    // Whether the last request could be stopped.
    bool stop_possible = false;
};

class FakeTransport final : public Transport
{
public:
    FakeTransport(Sent& sent, FakeResponse response) : sent_(sent), response_(std::move(response))
    {
    }

    [[nodiscard]] std::expected<int, TransportError> post(const HttpRequest& request, const BodySink& sink,
                                                          std::stop_token stop) const override
    {
        {
            const std::scoped_lock guard(sent_.lock);
            sent_.requests.push_back(request);
            sent_.stop_possible = stop.stop_possible();
        }
        if (response_.until_stopped)
        {
            // Like a server that never answers: only a stop ends the wait.
            std::mutex mutex;
            std::condition_variable_any never;
            std::unique_lock lock(mutex);
            never.wait(lock, stop,
                       []
                       {
                           return false;
                       });
            return std::unexpected(
                TransportError{.status = std::nullopt, .message = std::string(ben::ai::kStoppedMessage)});
        }
        if (response_.unreachable)
        {
            return std::unexpected(TransportError{.status = std::nullopt, .message = *response_.unreachable});
        }
        bool first = true;
        for (const std::string& piece : response_.pieces)
        {
            if (!first)
            {
                std::this_thread::sleep_for(response_.pause);
            }
            first = false;
            if (!sink(response_.status, piece))
            {
                return response_.status;
            }
        }
        if (response_.interrupted)
        {
            return std::unexpected(TransportError{.status = response_.status, .message = *response_.interrupted});
        }
        return response_.status;
    }

private:
    Sent& sent_;
    FakeResponse response_;
};

AnthropicProvider provider_with(Sent& sent, FakeResponse response, std::optional<std::string_view> key = kKey,
                                std::chrono::milliseconds timeout = 120s)
{
    std::optional<ApiKey> api_key = key ? ApiKey::create(std::string(*key)) : std::nullopt;
    return AnthropicProvider(std::move(api_key), std::string(kModel), ben::ai::kDefaultMaxTokens,
                             std::make_unique<const FakeTransport>(sent, std::move(response)), timeout);
}

FakeResponse ok(std::string body)
{
    return FakeResponse{.pieces = {std::move(body)}};
}

// An event stream: each event as its `event:` and `data:` lines and a blank line.
std::string stream(const std::vector<json>& events)
{
    std::string text;
    for (const json& event : events)
    {
        text += "event: " + event["type"].get<std::string>() + "\ndata: " + event.dump() + "\n\n";
    }
    return text;
}

json text_event(std::string_view piece)
{
    return {{"type", "content_block_delta"}, {"index", 1}, {"delta", {{"type", "text_delta"}, {"text", piece}}}};
}

std::vector<json> stop_events(std::string_view reason)
{
    return {
        {{"type", "message_delta"}, {"delta", {{"stop_reason", reason}}}},
        {{"type", "message_stop"}},
    };
}

// A stream whose text is `reply`, ending normally.
std::string reply_stream(std::string_view reply)
{
    std::vector<json> events = {text_event(reply)};
    for (json& event : stop_events("end_turn"))
    {
        events.push_back(std::move(event));
    }
    return stream(events);
}

ReplyResult ask(const AnthropicProvider& provider, std::string question = "hello")
{
    return provider.reply(ChatRequest(std::move(question)));
}

// Fails if `message` shows the test key. The message itself is not printed, so a failure
// cannot show the key either.
testing::AssertionResult hides_key(const std::string& message)
{
    if (message.find(kKey) != std::string::npos)
    {
        return testing::AssertionFailure() << "the message shows the API key";
    }
    return testing::AssertionSuccess();
}

// The error message of `result`, or a note that there is none. Checked for the key first.
std::string error_of(const ReplyResult& result)
{
    if (result)
    {
        return "<a reply>";
    }
    if (!hides_key(result.error().message))
    {
        return "<the message shows the API key>";
    }
    return result.error().message;
}

// The schema every request carries, written out in full.
const json& expected_schema()
{
    static const json schema = json::parse(R"({
        "type": "object",
        "properties": {
            "explanation": {"type": "string", "description": "The answer, in plain text."},
            "choices": {
                "type": "array",
                "description": "Up to three commands the user may choose to run, the best fit first. Return fewer, or none, when fewer fit or no command is needed.",
                "items": {
                    "type": "object",
                    "properties": {
                        "label": {
                            "type": "string",
                            "description": "A few words saying what the command does. For an alternative, say what makes it useful compared with the first."
                        },
                        "command": {
                            "type": "string",
                            "description": "Exactly one Bash command line, with no prompt sign and no explanation."
                        }
                    },
                    "required": ["label", "command"],
                    "additionalProperties": false
                }
            }
        },
        "required": ["explanation", "choices"],
        "additionalProperties": false
    })");
    return schema;
}

constexpr std::string_view kExpectedPrompt =
    "You are the assistant in Ben, an interactive Bash companion. For command-line questions, assume the user is "
    "using Bash unless they ask about another shell. Lead with the most relevant command, then briefly explain what "
    "it does. Use plain text and put commands on their own lines for easy reading in a terminal.\n\n"
    "You can suggest commands. The user decides whether to run them. You have access only to what the user shares "
    "in Chat. If the answer depends on their operating system, current directory, or command output, ask for the "
    "detail you need.";

TEST(AnthropicProvider, TheRequestHoldsTheQuestionExactlyAndNothingElse)
{
    Sent sent;
    const AnthropicProvider provider = provider_with(sent, ok(reply_stream(R"({"explanation": "hi", "choices": []})")));
    // Quotes, a line break and a backslash survive unchanged.
    const std::string question = "what does `ls -la \"$HOME\"` do?\nsecond line \\";
    ASSERT_TRUE(ask(provider, question).has_value());

    ASSERT_EQ(sent.requests.size(), 1U) << "one question is one request";
    const HttpRequest& request = sent.requests[0];
    EXPECT_EQ(request.url, "https://api.anthropic.com/v1/messages");
    ASSERT_EQ(request.headers.size(), 3U);
    EXPECT_EQ(request.headers[0].first, "x-api-key");
    // Compared without printing either side.
    EXPECT_TRUE(request.headers[0].second == kKey) << "the x-api-key header is not the key";
    EXPECT_EQ(request.headers[1], (std::pair<std::string, std::string>("anthropic-version", "2026-10-21")));
    EXPECT_EQ(request.headers[2], (std::pair<std::string, std::string>("content-type", "application/json")));
    EXPECT_EQ(request.body.find(kKey), std::string::npos) << "the key is only in its header";

    // Only these fields: no history, no shell context, no tools. Keys in byte order, no
    // spaces: the exact bytes sent.
    const json expected = {
        {"model", "claude-haiku-5-5"},
        {"max_tokens", 2048},
        {"stream", true},
        {"system", kExpectedPrompt},
        {"output_config", {{"format", {{"type", "json_schema"}, {"schema", expected_schema()}}}}},
        {"messages", json::array({{{"role", "user"}, {"content", question}}})},
    };
    EXPECT_EQ(request.body, expected.dump());
}

TEST(AnthropicProvider, TheQuestionIsEscapedOnlyWhereJsonRequires)
{
    Sent sent;
    const AnthropicProvider provider = provider_with(sent, ok(reply_stream(R"({"explanation": "hi", "choices": []})")));
    // Control characters, DEL, a slash, and text that is not ASCII.
    ASSERT_TRUE(ask(provider, std::string("a\x01\t\x1f\x7f/\xC3\xA9\xE2\x82\xAC b")).has_value());
    ASSERT_EQ(sent.requests.size(), 1U);
    EXPECT_NE(sent.requests[0].body.find(R"("content":"a\u0001\t\u001f)"
                                         "\x7f/\xC3\xA9\xE2\x82\xAC"
                                         R"( b")"),
              std::string::npos);
}

TEST(AnthropicProvider, StreamedTextIsCollectedWithoutThinkingOrKeepAlives)
{
    std::vector<json> events = {
        {{"type", "message_start"}, {"message", {{"content", json::array()}}}},
        {{"type", "content_block_start"}, {"index", 0}, {"content_block", {{"type", "thinking"}, {"thinking", ""}}}},
        {{"type", "content_block_delta"},
         {"index", 0},
         {"delta", {{"type", "thinking_delta"}, {"thinking", "SECRET THOUGHT"}}}},
        {{"type", "content_block_stop"}, {"index", 0}},
        {{"type", "ping"}},
        {{"type", "content_block_start"}, {"index", 1}, {"content_block", {{"type", "text"}, {"text", ""}}}},
        // The reply's JSON arrives in pieces, split inside a string.
        text_event(R"({"explanation": "Use ls -la.\nIt lists)"),
        {{"type", "ping"}},
        text_event(R"( everything.", "choices": [{"label": "List all", )"),
        text_event(R"("command": "ls -la"}]})"),
        {{"type", "content_block_stop"}, {"index", 1}},
    };
    for (json& event : stop_events("end_turn"))
    {
        events.push_back(std::move(event));
    }
    const Reply expected{
        .source = ben::ai::reply_source::Anthropic{.model = "claude-haiku-5-5"},
        .text = "Use ls -la.\nIt lists everything.",
        .choices = {{.label = "List all", .command = "ls -la"}},
    };
    const std::string body = stream(events);
    Sent sent;
    EXPECT_EQ(ask(provider_with(sent, ok(body))), ReplyResult(expected));

    // However the body is split into pieces, the reply is the same.
    for (std::size_t split = 1; split < body.size(); ++split)
    {
        Sent split_sent;
        const FakeResponse response{.pieces = {body.substr(0, split), body.substr(split)}};
        ASSERT_EQ(ask(provider_with(split_sent, response)), ReplyResult(expected)) << "split at " << split;
    }
    FakeResponse bytes;
    for (char byte : body)
    {
        bytes.pieces.emplace_back(1, byte);
    }
    EXPECT_EQ(ask(provider_with(sent, bytes)), ReplyResult(expected));

    // A reply cut off at the limit is incomplete JSON: nothing of it is used.
    std::vector<json> cut = {text_event(R"({"explanation": "The first part)")};
    for (json& event : stop_events("max_tokens"))
    {
        cut.push_back(std::move(event));
    }
    EXPECT_EQ(error_of(ask(provider_with(sent, ok(stream(cut))))), "the reply was cut off at its length limit");
}

TEST(AnthropicProvider, TheLastLineIsReadWithoutALineFeed)
{
    std::string body = stream({text_event(R"({"explanation": "hi", "choices": []})")});
    body += "data: " + json{{"type", "message_stop"}}.dump();
    Sent sent;
    const ReplyResult result = ask(provider_with(sent, ok(body)));
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->text, "hi");
}

TEST(AnthropicProvider, CommandsComeOnlyFromTheChoicesFieldNeverFromTheExplanation)
{
    Sent sent;
    // A command written in the explanation, even in a code block, is only text.
    const ReplyResult code_block = ask(
        provider_with(sent, ok(reply_stream(R"({"explanation": "Run:\n```bash\nrm -rf ~/tmp\n```", "choices": []})"))));
    ASSERT_TRUE(code_block.has_value());
    EXPECT_EQ(code_block->text, "Run:\n```bash\nrm -rf ~/tmp\n```");
    EXPECT_TRUE(code_block->choices.empty());

    // At most three choices: the first three are kept, whatever the model returns. Those
    // after the third are not looked at.
    json many = json::array();
    for (int number = 1; number <= 12; ++number)
    {
        many.push_back({{"label", "choice " + std::to_string(number)}, {"command", "echo " + std::to_string(number)}});
    }
    many.push_back({{"label", "no command"}});
    const ReplyResult limited =
        ask(provider_with(sent, ok(reply_stream(json{{"explanation", ""}, {"choices", many}}.dump()))));
    ASSERT_TRUE(limited.has_value());
    ASSERT_EQ(limited->choices.size(), 3U);
    EXPECT_EQ(limited->choices[2], (CommandChoice{.label = "choice 3", .command = "echo 3"}));

    // Anything else is refused whole, not guessed at.
    const std::pair<std::string_view, std::string_view> refused[] = {
        {"ls -la", "Anthropic's reply was not in the expected form"},
        {R"({"explanation": "x"})", "Anthropic's reply was not in the expected form"},
        {R"({"explanation": "x", "choices": [{"label": "no command"}]})",
         "Anthropic's reply was not in the expected form"},
        {R"({"explanation": 5, "choices": []})", "Anthropic's reply was not in the expected form"},
        {R"(["explanation", "choices"])", "Anthropic's reply was not in the expected form"},
        {R"({"explanation": " ", "choices": []})", "Anthropic sent an empty reply"},
        // Unicode whitespace is blank too.
        {"{\"explanation\": \"\xE3\x80\x80\", \"choices\": []}", "Anthropic sent an empty reply"},
    };
    for (const auto& [text, message] : refused)
    {
        EXPECT_EQ(error_of(ask(provider_with(sent, ok(reply_stream(text))))), message) << text;
    }
}

TEST(AnthropicProvider, FailuresBecomeMessagesThatNeverShowTheKey)
{
    const auto error_body = [](std::string_view message)
    {
        return json{{"type", "error"}, {"error", {{"type", "some_error"}, {"message", message}}}}.dump();
    };
    const std::string key(kKey);
    std::vector<json> refusal = {text_event("partial")};
    for (json& event : stop_events("refusal"))
    {
        refusal.push_back(std::move(event));
    }
    const std::pair<FakeResponse, std::string> cases[] = {
        {{.status = 401, .pieces = {error_body("invalid x-api-key " + key)}}, "Anthropic rejected the API key (401)"},
        {{.status = 403, .pieces = {}}, "Anthropic rejected the API key (403)"},
        {{.status = 529, .pieces = {error_body("Overloaded")}},
         "Anthropic is rate limiting or overloaded (529); try again later"},
        {{.status = 429, .pieces = {}}, "Anthropic is rate limiting or overloaded (429); try again later"},
        {{.status = 500, .pieces = {}}, "Anthropic is rate limiting or overloaded (500); try again later"},
        {{.status = 404, .pieces = {error_body("model: claude-nope")}},
         "Anthropic refused the request (404: model: claude-nope)"},
        {{.status = 400, .pieces = {error_body("bad header " + key)}},
         "Anthropic refused the request (400: bad header [API key])"},
        // An error body that is not JSON, or has no message, or no type either.
        {{.status = 400, .pieces = {"<html>"}}, "Anthropic refused the request (400: )"},
        {{.status = 400, .pieces = {R"({"error": {"type": "invalid_request_error"}})"}},
         "Anthropic refused the request (400: invalid_request_error)"},
        {{.status = 400, .pieces = {R"({"error": 5})"}}, "Anthropic refused the request (400: no details)"},
        // A failure while an error body is read still gives the status's message.
        {{.status = 400, .pieces = {error_body("bad")}, .interrupted = "Peer disconnected"},
         "Anthropic refused the request (400: bad)"},
        {{.status = 200,
          .pieces = {stream(
              {text_event("half"),
               {{"type", "error"}, {"error", {{"type", "overloaded_error"}, {"message", "Overloaded"}}}}})}},
         "Anthropic reported an error (Overloaded)"},
        {ok(stream(refusal)), "Anthropic declined to answer"},
        {ok(stream({text_event("half")})), "the reply from Anthropic ended early"},
        {ok(""), "the reply from Anthropic ended early"},
        {ok(stream(stop_events("end_turn"))), "Anthropic sent an empty reply"},
        {ok("data: {not json\n"), "Anthropic sent an event Ben could not read"},
        {ok("data: \xFF\n"), "Anthropic sent an event Ben could not read"},
        {ok("data: \xEF\xBB\xBF{}\n"), "Anthropic sent an event Ben could not read"},
        {{.status = 200, .pieces = {stream({text_event("half")})}, .interrupted = "Peer disconnected " + key},
         "the reply from Anthropic was interrupted: Peer disconnected [API key]"},
        {{.unreachable = "connection refused while sending " + key},
         "could not reach Anthropic: connection refused while sending [API key]"},
    };
    for (const auto& [response, expected] : cases)
    {
        Sent sent;
        EXPECT_EQ(error_of(ask(provider_with(sent, response))), expected);
    }
}

TEST(AnthropicProvider, AnApiMessageIsShortenedToTwoHundredCharacters)
{
    // Two-byte characters: the cut counts characters, not bytes, and never splits one.
    std::string long_message;
    for (int count = 0; count < 250; ++count)
    {
        long_message += "\xC3\xA9";
    }
    const std::string body = json{{"error", {{"message", long_message}}}}.dump();
    Sent sent;
    EXPECT_EQ(error_of(ask(provider_with(sent, {.status = 418, .pieces = {body}}))),
              "Anthropic refused the request (418: " + long_message.substr(0, 400) + ")");
}

TEST(AnthropicProvider, KeepAliveEventsAndUnfinishedLinesDoNotOutlastTheTimeLimit)
{
    Sent sent;
    const std::string pings = stream({{{"type", "ping"}}, {{"type", "ping"}}, {{"type", "ping"}}});
    EXPECT_EQ(error_of(ask(provider_with(sent, ok(pings), kKey, 0ms))), "Anthropic took too long to reply");

    // Keep-alive events keep arriving, past the limit.
    FakeResponse keep_alive{.pieces = {}, .pause = 30ms};
    for (int count = 0; count < 20; ++count)
    {
        keep_alive.pieces.push_back(stream({{{"type", "ping"}}}));
    }
    EXPECT_EQ(error_of(ask(provider_with(sent, keep_alive, kKey, 100ms))), "Anthropic took too long to reply");

    // A line that never ends: no line is ever complete, and the limit still holds.
    FakeResponse unfinished{.pieces = {"data: {\"type\": \"ping\""}, .pause = 30ms};
    for (int count = 0; count < 20; ++count)
    {
        unfinished.pieces.emplace_back(" ");
    }
    EXPECT_EQ(error_of(ask(provider_with(sent, unfinished, kKey, 100ms))), "Anthropic took too long to reply");
}

TEST(AnthropicProvider, LongLinesAndLongRepliesAreRefused)
{
    constexpr std::size_t kMaxLine = 1024 * 1024;
    const std::string ping = "data: {\"type\": \"ping\"}";
    // A line of exactly the limit, with its line feed, is read.
    const std::string longest = ping + std::string(kMaxLine - ping.size() - 1, ' ') + "\n";
    Sent sent;
    EXPECT_TRUE(
        ask(provider_with(sent, ok(longest + reply_stream(R"({"explanation": "hi", "choices": []})")))).has_value());
    // One byte more is too long, with or without its line feed.
    const std::string too_long = ping + std::string(kMaxLine - ping.size(), ' ');
    EXPECT_EQ(error_of(ask(provider_with(sent, ok(too_long + "\n")))), "Anthropic sent an event that was too long");
    EXPECT_EQ(error_of(ask(provider_with(sent, ok(too_long)))), "Anthropic sent an event that was too long");

    // The reply's text may be 256 KiB at most.
    constexpr std::size_t kMaxReply = 256 * 1024;
    const std::string fits(kMaxReply, 'x');
    const ReplyResult at_limit = ask(provider_with(sent, ok(stream({text_event(fits)}) + stream(stop_events("x")))));
    EXPECT_EQ(error_of(at_limit), "Anthropic's reply was not in the expected form") << "read whole, then parsed";
    EXPECT_EQ(error_of(ask(provider_with(sent, ok(stream({text_event(fits), text_event("x")}))))),
              "the reply from Anthropic was too long");
}

TEST(AnthropicProvider, DeeplyNestedJsonIsRefused)
{
    // 127 levels of arrays and objects are read; 128 are not.
    const auto nested = [](int levels)
    {
        return R"({"type": "ping", "x": )" + std::string(levels - 1, '[') + std::string(levels - 1, ']') + "}";
    };
    Sent sent;
    const std::string reply = reply_stream(R"({"explanation": "hi", "choices": []})");
    EXPECT_TRUE(ask(provider_with(sent, ok("data: " + nested(127) + "\n" + reply))).has_value());
    EXPECT_EQ(error_of(ask(provider_with(sent, ok("data: " + nested(128) + "\n" + reply)))),
              "Anthropic sent an event Ben could not read");
}

TEST(AnthropicProvider, WithoutAKeyNothingIsSent)
{
    // A blank key cannot be made, so it is no key.
    EXPECT_FALSE(ApiKey::create("").has_value());
    EXPECT_FALSE(ApiKey::create("  ").has_value());
    Sent sent;
    const AnthropicProvider provider = provider_with(sent, {.unreachable = "must not be called"}, std::nullopt);
    EXPECT_EQ(error_of(ask(provider)), "ANTHROPIC_API_KEY is not set; nothing was sent");
    EXPECT_TRUE(sent.requests.empty());
}

TEST(AnthropicProvider, NamesTheModelAsItsSource)
{
    Sent sent;
    EXPECT_EQ(provider_with(sent, ok("")).source(),
              ben::ai::ReplySource(ben::ai::reply_source::Anthropic{.model = "claude-haiku-5-5"}));
    // The real transport is made without touching the network.
    const AnthropicProvider real(ApiKey::create(std::string(kKey)), "claude-x", ben::ai::kDefaultMaxTokens);
    EXPECT_EQ(real.source(), ben::ai::ReplySource(ben::ai::reply_source::Anthropic{.model = "claude-x"}));
}

TEST(AnthropicProvider, ARequestPrintsWithoutItsHeaderValuesOrBody)
{
    const HttpRequest request{
        .url = "https://example.invalid/", .headers = {{"x-api-key", std::string(kKey)}}, .body = "question"};
    const std::string printed = testing::PrintToString(request);
    EXPECT_TRUE(hides_key(printed));
    EXPECT_EQ(printed.find("question"), std::string::npos);
    EXPECT_EQ(printed, "HttpRequest{https://example.invalid/, headers: x-api-key, body: 8 bytes}");
}

TEST(AnthropicProvider, StopIsSafeToCallRepeatedlyAndBeforeAnyRequestAndThenNothingIsSent)
{
    Sent sent;
    AnthropicProvider provider = provider_with(sent, ok(reply_stream(R"({"explanation": "hi", "choices": []})")));
    provider.stop();
    provider.stop();
    provider.stop();
    const ReplyResult result = provider.reply(ChatRequest("anything?"));
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message, "could not reach Anthropic: the request was stopped");
    const std::scoped_lock guard(sent.lock);
    EXPECT_TRUE(sent.requests.empty()) << "nothing reaches the transport after a stop";
}

TEST(AnthropicProvider, StopEndsARequestInProgressFromAnotherThread)
{
    Sent sent;
    AnthropicProvider provider = provider_with(sent, FakeResponse{.until_stopped = true});
    std::optional<ReplyResult> result;
    std::jthread worker(
        [&]
        {
            result = provider.reply(ChatRequest("never answered"));
        });
    // Wait until the request is in the transport, then stop it twice, as a shutdown might.
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        const std::scoped_lock guard(sent.lock);
        if (!sent.requests.empty())
        {
            break;
        }
    }
    const auto stopped = std::chrono::steady_clock::now();
    provider.stop();
    provider.stop();
    worker.join();
    EXPECT_LT(std::chrono::steady_clock::now() - stopped, 1s);
    {
        const std::scoped_lock guard(sent.lock);
        EXPECT_TRUE(sent.stop_possible) << "the transport is given the provider's stop token";
    }
    ASSERT_TRUE(result.has_value());
    ASSERT_FALSE(result->has_value());
    EXPECT_EQ(result->error().message, "could not reach Anthropic: the request was stopped");
}

} // namespace
