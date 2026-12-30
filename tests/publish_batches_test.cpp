#include <absmartly/sdk.h>
#include <absmartly/default_context_publisher.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <algorithm>
#include <deque>
#include <functional>

using namespace absmartly;

namespace {

constexpr size_t mib = 1024 * 1024;

struct Collector : HTTPClient {
    std::deque<int> statuses;
    std::vector<size_t> sizes;
    std::vector<std::vector<std::string>> names;
    std::function<void()> on_put;

    std::future<Response> get(const std::string&, const std::map<std::string, std::string>&,
                              const std::map<std::string, std::string>&) override {
        throw std::logic_error("Unexpected GET");
    }

    std::future<Response> post(const std::string&, const std::map<std::string, std::string>&,
                               const std::map<std::string, std::string>&, const std::vector<uint8_t>&) override {
        throw std::logic_error("Unexpected POST");
    }

    std::future<Response> put(const std::string&, const std::map<std::string, std::string>&,
                              const std::map<std::string, std::string>&, const std::vector<uint8_t>& body) override {
        sizes.push_back(body.size());
        const auto json = nlohmann::json::parse(body);
        names.emplace_back();
        for (auto key : {"exposures", "goals"}) {
            for (const auto& event : json.at(key)) names.back().push_back(event.at("name"));
        }
        if (on_put) on_put();
        Response response;
        response.status_code = body.size() > 10 * mib ? 413 : 200;
        if (!statuses.empty()) {
            response.status_code = statuses.front();
            statuses.pop_front();
        }
        std::promise<Response> promise;
        promise.set_value(response);
        return promise.get_future();
    }
};

struct PublishFixture {
    std::shared_ptr<Collector> http = std::make_shared<Collector>();
    std::shared_ptr<Client> client = std::make_shared<Client>(ClientConfig{"https://test", "key", "app", "env"}, http);
    std::unique_ptr<Context> make_context(std::shared_ptr<ContextEventLogger> logger = nullptr) {
        SDKConfig config;
        config.client = client;
        config.context_event_handler = std::move(logger);
        return SDK::create(std::move(config))->create_context_with(ContextConfig{}, ContextData{});
    }
    std::unique_ptr<Context> owner = make_context();
    Context& context = *owner;
};

}

TEST_CASE_METHOD(PublishFixture, "A retained publish queue drains after authorization recovers", "[batches]") {
    http->statuses = {401, 401};
    context.set_unit("session", "123");
    context.set_attribute("region", "東京");
    const auto properties = nlohmann::json{{"value", std::string(1850000, '\n')}};
    for (auto name : {"a", "b"}) {
        context.track(name, properties);
        REQUIRE_THROWS(context.publish());
    }
    context.track("c", properties);
    REQUIRE(context.pending() == 3);
    const auto event = context.publish();
    REQUIRE(event.goals.size() == 3);
    REQUIRE(http->names == std::vector<std::vector<std::string>>{{"a"}, {"a", "b"}, {"a", "b"}, {"c"}});
    REQUIRE(context.pending() == 0);
    for (auto bytes : http->sizes) REQUIRE(bytes <= 9 * mib);
}

TEST_CASE_METHOD(PublishFixture, "Unit expansion and a failed suffix preserve only unconfirmed events", "[batches]") {
    context.set_unit("session", "123");
    context.set_unit("user", "456");
    context.treatment("missing");
    for (int i = 0; i < 4500; ++i) context.track(std::to_string(i));
    http->statuses = {200, 401};
    http->on_put = [&] {
        if (http->sizes.size() == 1) context.track("during");
    };
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->names.at(0).size() == 4500);
    REQUIRE(http->names.at(0).front() == "missing");
    REQUIRE(context.pending() == 2);
    context.publish();
    REQUIRE(http->names.back() == std::vector<std::string>{"4499", "during"});
    REQUIRE(context.pending() == 0);
}

