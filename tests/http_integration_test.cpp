// Hermetic local-HTTP-server integration test.
//
// This drives the PUBLIC SDK surface (SDK::create_simple ->
// create_context -> treatment/track -> publish) so that the REAL libcurl-backed
// DefaultHTTPClient performs an actual GET /v1/context and PUT /v1/context
// against a local loopback server. It asserts the HTTP wire contract documented
// for the ABsmartly collector (see absmartly-wire-contract.md):
//
//   GET  <endpoint>/context   with ?application=&environment=  (drives ready)
//   PUT  <endpoint>/context   with X-API-Key / X-Application / X-Environment /
//                             X-Application-Version / X-Agent / Content-Type
//                             and a body containing hashed / units / publishedAt.
//
// NOTE: the C++ Client appends "/context" to the configured endpoint (the wire
// contract's "/v1" lives in the endpoint base in production). We assert the path
// the SDK actually requests.
//
// The server is a tiny single-threaded blocking-socket implementation so the
// test stays hermetic with no extra dependency (it reuses libcurl, already a
// dependency of the SDK itself, only on the client side).

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <absmartly/async_http_client.h>
#include <absmartly/default_http_client.h>
#include <absmartly/sdk.h>
#include <absmartly/sdk_version.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <curl/curl.h>

#include <algorithm>
#include <clocale>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace {

struct CapturedRequest {
    std::string method;
    std::string path;
    std::map<std::string, std::string> headers;
    std::string body;
};

std::string to_lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool read_request(int fd, CapturedRequest& out) {
    std::string buffer;
    char chunk[4096];

    auto header_end = [&]() { return buffer.find("\r\n\r\n"); };

    while (header_end() == std::string::npos) {
        ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) return false;
        buffer.append(chunk, static_cast<size_t>(n));
    }

    size_t headers_len = header_end();
    std::string head = buffer.substr(0, headers_len);
    std::string rest = buffer.substr(headers_len + 4);

    size_t line_end = head.find("\r\n");
    std::string request_line = head.substr(0, line_end);
    {
        size_t sp1 = request_line.find(' ');
        size_t sp2 = request_line.find(' ', sp1 + 1);
        out.method = request_line.substr(0, sp1);
        out.path = request_line.substr(sp1 + 1, sp2 - sp1 - 1);
    }

    size_t pos = line_end + 2;
    size_t content_length = 0;
    while (pos < head.size()) {
        size_t eol = head.find("\r\n", pos);
        if (eol == std::string::npos) eol = head.size();
        std::string line = head.substr(pos, eol - pos);
        pos = eol + 2;
        size_t colon = line.find(':');
        if (colon != std::string::npos) {
            std::string name = to_lower(line.substr(0, colon));
            std::string value = line.substr(colon + 1);
            size_t start = value.find_first_not_of(" \t");
            value = (start == std::string::npos) ? "" : value.substr(start);
            out.headers[name] = value;
            if (name == "content-length") content_length = std::stoul(value);
        }
    }

    std::string body = rest;
    while (body.size() < content_length) {
        ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        body.append(chunk, static_cast<size_t>(n));
    }
    out.body = body;
    return true;
}

void send_response(int fd, int status, const std::string& status_text,
                   const std::string& body, const std::string& content_encoding = "",
                   const std::string& content_range = "") {
    std::string resp = "HTTP/1.1 " + std::to_string(status) + " " + status_text + "\r\n";
    resp += "Content-Type: application/json\r\n";
    if (!content_encoding.empty()) {
        resp += "Content-Encoding: " + content_encoding + "\r\n";
    }
    if (!content_range.empty()) {
        resp += "Content-Range: " + content_range + "\r\n";
    }
    resp += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    resp += "Connection: close\r\n\r\n";
    resp += body;
    ::send(fd, resp.data(), resp.size(), 0);
}

class LocalServer {
public:
    LocalServer() {
        listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        REQUIRE(listen_fd_ >= 0);

        int opt = 1;
        ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0; // ephemeral

        REQUIRE(::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
        REQUIRE(::listen(listen_fd_, 8) == 0);

        socklen_t len = sizeof(addr);
        REQUIRE(::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) == 0);
        port_ = ntohs(addr.sin_port);
    }

