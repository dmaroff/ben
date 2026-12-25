// `CurlTransport` against a small HTTP server on the loopback interface. Nothing else on the
// network is touched.

#include "curl_transport.hpp"

#include "ben/anthropic.hpp"

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using ben::ai::CurlSettings;
using ben::ai::CurlTransport;
using ben::ai::HttpMethod;
using ben::ai::HttpRequest;
using namespace std::chrono_literals;

// The tests must never go through a proxy from the environment, however they are started.
const bool kNoProxy = setenv("no_proxy", "*", 1) == 0 && setenv("NO_PROXY", "*", 1) == 0;

// The longest any wait in these tests may take, so a broken test fails instead of hanging.
constexpr int kWaitLimitMs = 5000;

// A socket, closed when the owner goes.
class Socket
{
public:
    explicit Socket(int fd = -1) : fd_(fd)
    {
    }
    Socket(Socket&& other) noexcept : fd_(std::exchange(other.fd_, -1))
    {
    }
    Socket& operator=(Socket&& other) noexcept
    {
        if (this != &other)
        {
            reset(std::exchange(other.fd_, -1));
        }
        return *this;
    }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket()
    {
        reset(-1);
    }

    [[nodiscard]] int get() const
    {
        return fd_;
    }

private:
    void reset(int fd)
    {
        if (fd_ >= 0)
        {
            close(fd_);
        }
        fd_ = fd;
    }

    int fd_;
};

#if !defined(SOCK_CLOEXEC)
// macOS has no `SOCK_CLOEXEC`, `SOCK_NONBLOCK` or `accept4`: the same flags are set on the new
// descriptor with `fcntl`. Returns `descriptor`, or -1 (closing it) if a flag cannot be set.
int with_flags(int descriptor, bool non_blocking)
{
    if (descriptor < 0)
    {
        return descriptor;
    }
    const int status_flags = ::fcntl(descriptor, F_GETFL);
    if (::fcntl(descriptor, F_SETFD, FD_CLOEXEC) != 0 || status_flags == -1 ||
        (non_blocking && ::fcntl(descriptor, F_SETFL, status_flags | O_NONBLOCK) != 0))
    {
        ::close(descriptor);
        return -1;
    }
    return descriptor;
}
#endif

// A close-on-exec TCP socket, non-blocking if asked.
int tcp_socket(bool non_blocking = false)
{
#if defined(SOCK_CLOEXEC)
    return socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | (non_blocking ? SOCK_NONBLOCK : 0), 0);
#else
    return with_flags(socket(AF_INET, SOCK_STREAM, 0), non_blocking);
#endif
}

// The next connection on `listener`, close-on-exec.
int accept_connection(int listener)
{
#if defined(SOCK_CLOEXEC)
    return accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
#else
    return with_flags(accept(listener, nullptr, nullptr), false);
#endif
}

// A socket bound to 127.0.0.1 on a port the system chose, and that port.
std::pair<Socket, int> bound_loopback_socket()
{
    Socket socket_fd(tcp_socket());
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (socket_fd.get() < 0 || bind(socket_fd.get(), reinterpret_cast<sockaddr*>(&address), sizeof address) != 0)
    {
        return {Socket(), 0};
    }
    socklen_t length = sizeof address;
    getsockname(socket_fd.get(), reinterpret_cast<sockaddr*>(&address), &length);
    return {std::move(socket_fd), ntohs(address.sin_port)};
}

bool wait_readable(int fd, int timeout_ms = kWaitLimitMs)
{
    pollfd entry{.fd = fd, .events = POLLIN, .revents = 0};
    return poll(&entry, 1, timeout_ms) > 0;
}

// False once the client has gone.
bool send_text(int fd, std::string_view text)
{
    while (!text.empty())
    {
        const ssize_t written = send(fd, text.data(), text.size(), MSG_NOSIGNAL);
        if (written <= 0)
        {
            return false;
        }
        text.remove_prefix(static_cast<std::size_t>(written));
    }
    return true;
}

// One piece of a chunked body.
std::string chunk(std::string_view data)
{
    return std::format("{:x}\r\n{}\r\n", data.size(), data);
}