TEST_CASE_METHOD(PublishFixture, "A single rejected goal does not block the rest", "[batches]") {
    http->statuses = {413, 413, 200, 413, 200};
    for (auto name : {"a", "b", "c"}) context.track(name);
    REQUIRE_THROWS(context.finalize());
    REQUIRE_FALSE(context.is_finalized());
    REQUIRE(context.pending() == 1);
    context.finalize();
    REQUIRE(http->names == std::vector<std::vector<std::string>>{{"a", "b", "c"}, {"a", "b"}, {"a"}, {"b"}, {"c"}, {"b"}});
}

TEST_CASE_METHOD(PublishFixture, "Repeated remote single rejections stop the flush", "[batches]") {
    http->statuses = {413, 413, 413, 413};
    for (int i = 0; i < 4; ++i) context.track(std::to_string(i));
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->sizes.size() == 4);
    REQUIRE(context.pending() == 4);
    http->statuses = {200, 413, 413, 413};
    context.track("new");
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->names.at(4) == std::vector<std::string>{"2", "3", "new"});
    REQUIRE(context.pending() == 2);
    context.publish();
    REQUIRE(http->names.back() == std::vector<std::string>{"0", "1"});
}

TEST_CASE_METHOD(PublishFixture, "Oversized events stay pending while a large singleton fits", "[batches]") {
    context.track("too-large", {{"value", std::string(10 * mib, 'x')}});
    context.track("large", {{"value", std::string(9 * mib, 'x')}});
    context.track("small");
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->names == std::vector<std::vector<std::string>>{{"large"}, {"small"}});
    REQUIRE(http->sizes.front() > 9 * mib);
    REQUIRE(http->sizes.front() <= 10 * mib);
    REQUIRE(context.pending() == 1);
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->sizes.size() == 2);
}

TEST_CASE_METHOD(PublishFixture, "Exact JSON boundaries include both event arrays and shared attributes", "[batches]") {
    context.set_attribute("locale", "日本語");
    context.treatment("missing");
    context.track("g", {{"p", ""}});
    auto sample = context.publish();
    REQUIRE(sample.exposures.size() == 1);
    const auto overhead = http->sizes.back();
    sample.exposures.clear();
    const auto single = nlohmann::json(sample).dump().size();
    context.treatment("another");
    context.track("g", {{"p", std::string(9 * mib - overhead, 'x')}});
    context.track("g", {{"p", std::string(10 * mib - single, 'x')}});
    context.track("g", {{"p", std::string(10 * mib - single + 1, 'x')}});
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->sizes == std::vector<size_t>{overhead, 9 * mib, 10 * mib});
    REQUIRE(context.pending() == 1);
}

TEST_CASE_METHOD(PublishFixture, "A custom publisher keeps its single request contract", "[batches]") {
    struct Custom : DefaultContextPublisher {
        using DefaultContextPublisher::DefaultContextPublisher;
        std::vector<size_t> counts;
        std::future<void> publish(const PublishEvent& event) override {
            counts.push_back(event.goals.size());
            if (counts.size() == 1) throw std::runtime_error("HTTP error: 413");
            return {};
        }
    };
    auto custom = std::make_shared<Custom>(client);
    Context ctx(ContextConfig{}, ContextData{}, nullptr, custom);
    for (int i = 0; i < 9001; ++i) ctx.track("g");
    REQUIRE_THROWS(ctx.publish());
    REQUIRE(ctx.pending() == 9001);
    ctx.publish();
    REQUIRE(custom->counts == std::vector<size_t>{9001, 9001});
}

TEST_CASE_METHOD(PublishFixture, "Intermittent successes never reset the HTTP 413 recovery budget", "[batches]") {
    for (int i = 0; i < 1000; ++i) context.track(std::to_string(i));
    for (int i = 0; i < 4; ++i) {
        http->statuses.insert(http->statuses.end(), 11, 413);
        http->statuses.push_back(200);
    }
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->sizes.size() == 33);
    REQUIRE(context.pending() == 998);
    http->statuses.clear();
    context.publish();
    REQUIRE(http->names.at(33).size() == 996);
    REQUIRE(http->names.at(33).front() == "4");
    REQUIRE(http->names.back() == std::vector<std::string>{"0", "2"});
    REQUIRE(context.pending() == 0);
}