    ~LocalServer() {
        // shutdown() wakes an accept() still waiting for a request that never came.
        if (listen_fd_ >= 0) {
            ::shutdown(listen_fd_, SHUT_RDWR);
            ::close(listen_fd_);
        }
        if (thread_.joinable()) thread_.join();
    }

    uint16_t port() const { return port_; }

    void serve_get(std::string body, std::string content_encoding, std::string content_range = "") {
        get_body_ = std::move(body);
        get_content_encoding_ = std::move(content_encoding);
        get_content_range_ = std::move(content_range);
    }

    void start(int count) {
        thread_ = std::thread([this, count]() {
            for (int i = 0; i < count; ++i) {
                int client = ::accept(listen_fd_, nullptr, nullptr);
                if (client < 0) return;

                CapturedRequest req;
                if (read_request(client, req)) {
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        requests_.push_back(req);
                    }
                    if (req.method == "GET") {
                        if (get_content_range_.empty()) {
                            send_response(client, 200, "OK", get_body_, get_content_encoding_);
                        } else {
                            send_response(client, 206, "Partial Content", get_body_, get_content_encoding_,
                                          get_content_range_);
                        }
                    } else {
                        send_response(client, 200, "OK", "{}");
                    }
                }
                ::close(client);
            }
        });
    }

    std::vector<CapturedRequest> requests() {
        std::lock_guard<std::mutex> lock(mutex_);
        return requests_;
    }

private:
    int listen_fd_ = -1;
    uint16_t port_ = 0;
    std::thread thread_;
    std::mutex mutex_;
    std::vector<CapturedRequest> requests_;
    std::string get_body_ = R"({"experiments":[]})";
    std::string get_content_encoding_;
    std::string get_content_range_;
};

} // namespace

TEST_CASE("Real HTTP client hits local server with the wire contract", "[integration][http]") {
    LocalServer server;
    server.start(2);

    const std::string endpoint = "http://127.0.0.1:" + std::to_string(server.port());

    absmartly::ClientConfig client_config;
    client_config.endpoint = endpoint;
    client_config.api_key = "test-api-key";
    client_config.application = "www";
    client_config.environment = "test";

    const auto mode = GENERATE(absmartly::HTTPMode::async, absmartly::HTTPMode::sync);
    CAPTURE(mode == absmartly::HTTPMode::async ? "async" : "sync");
    auto sdk = absmartly::SDK::create_simple(client_config, mode);

    absmartly::ContextConfig context_config;
    context_config.publish_delay = -1;
    context_config.units = {{"user_id", "123456"}};

    auto ctx = sdk->create_context(context_config);
    ctx->wait_until_ready();

    REQUIRE(ctx->is_ready());
    REQUIRE_FALSE(ctx->is_failed());

    ctx->track("payment", {{"amount", 1000}});
    REQUIRE(ctx->pending() > 0);

    auto event = ctx->publish();

    auto requests = server.requests();
    REQUIRE(requests.size() == 2);

    const auto& get = requests[0];
    REQUIRE(get.method == "GET");
    REQUIRE(get.path.substr(0, get.path.find('?')) == "/context");
    REQUIRE(get.path.find("application=www") != std::string::npos);
    REQUIRE(get.path.find("environment=test") != std::string::npos);
    REQUIRE(get.headers.at("x-application-version") == "0");
    REQUIRE(get.headers.at("x-agent") == std::string("absmartly-cpp-sdk/") + absmartly::SDK_VERSION);

    const auto& put = requests[1];
    REQUIRE(put.method == "PUT");
    REQUIRE(put.path == "/context");
    REQUIRE(put.path.find('?') == std::string::npos);

    REQUIRE(put.headers.at("x-api-key") == "test-api-key");
    REQUIRE(put.headers.at("x-application") == "www");
    REQUIRE(put.headers.at("x-environment") == "test");
    REQUIRE(put.headers.at("x-application-version") == "0");
    REQUIRE(put.headers.at("x-agent") == std::string("absmartly-cpp-sdk/") + absmartly::SDK_VERSION);
    REQUIRE(put.headers.at("content-type").find("application/json") != std::string::npos);
    REQUIRE(put.headers.count("accept-encoding") == 0);

    auto body = nlohmann::json::parse(put.body);
    REQUIRE(body.contains("hashed"));
    REQUIRE(body["hashed"].is_boolean());
    REQUIRE(body.contains("units"));
    REQUIRE(body["units"].is_array());
    REQUIRE(body.contains("publishedAt"));
    REQUIRE(body["publishedAt"].get<int64_t>() > 0);
    REQUIRE(body.contains("goals"));
    REQUIRE(body["goals"].is_array());
    REQUIRE_FALSE(body["goals"].empty());
    REQUIRE(body["goals"][0]["name"] == "payment");

    REQUIRE(event.publishedAt > 0);
}