// Waits until the client closes the connection, or the wait limit passes.
void wait_for_close(int fd)
{
    char buffer[256];
    while (wait_readable(fd) && recv(fd, buffer, sizeof buffer, 0) > 0)
    {
    }
}

// Accepts one connection, reads one request, and answers it with `script`.
class LoopbackServer
{
public:
    using Script = std::function<void(int fd)>;

    // Waits up to `accept_wait_ms` for the connection.
    explicit LoopbackServer(Script script, int accept_wait_ms = kWaitLimitMs)
    {
        auto [listener, port] = bound_loopback_socket();
        port_ = port;
        if (listener.get() < 0 || listen(listener.get(), 1) != 0)
        {
            ADD_FAILURE() << "no loopback socket";
            return;
        }
        thread_ = std::jthread(
            [listener = std::move(listener), script = std::move(script), accept_wait_ms, this]
            {
                if (!wait_readable(listener.get(), accept_wait_ms))
                {
                    return;
                }
                const Socket connection(accept_connection(listener.get()));
                connected_ = true;
                request_.set_value(read_request(connection.get()));
                script(connection.get());
            });
    }

    [[nodiscard]] std::string url() const
    {
        return std::format("http://127.0.0.1:{}/v1/messages", port_);
    }

    // The request as the server read it, once it has.
    std::string request()
    {
        auto future = request_.get_future();
        return future.wait_for(std::chrono::milliseconds(kWaitLimitMs)) == std::future_status::ready ? future.get()
                                                                                                     : "";
    }

    // Waits for the server to finish, then says whether anything connected.
    bool was_connected()
    {
        thread_ = {};
        return connected_;
    }

private:
    static std::string read_request(int fd)
    {
        std::string request;
        char buffer[4096];
        std::size_t body_size = 0;
        std::size_t header_end = std::string::npos;
        while (header_end == std::string::npos || request.size() < header_end + 4 + body_size)
        {
            if (!wait_readable(fd))
            {
                break;
            }
            const ssize_t count = recv(fd, buffer, sizeof buffer, 0);
            if (count <= 0)
            {
                break;
            }
            request.append(buffer, static_cast<std::size_t>(count));
            if (header_end == std::string::npos && (header_end = request.find("\r\n\r\n")) != std::string::npos)
            {
                const std::size_t length = request.find("Content-Length: ");
                if (length != std::string::npos && length < header_end)
                {
                    body_size = std::stoul(request.substr(length + 16));
                }
            }
        }
        return request;
    }

    int port_ = 0;
    std::promise<std::string> request_;
    std::atomic<bool> connected_ = false;
    std::jthread thread_;
};

// Everything the sink received.
struct Received
{
    std::string body;
    std::vector<int> statuses;
};

ben::ai::BodySink collect(Received& received, bool keep_going = true)
{
    return [&received, keep_going](int status, std::string_view piece)
    {
        received.statuses.push_back(status);
        received.body.append(piece);
        return keep_going;
    };
}

HttpRequest request_to(const std::string& url)
{
    return HttpRequest{
        .url = url,
        .headers = {{"x-api-key", "test-key-not-real"}, {"content-type", "application/json"}},
        .body = R"({"question":"hi"})",
    };
}

CurlSettings test_settings()
{
    return CurlSettings{.connect_timeout = 2s, .idle_timeout = 3s, .request_timeout = 4s, .allow_plain_http = true};
}

const std::string kStreamHeaders = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                                   "Transfer-Encoding: chunked\r\n\r\n";