TEST_CASE_METHOD(PublishFixture, "Successful batches have no recovery cap", "[batches]") {
    for (int i = 0; i < 300; ++i) context.set_unit(std::to_string(i), "user");
    for (int i = 0; i < 1000; ++i) context.track("goal");
    context.publish();
    REQUIRE(http->sizes.size() == 34);
    REQUIRE(context.pending() == 0);
}

TEST_CASE_METHOD(PublishFixture, "Accepted goals between rejections reach the logger", "[batches]") {
    struct Log : ContextEventLogger {
        std::vector<std::string> events;
        std::vector<std::string> goals;
        void handle_event(Context&, const std::string& type, const nlohmann::json& data) override {
            if (type == "publish" || type == "error") events.push_back(type);
            if (type == "publish") {
                for (const auto& goal : data.at("goals")) goals.push_back(goal.at("name"));
            }
        }
    };
    auto log = std::make_shared<Log>();
    auto logged = make_context(log);
    auto& ctx = *logged;
    http->statuses = {413, 413, 413, 200, 413, 413, 200};
    for (auto name : {"bad1", "good1", "bad2", "good2"}) ctx.track(name);
    REQUIRE_THROWS(ctx.publish());
    REQUIRE(ctx.pending() == 2);
    REQUIRE(http->names.at(4) == std::vector<std::string>{"bad2", "good2"});
    REQUIRE(log->events == std::vector<std::string>{"publish", "error"});
    REQUIRE(log->goals == std::vector<std::string>{"good1", "good2"});
    ctx.publish();
    REQUIRE(log->events == std::vector<std::string>{"publish", "error", "publish"});
    REQUIRE(log->goals == std::vector<std::string>{"good1", "good2", "bad1", "bad2"});
}

TEST_CASE_METHOD(PublishFixture, "An interrupted retry leaves every previous rejection deferred", "[batches]") {
    int index = 0;
    for (int count : {4, 4, 3, 2}) {
        http->statuses.insert(http->statuses.end(), count, 413);
        http->statuses.push_back(200);
        context.track(std::to_string(++index));
        context.track("good");
    }
    REQUIRE_THROWS(context.publish());
    REQUIRE(context.pending() == 4);
    http->statuses = {413, 413, 413, 413};
    REQUIRE_THROWS(context.publish());
    REQUIRE(context.pending() == 4);
    context.track("fresh");
    http->statuses = {200, 200, 413, 413, 413};
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->names.at(21) == std::vector<std::string>{"fresh"});
    REQUIRE(http->names.at(22) == std::vector<std::string>{"3", "4"});
    REQUIRE(context.pending() == 2);
    context.publish();
    REQUIRE(context.pending() == 0);
}

TEST_CASE_METHOD(PublishFixture, "Rejected exposures and goals resume independently", "[batches]") {
    http->statuses = {413, 413, 413, 413, 200, 200, 401};
    context.treatment("missing");
    for (auto name : {"bad", "one", "two"}) context.track(name);
    REQUIRE_THROWS(context.publish());
    REQUIRE(context.pending() == 4);
    REQUIRE_THROWS(context.publish());
    REQUIRE(context.pending() == 1);
    context.publish();
    REQUIRE(http->names.at(4) == std::vector<std::string>{"one", "two"});
    REQUIRE(http->names.at(5) == std::vector<std::string>{"missing"});
    REQUIRE(http->names.at(6) == std::vector<std::string>{"bad"});
    REQUIRE(http->names.at(7) == std::vector<std::string>{"bad"});
    REQUIRE(context.pending() == 0);
}

TEST_CASE_METHOD(PublishFixture, "Oversized shared metadata keeps the whole queue", "[batches]") {
    context.set_attribute("shared", std::string(10 * mib, 'x'));
    context.track("g");
    REQUIRE_THROWS_WITH(context.publish(), "Publish metadata exceeds the collector size limit");
    REQUIRE(context.pending() == 1);
    REQUIRE(http->sizes.empty());
}

TEST_CASE_METHOD(PublishFixture, "A recovered goal gets a turn past rejected exposures", "[batches]") {
    http->statuses = {413, 413, 413, 413, 200, 413, 413, 413};
    context.track("goal");
    REQUIRE_THROWS(context.publish());
    context.treatment("first");
    context.treatment("second");
    REQUIRE_THROWS(context.publish());
    REQUIRE(context.pending() == 3);
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->names.at(4) == std::vector<std::string>{"goal"});
    REQUIRE(context.pending() == 2);
    context.publish();
    REQUIRE(context.pending() == 0);
}