namespace {

// kCompressedBody as gzip (gzip -9 -n) and as brotli (python brotli 1.2.1), so
// every coding decodes to the same context.
const std::string kCompressedBody =
    R"({"experiments":[{"id":7,"name":"compressed","unitType":"user_id","iteration":1,"seedHi":0,"seedLo":0}]})";
const std::vector<uint8_t> kGzipBody = {
    0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x03, 0x25, 0xc8, 0x3b, 0x0a, 0x80, 0x30,
    0x10, 0x05, 0xc0, 0xbb, 0xbc, 0x3a, 0x85, 0x56, 0xc2, 0x9e, 0xc0, 0xc2, 0xd2, 0x4e, 0x44, 0xc4,
    0xbc, 0x62, 0x8b, 0x7c, 0xc8, 0x46, 0x50, 0xc4, 0xbb, 0xab, 0xd8, 0x0d, 0x73, 0x81, 0x47, 0x66,
    0xd1, 0xc0, 0x58, 0x0d, 0x32, 0x5d, 0x50, 0x0f, 0xe9, 0x1c, 0xe2, 0x1a, 0x08, 0xc1, 0x96, 0x42,
    0x2e, 0x34, 0xa3, 0x87, 0xc3, 0x1e, 0xb5, 0x8e, 0x67, 0xfe, 0x7e, 0x37, 0x96, 0x45, 0xbf, 0xd4,
    0xca, 0xb2, 0x56, 0x4d, 0x11, 0xd2, 0x3a, 0x18, 0xe9, 0x7b, 0x85, 0x34, 0x3f, 0x87, 0xf4, 0xf2,
    0x9e, 0xef, 0x07, 0x7d, 0x67, 0xa5, 0xf6, 0x67, 0x00, 0x00, 0x00};
const std::vector<uint8_t> kBrotliBody = {
    0x1b, 0x66, 0x00, 0x20, 0x8c, 0xd3, 0x1d, 0xf5, 0x63, 0x18, 0x64, 0x45, 0x08, 0xaa, 0x76, 0xe4,
    0x0b, 0x54, 0x14, 0x68, 0x10, 0x58, 0xd3, 0x24, 0x77, 0xf0, 0x52, 0x50, 0xf6, 0xa9, 0xc3, 0xd2,
    0xe7, 0x06, 0x07, 0x1c, 0x20, 0x07, 0x16, 0x06, 0x18, 0x68, 0x22, 0xe3, 0xc6, 0xf3, 0x1e, 0x63,
    0x39, 0x13, 0x89, 0x6b, 0x26, 0xda, 0x27, 0x66, 0x12, 0x42, 0x0b, 0xe6, 0x0d, 0x9e, 0xd7, 0x63,
    0x11, 0xf1, 0x71, 0x0e, 0x82, 0x81, 0xde, 0x21, 0x22, 0xbe, 0x0b, 0xf8, 0x1d, 0xd4, 0x78, 0xb6,
    0x7a, 0xa0, 0x00, 0xe3, 0xfa, 0x35};

std::vector<std::string> advertised_codings(const std::string& header) {
    std::vector<std::string> codings;
    std::istringstream items(header);
    std::string item;
    while (std::getline(items, item, ',')) {
        size_t semi = item.find(';');
        std::string params = semi == std::string::npos ? "" : item.substr(semi + 1);
        std::string coding = item.substr(0, semi);
        size_t b = coding.find_first_not_of(" \t");
        size_t e = coding.find_last_not_of(" \t");
        if (b == std::string::npos) continue;
        coding = to_lower(coding.substr(b, e - b + 1));
        size_t q = params.find("q=");
        if (q != std::string::npos && std::stod(params.substr(q + 2)) == 0.0) continue;
        codings.push_back(coding);
    }
    return codings;
}

bool advertises(const std::string& header, const std::string& coding) {
    auto codings = advertised_codings(header);
    return std::find(codings.begin(), codings.end(), coding) != codings.end();
}

bool libcurl_has(int feature) {
    return (curl_version_info(CURLVERSION_NOW)->features & feature) != 0;
}

bool libcurl_has_zlib() {
    return libcurl_has(CURL_VERSION_LIBZ);
}

// Feature bits are stable ABI, so headers older than the bit (brotli 7.57.0,
// zstd 7.72.0) still ask the running, possibly newer, libcurl for it.
#ifdef CURL_VERSION_BROTLI
constexpr int kCurlVersionBrotli = CURL_VERSION_BROTLI;
#else
constexpr int kCurlVersionBrotli = 1 << 23;
#endif
#ifdef CURL_VERSION_ZSTD
constexpr int kCurlVersionZstd = CURL_VERSION_ZSTD;
#else
constexpr int kCurlVersionZstd = 1 << 26;
#endif
static_assert(kCurlVersionBrotli == (1 << 23) && kCurlVersionZstd == (1 << 26),
              "libcurl feature bits are ABI-stable");

bool libcurl_has_brotli() {
    return libcurl_has(kCurlVersionBrotli);
}

bool libcurl_has_zstd() {
    return libcurl_has(kCurlVersionZstd);
}

// CI sets ABSMARTLY_EXPECT_BROTLI=1 so a libcurl without zlib or brotli fails
// there instead of skipping the gzip or br cases.
bool brotli_expected() {
    const char* value = std::getenv("ABSMARTLY_EXPECT_BROTLI");
    return value != nullptr && std::string(value) == "1";
}

std::unique_ptr<absmartly::Context> fetch_context(LocalServer& server, absmartly::HTTPMode mode) {
    absmartly::ClientConfig client_config;
    client_config.endpoint = "http://127.0.0.1:" + std::to_string(server.port());
    client_config.api_key = "test-api-key";
    client_config.application = "www";
    client_config.environment = "test";

    auto sdk = absmartly::SDK::create_simple(client_config, mode);

    absmartly::ContextConfig context_config;
    context_config.publish_delay = -1;
    context_config.units = {{"user_id", "123456"}};

    // The context retains the SDK's provider and publisher, and they retain the client.
    auto ctx = sdk->create_context(context_config);
    ctx->wait_until_ready();
    return ctx;
}

} // namespace

