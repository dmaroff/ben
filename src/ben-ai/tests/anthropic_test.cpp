#include "ben/anthropic.hpp"

#include "transport.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <format>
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
using ben::ai::HttpMethod;
using ben::ai::HttpRequest;
using ben::ai::ModelInfo;
using ben::ai::ModelListResult;
using ben::ai::Reply;
using ben::ai::ReplyResult;
using ben::ai::Transport;
using ben::ai::TransportError;
using ben::ai::Turn;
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

    [[nodiscard]] std::expected<int, TransportError> send(
        const HttpRequest& request,
        const BodySink& sink,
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
            never.wait(
                lock, stop,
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

AnthropicProvider provider_with(
    Sent& sent,
    FakeResponse response,
    std::optional<std::string_view> key = kKey,
    std::chrono::milliseconds timeout = 120s)
{
    std::optional<ApiKey> api_key = key ? ApiKey::create(std::string(*key)) : std::nullopt;
    return AnthropicProvider(
        std::move(api_key), std::string(kModel), ben::ai::kDefaultMaxTokens,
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

    // Only these fields: with no earlier turns, no history; no shell context, no tools. Keys in byte order, no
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

TEST(AnthropicProvider, EarlierTurnsComeBeforeTheQuestionAsTheConversation)
{
    Sent sent;
    const AnthropicProvider provider = provider_with(sent, ok(reply_stream(R"({"explanation": "hi", "choices": []})")));
    const std::vector<Turn> history = {
        Turn{.question = "what is my shell?", .explanation = "Probably Bash.", .choices = {}},
        Turn{
            .question = "list files",
            .explanation = "Use ls.",
            .choices = {{.label = "List", .command = "ls"}, {.label = "All", .command = "ls -a"}},
        },
    };
    ASSERT_TRUE(provider.reply(ChatRequest("use the second one", history)).has_value());
    ASSERT_EQ(sent.requests.size(), 1U);

    // Only these fields, and only the turns' questions and replies in the messages.
    const json expected = {
        {"model", "claude-haiku-5-5"},
        {"max_tokens", 2048},
        {"stream", true},
        {"system", kExpectedPrompt},
        {"output_config", {{"format", {{"type", "json_schema"}, {"schema", expected_schema()}}}}},
        {"messages",
         json::array({
             {{"role", "user"}, {"content", "what is my shell?"}},
             {{"role", "assistant"}, {"content", "Probably Bash."}},
             {{"role", "user"}, {"content", "list files"}},
             {{"role", "assistant"}, {"content", "Use ls.\n\nCommands offered:\n1. List\n   ls\n2. All\n   ls -a"}},
             {{"role", "user"}, {"content", "use the second one"}},
         })},
    };
    EXPECT_EQ(sent.requests[0].body, expected.dump());
}

TEST(AnthropicProvider, AConversationBeyondTheBudgetLosesItsOldestTurnsWhole)
{
    Sent sent;
    const AnthropicProvider provider = provider_with(sent, ok(reply_stream(R"({"explanation": "hi", "choices": []})")));
    const Turn oldest{.question = "oldest", .explanation = std::string(30'000, 'a'), .choices = {}};
    const Turn newest{.question = "newest", .explanation = std::string(30'000, 'b'), .choices = {}};
    ASSERT_TRUE(provider.reply(ChatRequest("now", {oldest, newest})).has_value());
    ASSERT_EQ(sent.requests.size(), 1U);
    const json body = json::parse(sent.requests[0].body);
    ASSERT_EQ(body["messages"].size(), 3U);
    EXPECT_EQ(body["messages"][0]["content"], "newest");
    EXPECT_EQ(body["messages"][1]["content"], newest.explanation) << "never cut";
    EXPECT_EQ(body["messages"][2]["content"], "now");
}

TEST(AnthropicProvider, TheQuestionIsEscapedOnlyWhereJsonRequires)
{
    Sent sent;
    const AnthropicProvider provider = provider_with(sent, ok(reply_stream(R"({"explanation": "hi", "choices": []})")));
    // Control characters, DEL, a slash, and text that is not ASCII.
    ASSERT_TRUE(ask(provider, std::string("a\x01\t\x1f\x7f/\xC3\xA9\xE2\x82\xAC b")).has_value());
    ASSERT_EQ(sent.requests.size(), 1U);
    EXPECT_NE(
        sent.requests[0].body.find(
            R"("content":"a\u0001\t\u001f)"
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
    EXPECT_EQ(
        error_of(ask(provider_with(sent, {.status = 418, .pieces = {body}}))),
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
    EXPECT_EQ(
        error_of(ask(provider_with(sent, ok(stream({text_event(fits), text_event("x")}))))),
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
    EXPECT_EQ(
        error_of(ask(provider_with(sent, ok("data: " + nested(128) + "\n" + reply)))),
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
    EXPECT_EQ(
        provider_with(sent, ok("")).source(),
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
    EXPECT_EQ(printed, "HttpRequest{POST https://example.invalid/, headers: x-api-key, body: 8 bytes}");
    const HttpRequest get{
        .url = "https://example.invalid/models",
        .headers = {{"x-api-key", std::string(kKey)}},
        .body = {},
        .method = HttpMethod::Get};
    EXPECT_EQ(
        testing::PrintToString(get),
        "HttpRequest{GET https://example.invalid/models, headers: x-api-key, body: 0 bytes}");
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

// The model list.

// Answers each request with the next response in turn, and records the requests. A request
// beyond the last response fails the test.
class ScriptedTransport final : public Transport
{
public:
    explicit ScriptedTransport(std::vector<FakeResponse> responses) : responses_(std::move(responses))
    {
    }

    [[nodiscard]] std::expected<int, TransportError> send(
        const HttpRequest& request,
        const BodySink& sink,
        std::stop_token stop) const override
    {
        std::size_t index = 0;
        {
            const std::scoped_lock guard(lock_);
            index = requests_.size();
            requests_.push_back(request);
        }
        if (index >= responses_.size())
        {
            ADD_FAILURE() << "unexpected request " << request;
            return std::unexpected(TransportError{.status = std::nullopt, .message = "no response"});
        }
        const FakeResponse& response = responses_[index];
        if (response.until_stopped)
        {
            std::mutex mutex;
            std::condition_variable_any never;
            std::unique_lock wait_lock(mutex);
            never.wait(
                wait_lock, stop,
                []
                {
                    return false;
                });
            return std::unexpected(
                TransportError{.status = std::nullopt, .message = std::string(ben::ai::kStoppedMessage)});
        }
        if (response.unreachable)
        {
            return std::unexpected(TransportError{.status = std::nullopt, .message = *response.unreachable});
        }
        for (const std::string& piece : response.pieces)
        {
            if (!sink(response.status, piece))
            {
                return response.status;
            }
        }
        if (response.interrupted)
        {
            return std::unexpected(TransportError{.status = response.status, .message = *response.interrupted});
        }
        return response.status;
    }

    [[nodiscard]] std::vector<HttpRequest> requests() const
    {
        const std::scoped_lock guard(lock_);
        return requests_;
    }

private:
    std::vector<FakeResponse> responses_;
    mutable std::mutex lock_;
    mutable std::vector<HttpRequest> requests_;
};

ApiKey test_key()
{
    return ApiKey::create(std::string(kKey)).value();
}

// A page of the list as the API sends it.
std::string model_page(const json& data, bool has_more = false, std::optional<std::string> last_id = std::nullopt)
{
    json page = json::object({{"data", data}, {"has_more", has_more}});
    if (last_id)
    {
        page["last_id"] = *last_id;
    }
    return page.dump();
}

json model_entry(std::string_view id, std::string_view name, std::optional<bool> structured = true)
{
    json entry = json::object({{"type", "model"}, {"id", id}, {"display_name", name}});
    if (structured)
    {
        entry["capabilities"] = json::object({{"structured_outputs", json::object({{"supported", *structured}})}});
    }
    return entry;
}

std::string list_error(std::vector<FakeResponse> responses)
{
    const ScriptedTransport transport(std::move(responses));
    const ModelListResult result = ben::ai::list_anthropic_models(test_key(), transport);
    if (result)
    {
        ADD_FAILURE() << "the list was read";
        return {};
    }
    return result.error().message;
}

TEST(ModelList, OneGetRequestReadsTheModelsInTheApisOrder)
{
    const ScriptedTransport transport({ok(model_page(
        json::array({
            model_entry("claude-opus-5-5", "Claude Opus 5.5"),
            model_entry("claude-haiku-5-5", "Claude Haiku 5.5", false),
            model_entry("claude-old", "Claude Old", std::nullopt),
        })))});
    const ModelListResult result = ben::ai::list_anthropic_models(test_key(), transport);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    EXPECT_EQ(
        *result, (std::vector<ModelInfo>{
                     {.id = "claude-opus-5-5", .display_name = "Claude Opus 5.5", .structured_outputs = true},
                     {.id = "claude-haiku-5-5", .display_name = "Claude Haiku 5.5", .structured_outputs = false},
                     {.id = "claude-old", .display_name = "Claude Old", .structured_outputs = false},
                 }));

    const std::vector<HttpRequest> requests = transport.requests();
    ASSERT_EQ(requests.size(), 1U);
    EXPECT_EQ(
        requests[0], (HttpRequest{
                         .url = "https://api.anthropic.com/v1/models?limit=1000",
                         .headers = {{"x-api-key", std::string(kKey)}, {"anthropic-version", "2026-10-21"}},
                         .body = {},
                         .method = HttpMethod::Get,
                     }));
}

TEST(ModelList, PagesAreFollowedAfterTheLastIdAndRepeatsAreDropped)
{
    const ScriptedTransport transport({
        ok(model_page(json::array({model_entry("model-a", "A"), model_entry("model-b", "B")}), true, "model-b")),
        ok(model_page(json::array({model_entry("model-b", "B again"), model_entry("model-c", "C")}), true, "model-c")),
        ok(model_page(json::array(), false)),
    });
    const ModelListResult result = ben::ai::list_anthropic_models(test_key(), transport);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    std::vector<std::string> ids;
    for (const ModelInfo& model : *result)
    {
        ids.push_back(model.id);
    }
    EXPECT_EQ(ids, (std::vector<std::string>{"model-a", "model-b", "model-c"}));
    EXPECT_EQ(result->at(1).display_name, "B");

    const std::vector<HttpRequest> requests = transport.requests();
    ASSERT_EQ(requests.size(), 3U);
    EXPECT_EQ(requests[1].url, "https://api.anthropic.com/v1/models?limit=1000&after_id=model-b");
    EXPECT_EQ(requests[2].url, "https://api.anthropic.com/v1/models?limit=1000&after_id=model-c");
}

TEST(ModelList, AListLongerThanThePageLimitIsAnErrorNotAPartialList)
{
    std::vector<FakeResponse> pages;
    for (std::size_t page = 0; page < ben::ai::kMaxModelPages; ++page)
    {
        const std::string id = std::format("model-{}", page);
        pages.push_back(ok(model_page(json::array({model_entry(id, id)}), true, id)));
    }
    const ScriptedTransport transport(pages);
    const ModelListResult result = ben::ai::list_anthropic_models(test_key(), transport);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message, "Anthropic's model list was longer than 10 pages");
    EXPECT_EQ(transport.requests().size(), ben::ai::kMaxModelPages);
}

TEST(ModelList, AFailedLaterPageFailsTheWholeList)
{
    EXPECT_EQ(
        list_error(
            {ok(model_page(json::array({model_entry("model-a", "A")}), true, "model-a")),
             FakeResponse{.unreachable = "Connection reset by peer"}}),
        "could not reach Anthropic: Connection reset by peer");
}

TEST(ModelList, EntriesWithoutAUsableIdAreSkipped)
{
    const ScriptedTransport transport({ok(model_page(
        json::array({
            json::object({{"display_name", "no id"}}),
            json::object({{"id", 7}}),
            json::object({{"id", ""}}),
            json::object({{"id", "two words"}}),
            json::object({{"id", "model&limit=1"}}),
            json::object({{"id", "model\x1b[2J"}}),
            "model-text",
            json::array({"model-array"}),
            nullptr,
            model_entry("model-kept", "Kept"),
        })))});
    const ModelListResult result = ben::ai::list_anthropic_models(test_key(), transport);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    ASSERT_EQ(result->size(), 1U);
    EXPECT_EQ(result->front().id, "model-kept");
}

TEST(ModelList, StructuredOutputsCountOnlyWhenTheApiSaysTrue)
{
    json odd_capabilities = json::array({
        json::object({{"id", "no-capabilities"}}),
        json::object({{"id", "capabilities-text"}, {"capabilities", "structured_outputs"}}),
        json::object({{"id", "no-supported"}, {"capabilities", {{"structured_outputs", json::object()}}}}),
        json::object({{"id", "supported-text"}, {"capabilities", {{"structured_outputs", {{"supported", "true"}}}}}}),
        json::object({{"id", "supported-one"}, {"capabilities", {{"structured_outputs", {{"supported", 1}}}}}}),
        json::object({{"id", "supported-true"}, {"capabilities", {{"structured_outputs", {{"supported", true}}}}}}),
    });
    const ScriptedTransport transport({ok(model_page(odd_capabilities))});
    const ModelListResult result = ben::ai::list_anthropic_models(test_key(), transport);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    ASSERT_EQ(result->size(), 6U);
    for (const ModelInfo& model : *result)
    {
        EXPECT_EQ(model.structured_outputs, model.id == "supported-true") << model.id;
        // No name given: the ID stands in.
        EXPECT_EQ(model.display_name, model.id);
    }
}

TEST(ModelList, DisplayNamesKeepOnlyCharactersThatAreSafeToShow)
{
    const std::string long_name = std::string(60, 'a') + "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9";
    const ScriptedTransport transport({ok(model_page(
        json::array({
            model_entry("model-escape", "\x1b[31mRed\x1b[0m\x07"),
            model_entry(
                "model-lines", "One\nTwo\r\tThree\xE2\x80\xA8"
                               "Four"),
            model_entry(
                "model-c1", "C1\xC2\x9B"
                            "31m"),
            model_entry(
                "model-bidi", "Name\xE2\x80\xAE"
                              "gnp.exe\xE2\x81\xA6"
                              "x\xE2\x81\xA9\xE2\x80\x8F"),
            model_entry("model-long", long_name),
            model_entry("model-blank", " \t "),
            model_entry("model-controls", "\x1b\x07\x7F"),
            model_entry("model-unicode", "Modèle \xE2\x9C\x93 \xF0\x9F\x98\x80"),
        })))});
    const ModelListResult result = ben::ai::list_anthropic_models(test_key(), transport);
    ASSERT_TRUE(result.has_value()) << result.error().message;
    ASSERT_EQ(result->size(), 8U);
    EXPECT_EQ(result->at(0).display_name, "[31mRed[0m");
    EXPECT_EQ(result->at(1).display_name, "OneTwoThreeFour");
    EXPECT_EQ(result->at(2).display_name, "C131m");
    EXPECT_EQ(result->at(3).display_name, "Namegnp.exex");
    EXPECT_EQ(result->at(4).display_name, std::string(60, 'a') + "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9");
    EXPECT_EQ(result->at(5).display_name, "model-blank");
    EXPECT_EQ(result->at(6).display_name, "model-controls");
    EXPECT_EQ(result->at(7).display_name, "Modèle \xE2\x9C\x93 \xF0\x9F\x98\x80");
}

TEST(ModelList, APageNotInTheExpectedFormIsRefused)
{
    const std::string deep = std::string(200, '[') + std::string(200, ']');
    for (const std::string& body : std::vector<std::string>{
             "",
             "not json",
             "\xEF\xBB\xBF" + model_page(json::array()),
             "[]",
             R"({"has_more": false})",
             R"({"data": {}, "has_more": false})",
             R"({"data": []})",
             R"({"data": [], "has_more": "no"})",
             R"({"data": [], "has_more": true})",
             R"({"data": [], "has_more": true, "last_id": 5})",
             R"({"data": [], "has_more": true, "last_id": "a&after_id=b"})",
             R"({"data": [], "has_more": true, "last_id": ""})",
             R"({"data": )" + deep + R"(, "has_more": false})",
             R"({"data": [], "has_more": false} trailing)",
             // Display names are only read as valid UTF-8: the parser refuses anything else.
             "{\"data\": [{\"id\": \"m\", \"display_name\": \"\xFF\xFE\"}], \"has_more\": false}",
             "{\"data\": [{\"id\": \"m\", \"display_name\": \"\xE2\x80\"}], \"has_more\": false}",
         })
    {
        EXPECT_EQ(list_error({ok(body)}), "Anthropic's model list was not in the expected form") << body;
    }
}

TEST(ModelList, FailuresBecomeMessagesThatNeverShowTheKey)
{
    EXPECT_EQ(
        list_error({FakeResponse{.status = 401, .pieces = {R"({"error":{"message":"bad key"}})"}}}),
        "Anthropic rejected the API key (401)");
    EXPECT_EQ(list_error({FakeResponse{.status = 403, .pieces = {}}}), "Anthropic rejected the API key (403)");
    EXPECT_EQ(
        list_error({FakeResponse{.status = 429, .pieces = {}}}),
        "Anthropic is rate limiting or overloaded (429); try again later");
    EXPECT_EQ(
        list_error({FakeResponse{.status = 529, .pieces = {}}}),
        "Anthropic is rate limiting or overloaded (529); try again later");
    EXPECT_EQ(
        list_error({FakeResponse{.status = 400, .pieces = {R"({"error":{"message":"no such thing"}})"}}}),
        "Anthropic refused the request (400: no such thing)");
    EXPECT_EQ(
        list_error({FakeResponse{.unreachable = "Could not resolve host"}}),
        "could not reach Anthropic: Could not resolve host");
    EXPECT_EQ(
        list_error({FakeResponse{.pieces = {R"({"data": [)"}, .interrupted = "Connection reset"}}),
        "the model list from Anthropic was interrupted: Connection reset");

    // The key, wherever an error might repeat it.
    const std::string key(kKey);
    for (const std::string& message : {
             list_error({FakeResponse{.status = 400, .pieces = {R"({"error":{"message":"key )" + key + R"("}})"}}}),
             list_error({FakeResponse{.unreachable = "proxy refused " + key}}),
             list_error({FakeResponse{.pieces = {"{"}, .interrupted = "lost " + key}}),
         })
    {
        EXPECT_EQ(message.find(key), std::string::npos);
        EXPECT_NE(message.find("[API key]"), std::string::npos) << "the message keeps its shape";
    }
}

TEST(ModelList, APageLargerThanTheLimitIsRefused)
{
    const std::string piece(512 * 1024, ' ');
    EXPECT_EQ(list_error({FakeResponse{.pieces = {piece, piece, "{}"}}}), "Anthropic's model list was too large");
    // An error response is only read as far as the limit: its detail is not needed whole.
    EXPECT_EQ(
        list_error({FakeResponse{.status = 400, .pieces = {piece, piece, piece}}}),
        "Anthropic refused the request (400: )");
}

TEST(ModelList, AStopBeforeTheListSendsNothing)
{
    std::stop_source stop;
    stop.request_stop();
    const ScriptedTransport transport({});
    const ModelListResult result = ben::ai::list_anthropic_models(test_key(), transport, stop.get_token());
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().message, "could not reach Anthropic: the request was stopped");
    EXPECT_TRUE(transport.requests().empty());
}

TEST(ModelList, AStopFromAnotherThreadEndsTheWait)
{
    const ScriptedTransport transport({FakeResponse{.until_stopped = true}});
    std::stop_source stop;
    std::optional<ModelListResult> result;
    std::jthread worker(
        [&]
        {
            result = ben::ai::list_anthropic_models(test_key(), transport, stop.get_token());
        });
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (transport.requests().empty() && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(1ms);
    }
    const auto stopped = std::chrono::steady_clock::now();
    stop.request_stop();
    worker.join();
    EXPECT_LT(std::chrono::steady_clock::now() - stopped, 1s);
    ASSERT_TRUE(result.has_value());
    ASSERT_FALSE(result->has_value());
    EXPECT_EQ(result->error().message, "could not reach Anthropic: the request was stopped");
}

} // namespace