TEST_CASE_METHOD(PublishFixture, "Fresh rejections cannot consume every retry", "[batches]") {
    http->statuses = {413, 413, 413, 200, 413, 413, 200, 413, 413, 413, 413, 413, 413, 200, 413, 413};
    context.track("recovered");
    REQUIRE_THROWS(context.publish());
    for (auto name : {"fresh1", "fresh2", "fresh3"}) {
        context.track(name);
        context.track("bad");
        context.track("bad");
        REQUIRE_THROWS(context.publish());
    }
    REQUIRE(http->names.at(3) == std::vector<std::string>{"fresh1"});
    REQUIRE(http->names.at(6) == std::vector<std::string>{"recovered"});
    REQUIRE(http->names.at(13) == std::vector<std::string>{"fresh2"});
    REQUIRE(context.pending() == 7);
}

TEST_CASE_METHOD(PublishFixture, "A forwarding override keeps its single request and future", "[batches]") {
    struct Forward : DefaultContextPublisher {
        using DefaultContextPublisher::DefaultContextPublisher;
        size_t handled = 0;
        std::future<void> publish(const PublishEvent& event) override {
            auto result = DefaultContextPublisher::publish(event);
            try {
                result.get();
            } catch (const std::runtime_error&) {
                handled = event.goals.size();
            }
            return {};
        }
    };
    auto custom = std::make_shared<Forward>(client);
    Context ctx(ContextConfig{}, ContextData{}, nullptr, custom);
    SECTION("Unauthorized") { http->statuses = {401}; }
    SECTION("Payload too large") { http->statuses = {413}; }
    for (int i = 0; i < 9001; ++i) ctx.track("g");
    REQUIRE(ctx.publish().goals.size() == 9001);
    REQUIRE(http->names.size() == 1);
    REQUIRE(http->names.front().size() == 9001);
    REQUIRE(custom->handled == 9001);
    REQUIRE(ctx.pending() == 0);
}

TEST_CASE_METHOD(PublishFixture, "A growing queue cannot starve a goal that recovers later", "[batches]") {
    for (bool exposures : {false, true}) {
        for (int delay : {0, 1, 2, 3}) {
            INFO("delay = " << delay << ", exposures = " << exposures);
            auto ctx = make_context();
            int round = 0;
            int delivered = 0;
            http->on_put = [&] {
                const bool recovered = round > delay && http->names.back() == std::vector<std::string>{"old"};
                if (recovered) ++delivered;
                http->statuses.push_back(recovered ? 200 : 413);
            };
            ctx->track("old");
            if (delay) {
                REQUIRE_THROWS(ctx->publish());
            }
            for (round = 1; round <= 10; ++round) {
                for (int i = 0; i < 2; ++i) {
                    const auto name = "bad" + std::to_string(2 * round + i);
                    if (exposures) ctx->treatment(name);
                    else ctx->track(name);
                }
                REQUIRE_THROWS(ctx->publish());
            }
            CHECK(ctx->pending() == 20);
            CHECK(delivered == 1);
            http->on_put = {};
        }
    }
}

TEST_CASE_METHOD(PublishFixture, "Collector recovery drains both retry groups and the fresh tail", "[batches]") {
    http->statuses = {413, 413, 413, 413};
    context.track("old");
    REQUIRE_THROWS(context.publish());
    context.track("one");
    context.track("two");
    REQUIRE_THROWS(context.publish());
    REQUIRE(context.pending() == 3);

    http->names.clear();
    context.track("tail");
    context.publish();
    REQUIRE(http->names == std::vector<std::vector<std::string>>{{"old"}, {"one", "two"}, {"tail"}});
    REQUIRE(context.pending() == 0);
}

