#include "curl_transport.hpp"

#include <curl/curl.h>

#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <utility>

namespace ben::ai
{

namespace
{

// Owners of libcurl's handles: each is released on every path out of `send`.
struct EasyDeleter
{
    void operator()(CURL* handle) const noexcept
    {
        curl_easy_cleanup(handle);
    }
};
using EasyHandle = std::unique_ptr<CURL, EasyDeleter>;

struct HeaderListDeleter
{
    void operator()(curl_slist* list) const noexcept
    {
        curl_slist_free_all(list);
    }
};
using HeaderList = std::unique_ptr<curl_slist, HeaderListDeleter>;

// Why a transfer ended before libcurl finished it.
enum class Stop
{
    None,
    // The sink asked for no more.
    Sink,
    // No data for `idle_timeout`.
    Idle,
    // The sink threw. The exception cannot pass through libcurl's C frames.
    Failed,
    // The caller asked the transfer to stop.
    Stopped,
};

// The state the callbacks share during one `curl_easy_perform`. They all run on the
// thread that called it.
struct Transfer
{
    CURL* handle = nullptr;
    const BodySink* sink = nullptr;
    std::chrono::milliseconds idle_timeout{};
    std::chrono::steady_clock::time_point last_activity;
    curl_off_t sent = 0;
    // Requested from another thread; read here only.
    std::stop_token stop_requested;
    Stop stop = Stop::None;
};

// libcurl's global state is set up once per process, before the first transfer.
void initialize_curl()
{
    static std::once_flag once;
    std::call_once(once,
                   []
                   {
                       curl_global_init(CURL_GLOBAL_DEFAULT);
                   });
}

int response_status(CURL* handle)
{
    long code = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &code);
    return static_cast<int>(code);
}

// Called with each piece of the body. Any other return value than `size * count` makes
// libcurl stop the transfer.
std::size_t receive_body(char* data, std::size_t size, std::size_t count, void* user)
{
    Transfer& transfer = *static_cast<Transfer*>(user);
    const std::size_t length = size * count;
    transfer.last_activity = std::chrono::steady_clock::now();
    if (transfer.stop_requested.stop_requested())
    {
        transfer.stop = Stop::Stopped;
        return CURL_WRITEFUNC_ERROR;
    }
    try
    {
        if ((*transfer.sink)(response_status(transfer.handle), std::string_view(data, length)))
        {
            return length;
        }
        transfer.stop = Stop::Sink;
    }
    catch (...)
    {
        transfer.stop = Stop::Failed;
    }
    return CURL_WRITEFUNC_ERROR;
}

// Called with each header line: headers are data too, for the idle limit.
std::size_t receive_header(char* /*data*/, std::size_t size, std::size_t count, void* user)
{
    static_cast<Transfer*>(user)->last_activity = std::chrono::steady_clock::now();
    return size * count;
}

// Called about once a second, and whenever data moves. Ends the transfer once it is asked to
// stop, or once nothing has been sent or received for `idle_timeout`.
int check_progress(void* user, curl_off_t /*download_total*/, curl_off_t /*downloaded*/, curl_off_t /*upload_total*/,
                   curl_off_t uploaded)
{
    Transfer& transfer = *static_cast<Transfer*>(user);
    if (transfer.stop_requested.stop_requested())
    {
        transfer.stop = Stop::Stopped;
        return 1;
    }
    const auto now = std::chrono::steady_clock::now();
    if (uploaded != transfer.sent)
    {
        transfer.sent = uploaded;
        transfer.last_activity = now;
        return 0;
    }
    if (now - transfer.last_activity >= transfer.idle_timeout)
    {
        transfer.stop = Stop::Idle;
        return 1;
    }
    return 0;
}

// An operating system error, as `<description> (os error <number>)`.
std::string os_error(long number)
{
    return std::format("{} (os error {})", std::system_category().message(static_cast<int>(number)), number);
}

// What went wrong, in the words Ben has always used for these failures: timeouts, a
// missing host, a peer that disconnected and operating system errors. Anything else is
// libcurl's own description.
std::string describe_failure(CURLcode code, CURL* handle, const char* detail, Stop stop, bool response_started)
{
    if (stop == Stop::Idle)
    {
        return "timeout: per read";
    }
    if (stop == Stop::Failed)
    {
        return "the response could not be handled";
    }
    if (stop == Stop::Stopped)
    {
        return std::string(kStoppedMessage);
    }
    if (code == CURLE_OPERATION_TIMEDOUT)
    {
        // A transfer that never finished connecting, including its TLS handshake, hit the
        // connect limit. Any later timeout is the overall limit.
        curl_off_t connected = 0;
        curl_off_t handshaken = 0;
        const char* scheme = nullptr;
        curl_easy_getinfo(handle, CURLINFO_CONNECT_TIME_T, &connected);
        curl_easy_getinfo(handle, CURLINFO_APPCONNECT_TIME_T, &handshaken);
        curl_easy_getinfo(handle, CURLINFO_SCHEME, &scheme);
        const bool secure = scheme != nullptr && std::string_view(scheme) == "HTTPS";
        return connected == 0 || (secure && handshaken == 0) ? "timeout: connect" : "timeout: global";
    }
    if (code == CURLE_COULDNT_RESOLVE_HOST)
    {
        return "host not found";
    }
    if (response_started && (code == CURLE_PARTIAL_FILE || code == CURLE_RECV_ERROR))
    {
        return "Peer disconnected";
    }
    if (!response_started && code == CURLE_GOT_NOTHING)
    {
        return "io: Peer disconnected";
    }
    long os_number = 0;
    curl_easy_getinfo(handle, CURLINFO_OS_ERRNO, &os_number);
    if (os_number != 0)
    {
        return response_started ? os_error(os_number) : "io: " + os_error(os_number);
    }
    return detail[0] != '\0' ? std::string(detail) : std::string(curl_easy_strerror(code));
}

} // namespace

