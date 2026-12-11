// `CurlTransport`: the real `Transport`, HTTPS through libcurl.

#pragma once

#include "transport.hpp"

#include <chrono>
#include <expected>

namespace ben::ai
{

// The limits of a transfer. Ben uses the defaults; tests shorten them.
struct CurlSettings
{
    std::chrono::milliseconds connect_timeout = kConnectTimeout;
    // The longest wait for the next data, sent or received: a per-read limit, not a
    // minimum speed.
    std::chrono::milliseconds idle_timeout = kIdleTimeout;
    std::chrono::milliseconds request_timeout = kRequestTimeout;
    // Tests talk to a server on the loopback interface over plain HTTP. Ben uses HTTPS
    // only.
    bool allow_plain_http = false;
};

// One libcurl transfer per `post`, so concurrent calls share nothing. HTTP/1.1, no
// redirects, no compression, no `Expect: 100-continue`, certificates checked against the
// system's store. Nothing is logged: libcurl's verbose output stays off.
class CurlTransport final : public Transport
{
public:
    explicit CurlTransport(CurlSettings settings = {});

    // A stop is noticed in libcurl's progress callback, which libcurl calls whenever data
    // moves and about once a second otherwise, connecting included. A transfer usually ends
    // within a second of the request, but that depends on libcurl returning to its loop.
    [[nodiscard]] std::expected<int, TransportError> post(const HttpRequest& request, const BodySink& sink,
                                                          std::stop_token stop) const override;

private:
    CurlSettings settings_;
};

} // namespace ben::ai
