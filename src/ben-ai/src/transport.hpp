// The HTTP seam of `AnthropicProvider` and the model list: they build an `HttpRequest` and
// read the response through a `Transport`. Ben uses `CurlTransport`; tests use a fake one and never
// touch the network.

#pragma once

#include <chrono>
#include <expected>
#include <functional>
#include <optional>
#include <ostream>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ben::ai
{

// How long connecting may take.
inline constexpr std::chrono::milliseconds kConnectTimeout = std::chrono::seconds{10};
// How long the response may go without any data. The API sends keep-alive events while the
// model works, so a longer silence means the connection is gone.
inline constexpr std::chrono::milliseconds kIdleTimeout = std::chrono::seconds{60};
// How long a whole request may take, however often data arrives, so keep-alive events
// cannot leave Chat waiting forever.
inline constexpr std::chrono::milliseconds kRequestTimeout = std::chrono::seconds{120};

enum class HttpMethod
{
    Post,
    // Has no body.
    Get,
};

// One HTTPS request, as built by the provider or the model list. Its headers hold the API
// key.
struct HttpRequest
{
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    HttpMethod method = HttpMethod::Post;

    bool operator==(const HttpRequest&) const = default;
};

// Writes the URL, the header names and the body's size: never a header's value, which may
// be the key, nor the body. GoogleTest uses it to print a request in a failure message.
inline std::ostream& operator<<(std::ostream& stream, const HttpRequest& request)
{
    stream << "HttpRequest{" << (request.method == HttpMethod::Get ? "GET " : "POST ") << request.url << ", headers:";
    for (const auto& [name, value] : request.headers)
    {
        stream << ' ' << name;
    }
    return stream << ", body: " << request.body.size() << " bytes}";
}

// Receives each piece of the response body as it arrives, with the response's status.
// Returning false stops the transfer: the rest of the response is not read.
using BodySink = std::function<bool(int status, std::string_view piece)>;

// The error when a transfer ended because it was asked to stop.
inline constexpr std::string_view kStoppedMessage = "the request was stopped";

// Why the response did not arrive whole.
struct TransportError
{
    // The response's status, when its headers arrived before the failure.
    std::optional<int> status;
    std::string message;
};

// Sends one request at a time per call. Implementations must be safe to call from several
// threads at once, like `Provider`.
class Transport
{
public:
    virtual ~Transport() = default;

    // Sends `request`, a POST or a GET, and passes the response body to `sink` as it arrives. Returns the
    // status once the body has ended or `sink` has stopped it, or why that did not happen.
    // Once `stop` is requested, nothing more is sent: a transfer that has not started does
    // not start, and one in progress ends soon after, while connecting or waiting for data,
    // with `kStoppedMessage`.
    [[nodiscard]] virtual std::expected<int, TransportError> send(const HttpRequest& request, const BodySink& sink,
                                                                  std::stop_token stop) const = 0;

protected:
    Transport() = default;
    Transport(const Transport&) = default;
    Transport& operator=(const Transport&) = default;
};

} // namespace ben::ai