TEST(CurlTransport, SendsTheRequestAndPassesOnTheBodyAsItArrives)
{
    ASSERT_TRUE(kNoProxy);
    LoopbackServer server(
        [](int fd)
        {
            send_text(fd, kStreamHeaders);
            for (std::string_view piece : {"event: ping\n", "data: {}\n\n", "last"})
            {
                send_text(fd, chunk(piece));
                std::this_thread::sleep_for(20ms);
            }
            send_text(fd, "0\r\n\r\n");
        });
    Received received;
    const auto sent =
        CurlTransport(test_settings()).send(request_to(server.url()), collect(received), std::stop_token{});
    ASSERT_TRUE(sent.has_value()) << sent.error().message;
    EXPECT_EQ(*sent, 200);
    EXPECT_EQ(received.body, "event: ping\ndata: {}\n\nlast");
    EXPECT_EQ(received.statuses.front(), 200);

    // Checked piece by piece, so a failure never prints the request and its key.
    const std::string request = server.request();
    EXPECT_TRUE(request.starts_with("POST /v1/messages HTTP/1.1\r\n"));
    EXPECT_NE(request.find("\r\nx-api-key: test-key-not-real\r\n"), std::string::npos);
    EXPECT_NE(request.find("\r\ncontent-type: application/json\r\n"), std::string::npos);
    EXPECT_TRUE(request.ends_with("\r\n\r\n{\"question\":\"hi\"}"));
    EXPECT_EQ(request.find("Expect:"), std::string::npos);
    EXPECT_EQ(request.find("Accept-Encoding:"), std::string::npos);
}

TEST(CurlTransport, AGetRequestSendsNoBody)
{
    LoopbackServer server(
        [](int fd)
        {
            send_text(fd, "HTTP/1.1 200 OK\r\nContent-Length: 11\r\n\r\n{\"data\":[]}");
        });
    HttpRequest request{
        .url = server.url() + "?limit=1000",
        .headers = {{"x-api-key", "test-key-not-real"}},
        .body = {},
        .method = HttpMethod::Get,
    };
    Received received;
    const auto sent = CurlTransport(test_settings()).send(request, collect(received), std::stop_token{});
    ASSERT_TRUE(sent.has_value()) << sent.error().message;
    EXPECT_EQ(*sent, 200);
    EXPECT_EQ(received.body, "{\"data\":[]}");

    const std::string text = server.request();
    EXPECT_TRUE(text.starts_with("GET /v1/messages?limit=1000 HTTP/1.1\r\n"));
    EXPECT_NE(text.find("\r\nx-api-key: test-key-not-real\r\n"), std::string::npos);
    EXPECT_EQ(text.find("Content-Length"), std::string::npos);
    EXPECT_EQ(text.find("Content-Type"), std::string::npos);
    EXPECT_TRUE(text.ends_with("\r\n\r\n"));
}

TEST(CurlTransport, AGetRequestWithABodyIsRefusedBeforeConnecting)
{
    LoopbackServer server(
        [](int /*fd*/)
        {
        },
        200);
    HttpRequest request = request_to(server.url());
    request.method = HttpMethod::Get;
    Received received;
    const auto sent = CurlTransport(test_settings()).send(request, collect(received), std::stop_token{});
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, std::nullopt);
    EXPECT_EQ(sent.error().message, "a GET request cannot have a body");
    EXPECT_FALSE(server.was_connected());
}

TEST(CurlTransport, AnErrorStatusIsAResponseToo)
{
    LoopbackServer server(
        [](int fd)
        {
            send_text(fd, "HTTP/1.1 404 Not Found\r\nContent-Length: 7\r\n\r\nmissing");
        });
    Received received;
    const auto sent =
        CurlTransport(test_settings()).send(request_to(server.url()), collect(received), std::stop_token{});
    ASSERT_TRUE(sent.has_value()) << sent.error().message;
    EXPECT_EQ(*sent, 404);
    EXPECT_EQ(received.body, "missing");
}

TEST(CurlTransport, TheSinkCanStopTheTransfer)
{
    LoopbackServer server(
        [](int fd)
        {
            send_text(fd, kStreamHeaders + chunk("first"));
            // The rest would never come: the client has to close the connection.
            wait_for_close(fd);
        });
    Received received;
    const auto start = std::chrono::steady_clock::now();
    const auto sent =
        CurlTransport(test_settings()).send(request_to(server.url()), collect(received, false), std::stop_token{});
    ASSERT_TRUE(sent.has_value()) << sent.error().message;
    EXPECT_EQ(*sent, 200);
    EXPECT_EQ(received.body, "first");
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
}

