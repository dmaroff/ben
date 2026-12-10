// `CurlTransport` against a small HTTP server on the loopback interface. Nothing else on the
// network is touched.

#include "curl_transport.hpp"

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <format>
#include <functional>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

using ben::ai::CurlSettings;
using ben::ai::CurlTransport;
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

// A socket bound to 127.0.0.1 on a port the system chose, and that port.
std::pair<Socket, int> bound_loopback_socket()
{
    Socket socket_fd(socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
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
                const Socket connection(accept4(listener.get(), nullptr, nullptr, SOCK_CLOEXEC));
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
    const auto sent = CurlTransport(test_settings()).post(request_to(server.url()), collect(received));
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

TEST(CurlTransport, AnErrorStatusIsAResponseToo)
{
    LoopbackServer server(
        [](int fd)
        {
            send_text(fd, "HTTP/1.1 404 Not Found\r\nContent-Length: 7\r\n\r\nmissing");
        });
    Received received;
    const auto sent = CurlTransport(test_settings()).post(request_to(server.url()), collect(received));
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
    const auto sent = CurlTransport(test_settings()).post(request_to(server.url()), collect(received, false));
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
                          .post(request_to(server.url()),
                                [](int /*status*/, std::string_view /*piece*/) -> bool
                                {
                                    throw std::runtime_error("no");
                                });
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
    auto sent = CurlTransport(test_settings()).post(request_to(mid_body.url()), collect(received));
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, 200);
    EXPECT_EQ(sent.error().message, "Peer disconnected");
    EXPECT_EQ(received.body, "only some");

    // Before any response.
    LoopbackServer no_response(
        [](int /*fd*/)
        {
        });
    sent = CurlTransport(test_settings()).post(request_to(no_response.url()), collect(received));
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
    const auto sent = CurlTransport(settings).post(request_to(server.url()), collect(received));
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
    const auto sent = CurlTransport(settings).post(request_to(server.url()), collect(received));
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
    const auto sent = CurlTransport(test_settings())
                          .post(request_to(std::format("http://127.0.0.1:{}/v1/messages", port)), collect(received));
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, std::nullopt);
    EXPECT_EQ(sent.error().message, "io: Connection refused (os error 111)");
}

TEST(CurlTransport, PlainHttpIsRefusedUnlessAllowed)
{
    LoopbackServer server(
        [](int /*fd*/)
        {
        },
        500);
    Received received;
    const auto sent = CurlTransport().post(request_to(server.url()), collect(received));
    ASSERT_FALSE(sent.has_value());
    EXPECT_EQ(sent.error().status, std::nullopt);
    EXPECT_FALSE(sent.error().message.empty());
    EXPECT_TRUE(received.body.empty());
    // The server gives up waiting after half a second.
    EXPECT_FALSE(server.was_connected());
}

} // namespace