CurlTransport::CurlTransport(CurlSettings settings) : settings_(settings)
{
    initialize_curl();
}

std::expected<int, TransportError> CurlTransport::send(const HttpRequest& request, const BodySink& sink,
                                                       std::stop_token stop) const
{
    if (stop.stop_requested())
    {
        return std::unexpected(TransportError{.status = std::nullopt, .message = std::string(kStoppedMessage)});
    }
    // A GET has no body, so one given is a mistake, not something to drop silently.
    if (request.method == HttpMethod::Get && !request.body.empty())
    {
        return std::unexpected(TransportError{.status = std::nullopt, .message = "a GET request cannot have a body"});
    }
    const EasyHandle handle(curl_easy_init());
    if (!handle)
    {
        return std::unexpected(TransportError{.status = std::nullopt, .message = "could not start a transfer"});
    }

    HeaderList headers;
    const auto add_header = [&headers](const std::string& line)
    {
        curl_slist* list = curl_slist_append(headers.get(), line.c_str());
        if (list == nullptr)
        {
            return false;
        }
        // The list's head stays the same after the first line; the owner takes it over.
        static_cast<void>(headers.release());
        headers.reset(list);
        return true;
    };
    for (const auto& [name, value] : request.headers)
    {
        if (!add_header(name + ": " + value))
        {
            return std::unexpected(TransportError{.status = std::nullopt, .message = "could not set the headers"});
        }
    }
    // An empty value removes the header libcurl would add for a large body.
    if (!add_header("Expect:"))
    {
        return std::unexpected(TransportError{.status = std::nullopt, .message = "could not set the headers"});
    }

    Transfer transfer{
        .handle = handle.get(),
        .sink = &sink,
        .idle_timeout = settings_.idle_timeout,
        .last_activity = std::chrono::steady_clock::now(),
        .stop_requested = std::move(stop),
    };
    std::array<char, CURL_ERROR_SIZE> detail{};
    const char* protocols = settings_.allow_plain_http ? "http" : "https";

    CURLcode setup = CURLE_OK;
    const auto set = [&setup, &handle](CURLoption option, auto value)
    {
        if (setup == CURLE_OK)
        {
            setup = curl_easy_setopt(handle.get(), option, value);
        }
    };
    set(CURLOPT_URL, request.url.c_str());
    set(CURLOPT_PROTOCOLS_STR, protocols);
    set(CURLOPT_REDIR_PROTOCOLS_STR, protocols);
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
    if (request.method == HttpMethod::Get)
    {
        set(CURLOPT_HTTPGET, 1L);
    }
    else
    {
        set(CURLOPT_POST, 1L);
        set(CURLOPT_POSTFIELDS, request.body.data());
        set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
    }
    set(CURLOPT_HTTPHEADER, headers.get());
    // Worker threads must not get signals from libcurl's timeouts.
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(settings_.connect_timeout.count()));
    set(CURLOPT_TIMEOUT_MS, static_cast<long>(settings_.request_timeout.count()));
    set(CURLOPT_WRITEFUNCTION, &receive_body);
    set(CURLOPT_WRITEDATA, &transfer);
    set(CURLOPT_HEADERFUNCTION, &receive_header);
    set(CURLOPT_HEADERDATA, &transfer);
    set(CURLOPT_XFERINFOFUNCTION, &check_progress);
    set(CURLOPT_XFERINFODATA, &transfer);
    set(CURLOPT_NOPROGRESS, 0L);
    set(CURLOPT_ERRORBUFFER, detail.data());
    if (setup != CURLE_OK)
    {
        return std::unexpected(TransportError{.status = std::nullopt, .message = curl_easy_strerror(setup)});
    }

    const CURLcode code = curl_easy_perform(handle.get());
    const int status = response_status(handle.get());
    if (code == CURLE_OK || transfer.stop == Stop::Sink)
    {
        return status;
    }
    const bool response_started = status != 0;
    return std::unexpected(TransportError{
        .status = response_started ? std::optional(status) : std::nullopt,
        .message = describe_failure(code, handle.get(), detail.data(), transfer.stop, response_started),
    });
}

} // namespace ben::ai