TEST(CurlTransport, ASinkThatThrowsEndsTheTransfer)
{
    LoopbackServer server(
        [](int fd)
        {
            send_text(fd, kStreamHeaders + chunk("first"));
            wait_for_close(fd);
        });
    const auto sent = CurlTransport(test_settings())
                          .send(
                              request_to(server.url()),
                              [](int /*status*/, std::string_view /*piece*/) -> bool
                              {
                                  throw std::runtime_error("no");
                              },
                              std::stop_token{});
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, 200);
    EXPECT_EQ(sent.error().message, "the response could not be handled");
}

TEST(CurlTransport, APeerThatDisconnectsIsReported)
{
    // During the body.
    LoopbackServer mid_body(
        [](int fd)
        {
            send_text(fd, "HTTP/1.1 200 OK\r\nContent-Length: 100\r\n\r\nonly some");
        });
    Received received;
    auto sent = CurlTransport(test_settings()).send(request_to(mid_body.url()), collect(received), std::stop_token{});
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, 200);
    EXPECT_EQ(sent.error().message, "Peer disconnected");
    EXPECT_EQ(received.body, "only some");

    // Before any response.
    LoopbackServer no_response(
        [](int /*fd*/)
        {
        });
    sent = CurlTransport(test_settings()).send(request_to(no_response.url()), collect(received), std::stop_token{});
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, std::nullopt);
    EXPECT_EQ(sent.error().message, "io: Peer disconnected");
}

TEST(CurlTransport, SilenceLongerThanTheIdleLimitEndsTheTransfer)
{
    LoopbackServer server(
        [](int fd)
        {
            send_text(fd, kStreamHeaders + chunk("first"));
            wait_for_close(fd);
        });
    CurlSettings settings = test_settings();
    settings.idle_timeout = 300ms;
    Received received;
    const auto start = std::chrono::steady_clock::now();
    const auto sent = CurlTransport(settings).send(request_to(server.url()), collect(received), std::stop_token{});
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, 200);
    EXPECT_EQ(sent.error().message, "timeout: per read");
    // libcurl checks about once a second while nothing arrives.
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2500ms);
}

TEST(CurlTransport, DataTricklingInStaysWithinTheIdleLimitButNotTheOverallLimit)
{
    LoopbackServer server(
        [](int fd)
        {
            send_text(fd, kStreamHeaders);
            // One byte every 200 ms: far below any useful speed, but never silent for long.
            for (int count = 0; count < 25 && send_text(fd, chunk(".")); ++count)
            {
                std::this_thread::sleep_for(200ms);
            }
        });
    CurlSettings settings = test_settings();
    settings.idle_timeout = 700ms;
    settings.request_timeout = 1500ms;
    Received received;
    const auto start = std::chrono::steady_clock::now();
    const auto sent = CurlTransport(settings).send(request_to(server.url()), collect(received), std::stop_token{});
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, 200);
    EXPECT_EQ(sent.error().message, "timeout: global");
    EXPECT_GE(received.body.size(), 4U);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 3s);
}

TEST(CurlTransport, ARefusedConnectionIsAnOperatingSystemError)
{
    // A port that was free a moment ago, with nothing listening on it.
    int port = 0;
    {
        auto [unused, free_port] = bound_loopback_socket();
        port = free_port;
    }
    Received received;
    const auto sent =
        CurlTransport(test_settings())
            .send(
                request_to(std::format("http://127.0.0.1:{}/v1/messages", port)), collect(received), std::stop_token{});
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, std::nullopt);
    // The platform's own number: 111 on Linux, 61 on macOS.
    EXPECT_EQ(sent.error().message, std::format("io: Connection refused (os error {})", ECONNREFUSED));
}

TEST(CurlTransport, PlainHttpIsRefusedUnlessAllowed)
{
    LoopbackServer server(
        [](int /*fd*/)
        {
        },
        500);
    Received received;
    const auto sent = CurlTransport().send(request_to(server.url()), collect(received), std::stop_token{});
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, std::nullopt);
    EXPECT_FALSE(sent.error().message.empty());
    EXPECT_TRUE(received.body.empty());
    // The server gives up waiting after half a second.
    EXPECT_FALSE(server.was_connected());
}

