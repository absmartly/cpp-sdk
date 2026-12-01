#include <catch2/catch_test_macros.hpp>
#include <absmartly/client.h>
#include <absmartly/client_config.h>
#include <absmartly/http_client.h>

#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

using namespace absmartly;

namespace {

// Records the headers of every request and answers with an empty context.
class CapturingHTTPClient : public HTTPClient {
public:
    std::future<Response> get(const std::string&, const std::map<std::string, std::string>&,
                              const std::map<std::string, std::string>& headers) override {
        sent.push_back(headers);
        return ok();
    }
    std::future<Response> put(const std::string&, const std::map<std::string, std::string>&,
                              const std::map<std::string, std::string>& headers, const std::vector<uint8_t>&) override {
        sent.push_back(headers);
        return ok();
    }
    std::future<Response> post(const std::string&, const std::map<std::string, std::string>&,
                               const std::map<std::string, std::string>& headers, const std::vector<uint8_t>&) override {
        sent.push_back(headers);
        return ok();
    }
    std::vector<std::map<std::string, std::string>> sent;

private:
    static std::future<Response> ok() {
        std::promise<Response> promise;
        Response response;
        response.status_code = 200;
        const std::string body = R"({"experiments":[]})";
        response.content.assign(body.begin(), body.end());
        promise.set_value(response);
        return promise.get_future();
    }
};

std::string sent_version(const std::string& configured) {
    ClientConfig config;
    config.endpoint = "https://sandbox.absmartly.io/v1";
    config.api_key = "key";
    config.application = "website";
    config.environment = "production";
    config.application_version = configured;
    auto http = std::make_shared<CapturingHTTPClient>();
    Client client(config, http);
    client.get_context_data().get();
    client.publish(PublishEvent{}).get();
    REQUIRE(http->sent.size() == 2);
    REQUIRE(http->sent[0].at("X-Application-Version") == http->sent[1].at("X-Application-Version"));
    return http->sent[0].at("X-Application-Version");
}

} // namespace

TEST_CASE("Client: X-Application-Version carries a configured whole-number version", "[client][application-version]") {
    REQUIRE(sent_version("") == "0");
    REQUIRE(sent_version("0") == "0");
    REQUIRE(sent_version("7") == "7");
    REQUIRE(sent_version("100204") == "100204");
    REQUIRE(sent_version("  42\t") == "42");
    REQUIRE(sent_version("000123") == "000123");
    REQUIRE(sent_version("123456789012345678") == "123456789012345678");
    REQUIRE(sent_version(" 123456789012345678 ") == "123456789012345678");
    REQUIRE(sent_version("\v42\f") == "42");
}

TEST_CASE("Client: X-Application-Version falls back to 0 for a version the collector cannot read",
          "[client][application-version]") {
    // As in java-sdk and javascript-sdk: the collector parses the header as a 64-bit integer.
    REQUIRE(sent_version("1234567890123456789") == "0");
    REQUIRE(sent_version("2.4.1") == "0");
    REQUIRE(sent_version("-1") == "0");
    REQUIRE(sent_version("+1") == "0");
    REQUIRE(sent_version("1e3") == "0");
    REQUIRE(sent_version("1 2") == "0");
    REQUIRE(sent_version("v12") == "0");
    REQUIRE(sent_version("1/2") == "0");
    REQUIRE(sent_version("10:30") == "0");
    REQUIRE(sent_version("   ") == "0");
    REQUIRE(sent_version("\xd9\xa1") == "0"); // ARABIC-INDIC DIGIT ONE
}

TEST_CASE("Client: ClientConfig keeps its 1.0.0 structured-binding and initializer shape", "[client][compat]") {
    static_assert(std::tuple_size_v<ClientConfig> == 4);
    static_assert(std::is_same_v<std::tuple_element_t<3, ClientConfig>, std::string>);
    ClientConfig config{"https://e/v1", "key", "app", "env"};
    auto& [endpoint, api_key, application, environment] = config;
    const auto& [c_endpoint, c_api_key, c_application, c_environment] = std::as_const(config);
    REQUIRE(&endpoint == &config.endpoint);
    REQUIRE(&api_key == &config.api_key);
    REQUIRE(&application == &config.application);
    REQUIRE(&environment == &config.environment);
    REQUIRE(&c_environment == &config.environment);
    REQUIRE(environment == "env");
    REQUIRE(config.application_version.empty());
    auto&& [rvalue_endpoint, r1, r2, rvalue_environment] = std::move(config);
    REQUIRE(&rvalue_endpoint == &config.endpoint);
    REQUIRE(&rvalue_environment == &config.environment);
    const ClientConfig const_config{"https://c/v1", "ck", "capp", "cenv"};
    auto&& [const_rvalue_endpoint, cr1, cr2, const_rvalue_environment] = std::move(const_config);
    REQUIRE(&const_rvalue_endpoint == &const_config.endpoint);
    REQUIRE(&const_rvalue_environment == &const_config.environment);
    auto [moved_endpoint, m1, m2, m3] = std::move(config);
    REQUIRE(moved_endpoint == "https://e/v1");
}