TEST_CASE("Context GET advertises and decodes gzip and brotli", "[integration][http][compression]") {
    const auto mode = GENERATE(absmartly::HTTPMode::async, absmartly::HTTPMode::sync);
    CAPTURE(mode == absmartly::HTTPMode::async ? "async" : "sync");

    if (brotli_expected()) {
        REQUIRE(libcurl_has_zlib());
        REQUIRE(libcurl_has_brotli());
    }

    SECTION("Accept-Encoding lists the codings libcurl can decode") {
        LocalServer server;
        server.start(1);
        auto ctx = fetch_context(server, mode);
        REQUIRE(ctx->is_ready());

        auto requests = server.requests();
        REQUIRE(requests.size() == 1);
        REQUIRE(requests[0].method == "GET");
        const auto header = requests[0].headers.find("accept-encoding");
        const std::string accept = header == requests[0].headers.end() ? "" : header->second;
        CAPTURE(accept);
        std::vector<std::string> expected;
        if (libcurl_has_zlib()) {
            expected.push_back("deflate");
            expected.push_back("gzip");
        }
        if (libcurl_has_brotli()) expected.push_back("br");
        if (libcurl_has_zstd()) expected.push_back("zstd");
        auto codings = advertised_codings(accept);
        std::sort(codings.begin(), codings.end());
        std::sort(expected.begin(), expected.end());
        if (expected.empty()) {
            // Decoder-less libcurl sends "identity" (7.68-8.17) or no header (8.18).
            REQUIRE((codings.empty() || codings == std::vector<std::string>{"identity"}));
        } else {
            REQUIRE(codings == expected);
        }
    }

    SECTION("a response without Content-Encoding still loads") {
        LocalServer server;
        server.serve_get(kCompressedBody, "");
        server.start(1);
        auto ctx = fetch_context(server, mode);
        REQUIRE(ctx->is_ready());
        REQUIRE_FALSE(ctx->is_failed());
        REQUIRE(ctx->experiments() == std::vector<std::string>{"compressed"});
    }

    SECTION("a response libcurl cannot decode loads as a failed context") {
        if (!libcurl_has_zlib() && !libcurl_has_brotli() && !libcurl_has_zstd()) {
            SKIP("libcurl has no decoders, so it requests no coding and passes every body through");
        }
        LocalServer server;
        server.serve_get(kCompressedBody, "compress");
        server.start(1);
        auto ctx = fetch_context(server, mode);
        REQUIRE(ctx->is_ready());
        REQUIRE(ctx->is_failed());
    }

    SECTION("a gzip response is decoded") {
        if (!libcurl_has_zlib()) {
            SKIP("libcurl was built without zlib, so gzip is neither advertised nor decoded");
        }
        LocalServer server;
        server.serve_get(std::string(kGzipBody.begin(), kGzipBody.end()), "gzip");
        server.start(1);
        auto ctx = fetch_context(server, mode);
        REQUIRE(ctx->is_ready());
        REQUIRE_FALSE(ctx->is_failed());
        REQUIRE(ctx->experiments() == std::vector<std::string>{"compressed"});
    }

    SECTION("a br response is decoded") {
        if (!libcurl_has_brotli()) {
            SKIP("libcurl was built without brotli, so br is neither advertised nor decoded");
        }
        LocalServer server;
        server.serve_get(std::string(kBrotliBody.begin(), kBrotliBody.end()), "br");
        server.start(1);
        auto ctx = fetch_context(server, mode);
        REQUIRE(ctx->is_ready());
        REQUIRE_FALSE(ctx->is_failed());
        REQUIRE(ctx->experiments() == std::vector<std::string>{"compressed"});
    }
}