// Runs `send` on its own thread, as Ben's worker does, so the test can stop it.
class BackgroundPost
{
public:
    BackgroundPost(CurlSettings settings, HttpRequest request, ben::ai::BodySink sink)
        : thread_(
              [this, settings, request = std::move(request), sink = std::move(sink)]
              {
                  result_ = CurlTransport(settings).send(request, sink, stop_.get_token());
                  done_ = true;
              })
    {
    }

    // Asks the transfer to stop, then waits for it, and returns how long that took.
    std::chrono::steady_clock::duration stop_and_wait()
    {
        const auto stopped = std::chrono::steady_clock::now();
        stop_.request_stop();
        stop_.request_stop();
        thread_.join();
        return std::chrono::steady_clock::now() - stopped;
    }

    [[nodiscard]] bool done() const
    {
        return done_;
    }

    [[nodiscard]] const std::optional<std::expected<int, ben::ai::TransportError>>& result() const
    {
        return result_;
    }

private:
    std::stop_source stop_;
    std::optional<std::expected<int, ben::ai::TransportError>> result_;
    std::atomic<bool> done_ = false;
    // Declared last, so it is joined before the members it uses are destroyed.
    std::jthread thread_;
};

// libcurl notices a stop in its progress callback, about once a second while nothing moves.
// The limit allows for a slow machine; the report gives the times measured.
constexpr auto kStopLimit = 3s;

TEST(CurlTransport, AStopRequestedBeforehandSendsNothing)
{
    LoopbackServer server(
        [](int /*fd*/)
        {
        },
        500);
    std::stop_source stop;
    stop.request_stop();
    Received received;
    const auto sent =
        CurlTransport(test_settings()).send(request_to(server.url()), collect(received), stop.get_token());
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, std::nullopt);
    EXPECT_EQ(sent.error().message, ben::ai::kStoppedMessage);
    EXPECT_FALSE(server.was_connected()) << "nothing was sent";
}

TEST(CurlTransport, AStopEndsATransferWaitingForTheResponse)
{
    // The server reads the request and never answers.
    LoopbackServer server(
        [](int fd)
        {
            wait_for_close(fd);
        });
    CurlSettings settings = test_settings();
    settings.idle_timeout = 60s;
    settings.request_timeout = 120s;
    Received received;
    BackgroundPost post(settings, request_to(server.url()), collect(received));
    ASSERT_FALSE(server.request().empty()) << "the request should arrive";
    std::this_thread::sleep_for(200ms);
    ASSERT_FALSE(post.done());

    const auto took = post.stop_and_wait();
    EXPECT_LT(took, kStopLimit);
    RecordProperty("stop_ms", std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(took).count()));
    ASSERT_TRUE(post.result().has_value());
    ASSERT_FALSE(post.result()->has_value());
    EXPECT_EQ(post.result()->error().status, std::nullopt);
    EXPECT_EQ(post.result()->error().message, ben::ai::kStoppedMessage);
}

TEST(CurlTransport, AStopEndsATransferWhoseResponseHasStarted)
{
    LoopbackServer server(
        [](int fd)
        {
            send_text(fd, kStreamHeaders + chunk("first"));
            wait_for_close(fd);
        });
    CurlSettings settings = test_settings();
    settings.idle_timeout = 60s;
    settings.request_timeout = 120s;
    std::atomic<bool> started = false;
    BackgroundPost post(
        settings, request_to(server.url()),
        [&started](int /*status*/, std::string_view /*piece*/)
        {
            started = true;
            return true;
        });
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!started && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(10ms);
    }
    ASSERT_TRUE(started);

    const auto took = post.stop_and_wait();
    EXPECT_LT(took, kStopLimit);
    RecordProperty("stop_ms", std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(took).count()));
    ASSERT_TRUE(post.result().has_value());
    ASSERT_FALSE(post.result()->has_value());
    EXPECT_EQ(post.result()->error().status, 200);
    EXPECT_EQ(post.result()->error().message, ben::ai::kStoppedMessage);
}