TEST_CASE_METHOD(PublishFixture, "Local oversize advances a retry past permanently rejected exposures", "[batches]") {
    int delivered = 0;
    int round = 0;
    http->on_put = [&] {
        const bool accept = round >= 5 && http->names.back() == std::vector<std::string>{"recoverable"};
        if (accept) ++delivered;
        http->statuses.push_back(accept ? 200 : 413);
    };
    context.track("oversized", {{"p", std::string(10 * mib, 'x')}});
    context.track("recoverable");
    REQUIRE_THROWS(context.publish());
    context.treatment("first");
    context.treatment("second");
    for (round = 1; round <= 9; ++round) {
        REQUIRE_THROWS(context.publish());
    }
    REQUIRE(delivered == 1);
    REQUIRE(context.pending() == 3);
}

TEST_CASE_METHOD(PublishFixture, "A final successful fresh request preserves the older retry turn", "[batches][budget]") {
    context.set_unit("session", "123");
    http->statuses = {413};
    context.track("old");
    REQUIRE_THROWS(context.publish());
    std::vector<std::string> accepted;
    http->on_put = [&] {
        const bool ok = http->sizes.back() <= 512 * 1024;
        http->statuses.push_back(ok ? 200 : 413);
        if (ok) accepted.insert(accepted.end(), http->names.back().begin(), http->names.back().end());
    };
    const auto properties = nlohmann::json{{"p", std::string(300 * 1024, 'x')}};
    std::vector<std::string> expected;
    for (int round = 0; round < 3; ++round) {
        const auto start = http->names.size();
        if (round == 1) expected.push_back("old");
        for (int i = 0; i < 28; ++i) {
            expected.push_back(std::to_string(round * 28 + i));
            context.track(expected.back(), properties);
        }
        REQUIRE_THROWS(context.publish());
        CHECK(http->names.size() - start <= 33);
        if (round == 1) CHECK(http->names.at(start) == std::vector<std::string>{"old"});
        CHECK(context.pending() + accepted.size() == 1 + (round + 1) * 28);
    }
    context.publish();
    CHECK(accepted == expected);
    CHECK(context.pending() == 0);
}

TEST_CASE_METHOD(PublishFixture, "Batch rejections cannot starve a goal behind fresh exposures", "[batches][budget]") {
    int deferred = 0;
    SECTION("Only fresh traffic") {
        context.track("goal");
    }
    SECTION("Both retry queues also have work") {
        http->statuses = {413, 413, 413};
        context.treatment("old exposure");
        context.track("old goal");
        REQUIRE_THROWS(context.publish());
        deferred = 2;
        context.track("goal");
    }
    std::vector<std::string> accepted;
    http->on_put = [&] {
        const auto& names = http->names.back();
        http->statuses.push_back(names.size() == 1 ? 200 : 413);
        if (names.size() == 1) accepted.push_back(names.front());
    };
    for (int round = 0; round < 3; ++round) {
        const auto start = http->names.size();
        for (int i = 0; i < 63; ++i) context.treatment(std::to_string(round * 63 + i));
        REQUIRE_THROWS(context.publish());
        CHECK(http->names.size() - start <= 33);
        CHECK(context.pending() + accepted.size() == (round + 1) * 63 + 1 + deferred);
    }
    CHECK(std::count(accepted.begin(), accepted.end(), "goal") == 1);
    if (deferred) {
        CHECK(std::count(accepted.begin(), accepted.end(), "old exposure") == 1);
        CHECK(std::count(accepted.begin(), accepted.end(), "old goal") == 1);
    }
}

TEST_CASE_METHOD(PublishFixture, "A first rejection at the request limit gives goals a turn", "[batches][budget]") {
    for (int i = 0; i < 300; ++i) context.set_unit(std::to_string(i), "user");
    context.track("goal");
    http->on_put = [&] {
        const auto& names = http->names.back();
        http->statuses.push_back(names.size() > 1 && names.back() == "goal" ? 413 : 200);
    };
    for (int i = 0; i < 961; ++i) context.treatment(std::to_string(i));
    REQUIRE_THROWS(context.publish());
    REQUIRE(http->names.size() == 33);
    REQUIRE(context.pending() == 2);
    for (int i = 961; i < 1921; ++i) context.treatment(std::to_string(i));
    context.publish();
    CHECK(http->names.at(33) == std::vector<std::string>{"goal"});
    CHECK(context.pending() == 0);
}