TEST_CASE("Only the context GET asks for a compressed response", "[integration][http][compression]") {
    LocalServer server;
    server.start(3);
    const std::string url = "http://127.0.0.1:" + std::to_string(server.port()) + "/context";
    const std::vector<uint8_t> body = {'{', '}'};

    absmartly::DefaultHTTPClient sync_client;
    absmartly::AsyncHTTPClient async_client;
    REQUIRE(sync_client.post(url, {}, {}, body).get().status_code == 200);
    REQUIRE(async_client.post(url, {}, {}, body).get().status_code == 200);
    REQUIRE(async_client.put(url, {}, {}, body).get().status_code == 200);

    auto requests = server.requests();
    REQUIRE(requests.size() == 3);
    for (const auto& request : requests) {
        CAPTURE(request.method);
        REQUIRE(request.method != "GET");
        REQUIRE(request.headers.count("accept-encoding") == 0);
    }
}

TEST_CASE("A GET with its own Range or Accept-Encoding gets the encoded bytes", "[integration][http][compression]") {
    using Headers = std::map<std::string, std::string>;
    // bytes 20-59 of the gzip body: not decodable on their own.
    const std::string slice(kGzipBody.begin() + 20, kGzipBody.begin() + 60);
    const std::string whole(kGzipBody.begin(), kGzipBody.end());
    const auto headers = GENERATE(Headers{{"Range", "bytes=20-59"}}, Headers{{"range", "bytes=20-59"}},
                                  Headers{{"Range", "bytes=20-59"}, {"Accept-Encoding", "gzip"}},
                                  Headers{{"Accept-Encoding", "gzip"}}, Headers{{"accept-encoding", "gzip"}});
    const bool ranged = headers.size() == 2 || headers.begin()->first == "Range" || headers.begin()->first == "range";
    const bool caller_encoding = headers.size() == 2 || !ranged;
    CAPTURE(headers.begin()->first, headers.size());

    absmartly::DefaultHTTPClient sync_client;
    absmartly::AsyncHTTPClient async_client;
    for (absmartly::HTTPClient* client : {static_cast<absmartly::HTTPClient*>(&sync_client),
                                          static_cast<absmartly::HTTPClient*>(&async_client)}) {
        LocalServer server;
        if (ranged) {
            server.serve_get(slice, "gzip", "bytes 20-59/" + std::to_string(kGzipBody.size()));
        } else {
            server.serve_get(whole, "gzip");
        }
        server.start(1);
        const std::string url = "http://127.0.0.1:" + std::to_string(server.port()) + "/context";

        auto response = client->get(url, {}, headers).get();
        CAPTURE(response.status_message);
        REQUIRE(response.status_code == (ranged ? 206 : 200));
        REQUIRE(std::string(response.content.begin(), response.content.end()) == (ranged ? slice : whole));

        auto requests = server.requests();
        REQUIRE(requests.size() == 1);
        if (caller_encoding) {
            REQUIRE(requests[0].headers.at("accept-encoding") == "gzip");
        } else {
            REQUIRE(requests[0].headers.count("accept-encoding") == 0);
        }
    }
}