TEST(CurlTransport, AStopEndsATransferThatIsStillConnecting)
{
    // A listener whose queue of connections waiting to be accepted is full, and that never
    // accepts: Linux then drops new connection requests, so a connect stays in progress
    // while the client retries. All of it on the loopback interface.
    auto [listener, port] = bound_loopback_socket();
    ASSERT_GE(listener.get(), 0);
    ASSERT_EQ(listen(listener.get(), 0), 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(static_cast<std::uint16_t>(port));
    const auto connect_without_waiting = [&address]
    {
        Socket client(tcp_socket(true));
        connect(client.get(), reinterpret_cast<const sockaddr*>(&address), sizeof address);
        return client;
    };
    std::vector<Socket> fillers;
    for (int count = 0; count < 3; ++count)
    {
        fillers.push_back(connect_without_waiting());
    }
    std::this_thread::sleep_for(100ms);
    // A probe shows that the queue is full: its connect does not complete.
    const Socket probe = connect_without_waiting();
    pollfd entry{.fd = probe.get(), .events = POLLOUT, .revents = 0};
    ASSERT_EQ(poll(&entry, 1, 300), 0) << "the listener should not complete new connections";

    CurlSettings settings = test_settings();
    settings.connect_timeout = 10s;
    settings.idle_timeout = 60s;
    settings.request_timeout = 120s;
    Received received;
    BackgroundPost post(settings, request_to(std::format("http://127.0.0.1:{}/v1/messages", port)), collect(received));
    std::this_thread::sleep_for(500ms);
    ASSERT_FALSE(post.done());

    const auto took = post.stop_and_wait();
    EXPECT_LT(took, kStopLimit);
    RecordProperty("stop_ms", std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(took).count()));
    ASSERT_TRUE(post.result().has_value());
    ASSERT_FALSE(post.result()->has_value());
    EXPECT_EQ(post.result()->error().status, std::nullopt);
    EXPECT_EQ(post.result()->error().message, ben::ai::kStoppedMessage) << "not a connect timeout";
    EXPECT_TRUE(received.body.empty());
}

// Sends every request to `url`, the loopback server, through `CurlTransport`.
class LoopbackTransport final : public ben::ai::Transport
{
public:
    explicit LoopbackTransport(std::string url) : url_(std::move(url))
    {
    }

    [[nodiscard]] std::expected<int, ben::ai::TransportError> send(
        const HttpRequest& request,
        const ben::ai::BodySink& sink,
        std::stop_token stop) const override
    {
        HttpRequest redirected = request;
        redirected.url = url_;
        CurlSettings settings = test_settings();
        settings.idle_timeout = 60s;
        settings.request_timeout = 120s;
        return CurlTransport(settings).send(redirected, sink, std::move(stop));
    }

private:
    std::string url_;
};

TEST(CurlTransport, StoppingTheProviderEndsARequestToAServerThatNeverAnswers)
{
    LoopbackServer server(
        [](int fd)
        {
            wait_for_close(fd);
        });
    ben::ai::AnthropicProvider provider(
        ben::ai::ApiKey::create("sk-ant-test-key-not-real").value(), "claude-test", ben::ai::kDefaultMaxTokens,
        std::make_unique<const LoopbackTransport>(server.url()), 120s);
    std::optional<ben::ai::ClassificationResult> result;
    std::jthread worker(
        [&]
        {
            result = provider.classify(ben::ai::ClassificationRequest("never answered"), {});
        });
    ASSERT_FALSE(server.request().empty()) << "the request should arrive";
    std::this_thread::sleep_for(200ms);

    const auto stopped = std::chrono::steady_clock::now();
    provider.stop();
    provider.stop();
    worker.join();
    const auto took = std::chrono::steady_clock::now() - stopped;
    EXPECT_LT(took, kStopLimit);
    RecordProperty("stop_ms", std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(took).count()));
    ASSERT_TRUE(result.has_value());
    ASSERT_FALSE(result->has_value());
    EXPECT_EQ(result->error().message, "could not reach Anthropic: the request was stopped");
    // A later request sends nothing.
    provider.stop();
    const ben::ai::ClassificationResult later = provider.classify(ben::ai::ClassificationRequest("after the stop"), {});
    ASSERT_FALSE(later.has_value());
    EXPECT_EQ(later.error().message, "could not reach Anthropic: the request was stopped");
}

} // namespace
