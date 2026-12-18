// A fake `Transport` for the `AnthropicProvider` tests, and helpers that build the event
// streams it answers with. Nothing here touches the network, and the key is made up.

#pragma once

#include "ben/anthropic.hpp"

#include "transport.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ben::ai::testing
{

using nlohmann::json;
using namespace std::chrono_literals;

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
    // Set: a stop is requested on this once the request has been taken; the reply still comes.
    std::stop_source* stops{};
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
    FakeTransport(Sent& sent, FakeResponse response) : sent_(sent), responses_{std::move(response)}
    {
    }

    // One response for each request in turn, the last for any after them. Not empty.
    FakeTransport(Sent& sent, std::vector<FakeResponse> responses) : sent_(sent), responses_(std::move(responses))
    {
    }

    [[nodiscard]] std::expected<int, TransportError> send(
        const HttpRequest& request,
        const BodySink& sink,
        std::stop_token stop) const override
    {
        std::size_t index = 0;
        {
            const std::scoped_lock guard(sent_.lock);
            index = std::min(sent_.requests.size(), responses_.size() - 1);
            sent_.requests.push_back(request);
            sent_.stop_possible = stop.stop_possible();
        }
        const FakeResponse& response_ = responses_[index];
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
        if (response_.stops != nullptr)
        {
            response_.stops->request_stop();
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
    std::vector<FakeResponse> responses_;
};

inline AnthropicProvider provider_with(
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

// A provider whose requests are answered by `responses` in turn.
inline AnthropicProvider scripted_provider(Sent& sent, std::vector<FakeResponse> responses)
{
    return AnthropicProvider(
        ApiKey::create(std::string(kKey)), std::string(kModel), ben::ai::kDefaultMaxTokens,
        std::make_unique<const FakeTransport>(sent, std::move(responses)), 120s);
}

inline FakeResponse ok(std::string body)
{
    return FakeResponse{.pieces = {std::move(body)}};
}

// An event stream: each event as its `event:` and `data:` lines and a blank line.
inline std::string stream(const std::vector<json>& events)
{
    std::string text;
    for (const json& event : events)
    {
        text += "event: " + event["type"].get<std::string>() + "\ndata: " + event.dump() + "\n\n";
    }
    return text;
}

inline json text_event(std::string_view piece)
{
    return {{"type", "content_block_delta"}, {"index", 1}, {"delta", {{"type", "text_delta"}, {"text", piece}}}};
}

inline std::vector<json> stop_events(std::string_view reason)
{
    return {
        {{"type", "message_delta"}, {"delta", {{"stop_reason", reason}}}},
        {{"type", "message_stop"}},
    };
}

// A stream whose text is `reply`, ending normally.
inline std::string reply_stream(std::string_view reply)
{
    std::vector<json> events = {text_event(reply)};
    for (json& event : stop_events("end_turn"))
    {
        events.push_back(std::move(event));
    }
    return stream(events);
}

// Fails if `message` shows the test key. The message itself is not printed, so a failure
// cannot show the key either.
inline ::testing::AssertionResult hides_key(const std::string& message)
{
    if (message.find(kKey) != std::string::npos)
    {
        return ::testing::AssertionFailure() << "the message shows the API key";
    }
    return ::testing::AssertionSuccess();
}

} // namespace ben::ai::testing