TEST_CASE("Only an exact Range or Accept-Encoding header turns decoding off", "[integration][http][compression]") {
    using Headers = std::map<std::string, std::string>;
    const auto headers = GENERATE(Headers{{"If-Range", "\"etag\""}}, Headers{{"X-Range", "bytes=20-59"}},
                                  Headers{{"X-Accept-Encoding", "gzip"}});
    CAPTURE(headers.begin()->first);

    absmartly::DefaultHTTPClient sync_client;
    absmartly::AsyncHTTPClient async_client;
    for (absmartly::HTTPClient* client : {static_cast<absmartly::HTTPClient*>(&sync_client),
                                          static_cast<absmartly::HTTPClient*>(&async_client)}) {
        if (!libcurl_has_zlib()) {
            SKIP("libcurl was built without zlib, so gzip is neither advertised nor decoded");
        }
        LocalServer server;
        server.serve_get(std::string(kGzipBody.begin(), kGzipBody.end()), "gzip");
        server.start(1);
        const std::string url = "http://127.0.0.1:" + std::to_string(server.port()) + "/context";

        auto response = client->get(url, {}, headers).get();
        REQUIRE(response.status_code == 200);
        REQUIRE(std::string(response.content.begin(), response.content.end()) == kCompressedBody);

        auto requests = server.requests();
        REQUIRE(requests.size() == 1);
        REQUIRE(advertises(requests[0].headers.at("accept-encoding"), "gzip"));
    }
}

TEST_CASE("Caller header names match in ASCII whatever the C locale", "[integration][http][compression]") {
    // Turkish folds 'I' to a dotless i, so a locale-aware tolower misses "ACCEPT-ENCODING".
    const auto locale = GENERATE(std::string("C"), std::string("tr_TR.UTF-8"));
    CAPTURE(locale);
    const char* previous = std::setlocale(LC_CTYPE, nullptr);
    struct RestoreLocale {
        std::string name;
        ~RestoreLocale() { std::setlocale(LC_CTYPE, name.c_str()); }
    } restore_locale{previous ? previous : "C"};
    const bool locale_set = std::setlocale(LC_CTYPE, locale.c_str()) != nullptr;
    REQUIRE((locale_set || locale != "C"));
    if (std::getenv("ABSMARTLY_EXPECT_TR_LOCALE") != nullptr) {
        REQUIRE(locale_set);
    }

    const std::string whole(kGzipBody.begin(), kGzipBody.end());
    const auto name = GENERATE(std::string("ACCEPT-ENCODING"), std::string("RANGE"));
    CAPTURE(name);
    const std::map<std::string, std::string> headers =
        name == "RANGE" ? std::map<std::string, std::string>{{name, "bytes=0-"}}
                        : std::map<std::string, std::string>{{name, "gzip"}};

    absmartly::DefaultHTTPClient sync_client;
    absmartly::AsyncHTTPClient async_client;
    for (absmartly::HTTPClient* client : {static_cast<absmartly::HTTPClient*>(&sync_client),
                                          static_cast<absmartly::HTTPClient*>(&async_client)}) {
        LocalServer server;
        server.serve_get(whole, "gzip");
        server.start(1);
        const std::string url = "http://127.0.0.1:" + std::to_string(server.port()) + "/context";

        auto response = client->get(url, {}, headers).get();
        REQUIRE(response.status_code == 200);
        REQUIRE(std::string(response.content.begin(), response.content.end()) == whole);
    }
    // Without the Turkish locale installed this repeats the C case; CI installs it.
    if (!locale_set) {
        WARN("locale " << locale << " is not installed");
    }
}
