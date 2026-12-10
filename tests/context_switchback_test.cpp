// Port of java-sdk ContextSwitchbackTest (core-api/src/test/java/com/absmartly/sdk/
// ContextSwitchbackTest.java at 07807b5) through the C++ Context. Same units, seeds, anchors and
// expected schedules. The Java tests that need an injectable AudienceMatcher or threads have no C++
// counterpart (a Context is single-threaded and its matcher is fixed); their behaviour is pinned
// through the public API below where it is observable.
#include "switchback_support.h"

#include <algorithm>
#include <atomic>
#include <new>

using namespace sbtest;

namespace {

const char* UNIT_TYPE = "store_id";
const char* UID = "e791e240fcd3df7d238cfc285f475e8152fcc0ec";
// hash_unit(UID): the MD5/base64url string the Collector's UnitHasher also produces.
const char* UID_HASH = "pAE3a1i5Drs5mKRNq56adA";

const int32_t SEED_HI = -5;
const int32_t SEED_LO = -7;
const int64_t SEED = seed_of(SEED_HI, SEED_LO);

// The store unit's cluster value: attribute CLUSTER_PATH, set on every default context.
const char* CLUSTER_PATH = "store_key";
const char* CLUSTER_KEY = "store-42";
// Periods 0..11 of the raw key "store-42" under (SEED_HI, SEED_LO), from an independent Python
// reference (murmur3 over the platform formulas) that reproduces every golden vector.
const std::vector<int> EXPECTED_2_ARMS = {0, 1, 0, 1, 1, 0, 1, 0, 1, 0, 0, 1};
const std::vector<int> EXPECTED_3_ARMS = {0, 2, 1, 2, 1, 0, 1, 2, 0, 1, 0, 2};
const std::vector<int> EXPECTED_10_ARMS = {8, 3, 7, 4, 2, 0, 5, 1, 9, 6, 3, 7};
// The same reference fed UID_HASH and the raw UID: what keying by the unit would serve.
const std::vector<int> UID_HASH_3_ARMS = {1, 2, 0, 2, 1, 0, 2, 0, 1, 1, 2, 0};
const std::vector<int> UID_3_ARMS = {2, 0, 1, 0, 1, 2, 1, 2, 0, 0, 1, 2};

const char* STRICT_GOLD_AUDIENCE = R"({"filter":[{"eq":[{"var":"tier"},{"value":"gold"}]}]})";
const char* ASSIGN_VARIANT_1 = R"({"rules":[{"type":"assign","environments":[],"variant":1}]})";
const char* ASSIGN_VARIANT_2 = R"({"rules":[{"type":"assign","environments":[],"variant":2}]})";

ExperimentData switchback(int id, const std::string& name, int arms, int64_t period_ms) {
    ExperimentData e;
    e.id = id;
    e.name = name;
    e.unitType = UNIT_TYPE;
    e.iteration = 1;
    e.seedHi = SEED_HI;
    e.seedLo = SEED_LO;
    for (int i = 0; i < arms; ++i) {
        e.split.push_back(1.0 / arms);
        e.variants.push_back({std::string(1, static_cast<char>('A' + i)), "{\"sb.arm\":" + std::to_string(i) + "}"});
    }
    e.trafficSeedHi = 1;
    e.trafficSeedLo = 2;
    e.trafficSplit = {0.0, 1.0};
    e.application = "website";
    e.randomizationType = "switchback";
    e.switchbackClusters = clusters({{UNIT_TYPE, CLUSTER_PATH}});
    e.switchbackStartAt = ANCHOR;
    e.switchbackPeriodMs = period_ms;
    e.switchbackCarryoverDurationMs = 0;
    e.switchbackBurnInDurationMs = 0;
    e.switchbackBurnOutDurationMs = 0;
    e.switchbackDesignType = "balanced_block";
    e.switchbackEstimand = "global_average_treatment_effect";
    return e;
}

ExperimentData switchback(int arms, int64_t period_ms) { return switchback(1, "exp_sb", arms, period_ms); }

ExperimentData as_unit(ExperimentData e) {
    e.randomizationType.clear();
    e.switchbackClusters = nullptr;
    e.switchbackStartAt.reset();
    e.switchbackPeriodMs.reset();
    return e;
}

// Holdout 11 for UID under seed (13, 111); split decides whether UID is held out.
HoldoutData holdout(std::vector<double> split) {
    HoldoutData h;
    h.id = 11;
    h.name = "holdout_a";
    h.unitType = UNIT_TYPE;
    h.iteration = 1;
    h.seedHi = 13;
    h.seedLo = 111;
    h.split = std::move(split);
    return h;
}

// A context with the store unit and the cluster attribute set at the current clock reading.
std::unique_ptr<Context> create(ContextData data, ContextConfig config = units({{UNIT_TYPE, UID}}),
                                std::shared_ptr<ContextEventLogger> logger = nullptr) {
    auto context = std::make_unique<Context>(config, std::move(data), std::move(logger));
    context->set_attribute(CLUSTER_PATH, CLUSTER_KEY);
    return context;
}

json store_exposure(int id, const std::string& name, int variant, int64_t at, Flags f = {}) {
    return exposure(id, name, UNIT_TYPE, variant, at, f);
}

std::vector<int> peek_schedule(Context& context, const std::string& name, int64_t period_ms, int periods) {
    std::vector<int> result;
    for (int i = 0; i < periods; ++i) {
        TestClock::now = ANCHOR + i * period_ms;
        result.push_back(context.peek(name));
    }
    return result;
}

const Flags RULE{false, true, false, false, false, false, true};
const Flags STRICT_MISMATCH{false, true, false, false, false, true, false};
const Flags OVERRIDDEN{false, true, true, false, false, false, false};

}

TEST_CASE("Switchback: the cluster identity is the raw cluster value", "[switchback][context]") {
    ClockScope clock;
    REQUIRE(hash_unit(UID) == UID_HASH);
    auto context = create(data_of({switchback(3, HOUR)}));
    const auto served = peek_schedule(*context, "exp_sb", HOUR, 12);

    REQUIRE(served == EXPECTED_3_ARMS);
    REQUIRE(served != UID_HASH_3_ARMS);
    REQUIRE(served != UID_3_ARMS);
    bool hashed_differs = false;
    for (int i = 0; i < 12; ++i) {
        REQUIRE(assign_switchback(CLUSTER_KEY, i, SEED, 3) == served[static_cast<size_t>(i)]);
        hashed_differs |= assign_switchback(hash_unit(CLUSTER_KEY), i, SEED, 3) != served[static_cast<size_t>(i)];
    }
    REQUIRE(hashed_differs);
}

TEST_CASE("Switchback: serves two, three and ten arm permutations", "[switchback][context]") {
    ClockScope clock;
    auto context = create(data_of({switchback(1, "exp_2", 2, HOUR), switchback(2, "exp_3", 3, HOUR),
                                   switchback(3, "exp_10", 10, HOUR)}));
    REQUIRE(peek_schedule(*context, "exp_2", HOUR, 12) == EXPECTED_2_ARMS);
    REQUIRE(peek_schedule(*context, "exp_3", HOUR, 12) == EXPECTED_3_ARMS);
    REQUIRE(peek_schedule(*context, "exp_10", HOUR, 12) == EXPECTED_10_ARMS);
}

TEST_CASE("Switchback: one hour boundary at the exact edge milliseconds", "[switchback][context][period]") {
    ClockScope clock;
    auto context = create(data_of({switchback(2, HOUR)}));
    const std::vector<std::pair<int64_t, int>> edges = {
        {ANCHOR - 1, 0}, {ANCHOR, EXPECTED_2_ARMS[0]}, {ANCHOR + HOUR - 1, EXPECTED_2_ARMS[0]},
        {ANCHOR + HOUR, EXPECTED_2_ARMS[1]}, {ANCHOR + 3 * HOUR - 1, EXPECTED_2_ARMS[2]},
        {ANCHOR + 3 * HOUR, EXPECTED_2_ARMS[3]}};
    for (const auto& [now, variant] : edges) {
        TestClock::now = now;
        INFO(now - ANCHOR);
        REQUIRE(context->peek("exp_sb") == variant);
    }
}

TEST_CASE("Switchback: twenty-four hour boundary at the exact edge milliseconds", "[switchback][context][period]") {
    ClockScope clock;
    auto context = create(data_of({switchback(2, DAY)}));
    const std::vector<std::pair<int64_t, int>> edges = {
        {ANCHOR - 1, 0}, {ANCHOR, EXPECTED_2_ARMS[0]}, {ANCHOR + HOUR, EXPECTED_2_ARMS[0]},
        {ANCHOR + DAY - 1, EXPECTED_2_ARMS[0]}, {ANCHOR + DAY, EXPECTED_2_ARMS[1]},
        {ANCHOR + 4 * DAY - 1, EXPECTED_2_ARMS[3]}, {ANCHOR + 4 * DAY, EXPECTED_2_ARMS[4]}};
    for (const auto& [now, variant] : edges) {
        TestClock::now = now;
        INFO(now - ANCHOR);
        REQUIRE(context->peek("exp_sb") == variant);
    }
}

TEST_CASE("Switchback: an unaligned start is unservable and before the anchor is ineligible",
          "[switchback][context][period]") {
    ClockScope clock;
    auto aligned = switchback(1, "exp_aligned", 2, HOUR);
    aligned.switchbackStartAt = ANCHOR + HOUR;
    auto unaligned = switchback(2, "exp_unaligned", 2, HOUR);
    const int64_t start = ANCHOR + 1234567;
    unaligned.switchbackStartAt = start;
    auto context = create(data_of({aligned, unaligned}));

    for (int64_t now : {ANCHOR, start - 1, start, ANCHOR + HOUR - 1}) {
        TestClock::now = now;
        REQUIRE(context->treatment("exp_aligned") == 0);
        REQUIRE(context->treatment("exp_unaligned") == 0);
    }
    REQUIRE(context->pending() == 0);
    for (int i = 1; i < 4; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        REQUIRE(context->treatment("exp_aligned") == EXPECTED_2_ARMS[static_cast<size_t>(i - 1)]);
        REQUIRE(context->treatment("exp_unaligned") == 0);
        TestClock::now = start + i * HOUR;
        REQUIRE(context->treatment("exp_unaligned") == 0);
    }
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_aligned", EXPECTED_2_ARMS[0], ANCHOR + HOUR),
                                               store_exposure(1, "exp_aligned", EXPECTED_2_ARMS[1], ANCHOR + 2 * HOUR),
                                               store_exposure(1, "exp_aligned", EXPECTED_2_ARMS[2], ANCHOR + 3 * HOUR)}));
}

TEST_CASE("Switchback: an anchor off the hour or out of range is unservable", "[switchback][context][period]") {
    ClockScope clock;
    const int64_t max_anchor = 253402300800000;
    for (int64_t start_at : {ANCHOR + 1, ANCHOR - 1, ANCHOR + 30 * 60000, ANCHOR + HOUR - 1, -HOUR, int64_t{-1},
                             max_anchor, max_anchor + HOUR, INT64_MAX - (INT64_MAX % HOUR)}) {
        INFO("startAt " << start_at);
        auto experiment = switchback(2, HOUR);
        experiment.switchbackStartAt = start_at;
        TestClock::now = 0;
        auto context = create(data_of({experiment}));
        // start_at + HOUR saturates: INT64_MAX - (INT64_MAX % HOUR) + HOUR would overflow.
        const int64_t after = start_at > INT64_MAX - HOUR ? INT64_MAX : start_at + HOUR;
        for (int64_t now : {int64_t{0}, ANCHOR, ANCHOR + 2 * HOUR + 1, start_at, after, max_anchor + DAY}) {
            TestClock::now = now;
            REQUIRE(context->treatment("exp_sb") == 0);
            REQUIRE(context->variable_value("sb.arm", -1) == 0);
        }
        REQUIRE(context->pending() == 0);
    }
    // In-range hour-aligned anchors, including 0 and the last hour before the bound, serve.
    for (int64_t start_at : {int64_t{0}, ANCHOR, max_anchor - HOUR}) {
        auto experiment = switchback(2, HOUR);
        experiment.switchbackStartAt = start_at;
        TestClock::now = start_at + HOUR;
        auto context = create(data_of({experiment}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
        REQUIRE(context->pending() == 1);
    }
}

TEST_CASE("Switchback: a null start is ineligible and never falls back to unit assignment",
          "[switchback][context][period]") {
    ClockScope clock;
    auto experiment = switchback(2, HOUR);
    experiment.switchbackStartAt.reset();
    auto context = create(data_of({experiment}));
    for (int i = 0; i < 4; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        REQUIRE(context->treatment("exp_sb") == 0);
        // Variant 0's own config, like any ineligible assignment.
        REQUIRE(context->variable_value("sb.arm", -1) == 0);
    }
    REQUIRE(context->pending() == 0);
}

TEST_CASE("Switchback: the same period is cached and the next one rolls over with one exposure each",
          "[switchback][context][exposure]") {
    ClockScope clock;
    auto context = create(data_of({switchback(2, HOUR)}));
    TestClock::now = ANCHOR + 10;
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 1);
    TestClock::now = ANCHOR + HOUR - 1;
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->peek("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 1);

    TestClock::now = ANCHOR + HOUR;
    REQUIRE(context->peek("exp_sb") == EXPECTED_2_ARMS[1]);
    REQUIRE(context->pending() == 1);
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    REQUIRE(context->pending() == 2);
    TestClock::now = ANCHOR + HOUR + 30 * 60000;
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    REQUIRE(context->pending() == 2);

    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", EXPECTED_2_ARMS[0], ANCHOR + 10),
                                               store_exposure(1, "exp_sb", EXPECTED_2_ARMS[1], ANCHOR + HOUR)}));
}

TEST_CASE("Switchback: variable lookups follow the period and expose once per period", "[switchback][context][variables]") {
    ClockScope clock;
    auto context = create(data_of({switchback(3, HOUR)}));
    REQUIRE(context->variable_keys() == std::map<std::string, std::vector<std::string>>{{"sb.arm", {"exp_sb"}}});
    REQUIRE(context->experiments() == std::vector<std::string>{"exp_sb"});
    for (int i = 0; i < 3; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        const int expected = EXPECTED_3_ARMS[static_cast<size_t>(i)];
        REQUIRE(context->peek_variable_value("sb.arm", -1) == expected);
        REQUIRE(context->variable_value("sb.arm", -1) == expected);
        REQUIRE(context->variable_value("sb.arm", -1) == expected);
        REQUIRE(context->treatment("exp_sb") == expected);
    }
    REQUIRE(context->pending() == 3);
}

TEST_CASE("Switchback: no linked unit is unassigned and never falls back", "[switchback][context]") {
    ClockScope clock;
    auto experiment = switchback(2, HOUR);
    experiment.unitType = "user_id";
    auto context = create(data_of({experiment}), units({{"user_id", UID}}));
    for (int i = 0; i < 3; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        REQUIRE(context->peek("exp_sb") == 0);
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->variable_value("sb.arm", -1) == -1);
    }
    REQUIRE(context->pending() == 0);

    context->set_unit(UNIT_TYPE, UID);
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[2]);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", EXPECTED_2_ARMS[2], ANCHOR + 2 * HOUR)}));
}

TEST_CASE("Switchback: full-on serves the full-on variant in every period", "[switchback][context][precedence]") {
    ClockScope clock;
    auto experiment = switchback(3, HOUR);
    experiment.fullOnVariant = 2;
    auto context = create(data_of({experiment}));
    json expected = json::array();
    for (int i = 0; i < 4; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        REQUIRE(context->treatment("exp_sb") == 2);
        expected.push_back(store_exposure(1, "exp_sb", 2, ANCHOR + i * HOUR, {true, true, false, true}));
    }
    REQUIRE(published(*context) == expected);
}

TEST_CASE("Switchback: override and custom assignment win in every period", "[switchback][context][precedence]") {
    ClockScope clock;
    auto context = create(data_of({switchback(1, "exp_override", 3, HOUR), switchback(2, "exp_custom", 3, HOUR)}));
    context->set_override("exp_override", 7);
    context->set_custom_assignment("exp_custom", 2);
    json expected = json::array();
    for (int i = 0; i < 3; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        REQUIRE(context->treatment("exp_override") == 7);
        REQUIRE(context->treatment("exp_custom") == 2);
        expected.push_back(store_exposure(1, "exp_override", 7, TestClock::now, OVERRIDDEN));
        expected.push_back(store_exposure(2, "exp_custom", 2, TestClock::now, {true, true, false, false, true}));
    }
    REQUIRE(published(*context) == expected);
}

TEST_CASE("Switchback: traffic eligibility is sticky on the serving unit", "[switchback][context][traffic]") {
    ClockScope clock;
    int eligible_count = 0;
    int ineligible_count = 0;
    for (int u = 0; u < 24; ++u) {
        auto sb = switchback(1, "exp_sb", 2, HOUR);
        sb.trafficSplit = {0.5, 0.5};
        auto twin = switchback(2, "exp_unit", 2, HOUR);
        twin.trafficSplit = {0.5, 0.5};
        twin.randomizationType.clear();
        twin.switchbackStartAt.reset();

        TestClock::now = ANCHOR;
        auto context = create(data_of({sb, twin}), units({{UNIT_TYPE, "store_" + std::to_string(u)}}));
        context->treatment("exp_unit");
        for (int i = 0; i < 4; ++i) {
            TestClock::now = ANCHOR + i * HOUR;
            context->treatment("exp_sb");
        }
        const auto exposures = context->publish().exposures;
        REQUIRE(exposures.size() == 5);
        const bool twin_eligible = exposures[0].eligible;
        for (size_t i = 1; i < exposures.size(); ++i) {
            REQUIRE(exposures[i].name == "exp_sb");
            REQUIRE(exposures[i].eligible == twin_eligible);
            if (!twin_eligible) REQUIRE(exposures[i].variant == 0);
        }
        (twin_eligible ? eligible_count : ineligible_count)++;
    }
    REQUIRE(eligible_count > 0);
    REQUIRE(ineligible_count > 0);
}

TEST_CASE("Switchback: unit experiments are unaffected", "[switchback][context]") {
    ClockScope clock;
    auto unit = switchback(2, HOUR);
    unit.randomizationType = "unit";
    auto absent = switchback(2, "exp_absent", 2, HOUR);
    absent.randomizationType.clear();
    auto context = create(data_of({unit, absent}));
    const int variant = context->treatment("exp_sb");
    const int absent_variant = context->treatment("exp_absent");
    for (int i = 1; i < 6; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        REQUIRE(context->treatment("exp_sb") == variant);
        REQUIRE(context->treatment("exp_absent") == absent_variant);
    }
    REQUIRE(context->pending() == 2);
}

TEST_CASE("Switchback: refresh invalidates on grid fields but not on analysis-only fields", "[switchback][context][refresh]") {
    ClockScope clock;
    auto context = create(data_of({switchback(2, HOUR)}));
    TestClock::now = ANCHOR + 10;
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 1);

    auto burns = switchback(2, HOUR);
    burns.switchbackBurnInDurationMs = 600000;
    burns.switchbackBurnOutDurationMs = 300000;
    burns.switchbackCarryoverDurationMs = 900000;
    burns.switchbackEstimand = "other";
    context->refresh(data_of({burns}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 1);

    // Same period index 0 under both grids, so only the identity comparison can invalidate.
    context->refresh(data_of({switchback(2, 2 * HOUR)}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 2);

    auto design = switchback(2, 2 * HOUR);
    design.switchbackDesignType = "other_design";
    context->refresh(data_of({design}));
    context->treatment("exp_sb");
    REQUIRE(context->pending() == 3);

    auto to_unit = switchback(2, 2 * HOUR);
    to_unit.randomizationType = "unit";
    context->refresh(data_of({to_unit}));
    context->treatment("exp_sb");
    REQUIRE(context->pending() == 4);

    context->refresh(data_of({switchback(2, 2 * HOUR)}));
    context->treatment("exp_sb");
    REQUIRE(context->pending() == 5);

    // The cluster map (types, paths and their order) and the allow-list are identity.
    auto path = switchback(2, 2 * HOUR);
    path.switchbackClusters = clusters({{UNIT_TYPE, "'store_key'"}});
    context->refresh(data_of({path}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 6);

    auto added = switchback(2, 2 * HOUR);
    added.switchbackClusters = clusters({{UNIT_TYPE, "'store_key'"}, {"device_id", "city"}});
    context->refresh(data_of({added}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 7);

    auto reordered = switchback(2, 2 * HOUR);
    reordered.switchbackClusters = clusters({{"device_id", "city"}, {UNIT_TYPE, "'store_key'"}});
    context->refresh(data_of({reordered}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 8);

    auto values = reordered;
    values.switchbackClusterValues = std::vector<std::string>{CLUSTER_KEY};
    context->refresh(data_of({values}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 9);

    // An unrelated unitType edit is not identity: switchbacks never read it.
    auto unit_type = values;
    unit_type.unitType = "anything";
    context->refresh(data_of({unit_type}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 9);
}

TEST_CASE("Switchback: a refresh that sets the start starts the grid", "[switchback][context][refresh]") {
    ClockScope clock;
    auto pending = switchback(2, HOUR);
    pending.switchbackStartAt.reset();
    auto context = create(data_of({pending}));
    TestClock::now = ANCHOR + 10;
    REQUIRE(context->treatment("exp_sb") == 0);
    context->refresh(data_of({switchback(2, HOUR)}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 1);
}

TEST_CASE("Switchback: a refresh that moves the start starts over", "[switchback][context][refresh]") {
    ClockScope clock(ANCHOR + 10);
    auto context = create(data_of({switchback(2, HOUR)}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    TestClock::now = ANCHOR + HOUR + 10;
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    REQUIRE(context->pending() == 2);
    // Period 0 of the moved grid shares its index with a retained slot of the old one, so only the
    // identity comparison can tell them apart.
    auto moved = switchback(2, HOUR);
    moved.switchbackStartAt = ANCHOR + HOUR;
    context->refresh(data_of({moved}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 3);
}

TEST_CASE("Switchback: holdouts never apply to a switchback", "[switchback][context][holdouts]") {
    ClockScope clock;
    // split [0.1, 0.9] holds UID out (arm 0).
    auto covered = switchback(2, HOUR);
    covered.holdoutIds = {11};
    auto context = create(data_of({covered}, {holdout({0.1, 0.9})}));
    json expected = json::array();
    for (int i = 0; i < 3; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[static_cast<size_t>(i)]);
        REQUIRE(context->variable_value("sb.arm", -1) == EXPECTED_2_ARMS[static_cast<size_t>(i)]);
        expected.push_back(store_exposure(1, "exp_sb", EXPECTED_2_ARMS[static_cast<size_t>(i)], TestClock::now));
    }
    REQUIRE(published(*context) == expected);
}

TEST_CASE("Switchback: an assignment rule overrides the schedule, before the anchor too", "[switchback][context][rules]") {
    ClockScope clock;
    auto experiment = switchback(2, HOUR);
    experiment.assignmentRules = ASSIGN_VARIANT_1;
    for (int u = 0; u < 10; ++u) {
        TestClock::now = ANCHOR - 1;
        auto context = create(data_of({experiment}), units({{UNIT_TYPE, "user-" + std::to_string(u)}}));
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(context->variable_value("sb.arm", -1) == 1);
        json expected = json::array({store_exposure(1, "exp_sb", 1, ANCHOR - 1, RULE)});
        for (int i = 0; i < 4; ++i) {
            TestClock::now = ANCHOR + i * HOUR;
            REQUIRE(context->treatment("exp_sb") == 1);
            expected.push_back(store_exposure(1, "exp_sb", 1, TestClock::now, RULE));
        }
        REQUIRE(published(*context) == expected);
    }
}

TEST_CASE("Switchback: an unservable schedule only replaces the draw, not full-on or rules", "[switchback][context][rules]") {
    ClockScope clock;
    auto full_on = switchback(1, "sb_full_on", 2, HOUR);
    full_on.switchbackStartAt.reset();
    full_on.fullOnVariant = 1;
    auto rules = switchback(2, "sb_rules", 2, HOUR);
    rules.switchbackPeriodMs = 0;
    rules.assignmentRules = ASSIGN_VARIANT_1;
    auto unaligned = switchback(3, "sb_unaligned_rules", 2, HOUR);
    unaligned.switchbackStartAt = ANCHOR + 1;
    unaligned.assignmentRules = ASSIGN_VARIANT_1;
    auto context = create(data_of({full_on, rules, unaligned}), units({{UNIT_TYPE, "15"}}));
    REQUIRE(context->treatment("sb_full_on") == 1);
    REQUIRE(context->treatment("sb_rules") == 1);
    REQUIRE(context->treatment("sb_unaligned_rules") == 1);
    REQUIRE(published(*context) == json::array({store_exposure(1, "sb_full_on", 1, ANCHOR, {true, true, false, true}),
                                               store_exposure(2, "sb_rules", 1, ANCHOR, RULE),
                                               store_exposure(3, "sb_unaligned_rules", 1, ANCHOR, RULE)}));
}

TEST_CASE("Switchback: assignment rules do not apply to an ineligible cluster", "[switchback][context][rules]") {
    ClockScope clock;
    auto experiment = switchback(2, HOUR);
    experiment.assignmentRules = ASSIGN_VARIANT_1;
    experiment.switchbackClusterValues = std::vector<std::string>{"other-store"};
    auto context = create(data_of({experiment}));
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(context->pending() == 0);
}

TEST_CASE("Switchback: a split rule randomises over the serving unit", "[switchback][context][rules]") {
    ClockScope clock;
    auto experiment = switchback(2, HOUR);
    experiment.unitType = "user_id";
    experiment.assignmentRules = R"({"rules":[{"type":"split","environments":[],"percentages":"50/50"}]})";
    int ones = 0;
    for (int u = 0; u < 32; ++u) {
        const std::string uid = "store-" + std::to_string(u);
        const int expected = VariantAssigner(hash_unit(uid)).assign({0.5, 0.5}, SEED_HI, SEED_LO);
        auto context = create(data_of({experiment}), units({{UNIT_TYPE, uid}, {"user_id", "fixed-user"}}));
        REQUIRE(context->treatment("exp_sb") == expected);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", expected, ANCHOR, RULE)}));
        ones += expected;
    }
    REQUIRE((ones > 0 && ones < 32));
}

TEST_CASE("Switchback: a strict audience mismatch is recorded as control", "[switchback][context][audience]") {
    ClockScope clock;
    auto experiment = switchback(2, HOUR);
    experiment.audience = STRICT_GOLD_AUDIENCE;
    experiment.audienceStrict = true;
    SECTION("in a period") {
        auto context = create(data_of({experiment}));
        TestClock::now = ANCHOR + HOUR;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR + HOUR, STRICT_MISMATCH)}));
    }
    SECTION("before the anchor") {
        TestClock::now = ANCHOR - 1;
        auto context = create(data_of({experiment}));
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR - 1, STRICT_MISMATCH)}));
    }
    SECTION("with an unservable schedule") {
        experiment.switchbackStartAt.reset();
        TestClock::now = ANCHOR + HOUR + 3;
        auto context = create(data_of({experiment}));
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR + HOUR + 3, STRICT_MISMATCH)}));
    }
}

TEST_CASE("Switchback: a refresh that only flips audienceStrict re-resolves the cached slot",
          "[switchback][context][audience][refresh]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    // Period 1 draws 1, so a control 0 can only be the strict mismatch.
    REQUIRE(EXPECTED_2_ARMS[1] == 1);
    auto lenient = switchback(2, HOUR);
    lenient.audience = STRICT_GOLD_AUDIENCE;
    auto strict = lenient;
    strict.audienceStrict = true;
    SECTION("to strict") {
        auto context = create(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 1);
        context->refresh(data_of({strict}));
        TestClock::now = ANCHOR + HOUR + 7;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(published(*context) ==
                json::array({store_exposure(1, "exp_sb", 1, ANCHOR + HOUR + 5, {true, true, false, false, false, true}),
                             store_exposure(1, "exp_sb", 0, ANCHOR + HOUR + 7, STRICT_MISMATCH)}));
    }
    SECTION("to lenient") {
        auto context = create(data_of({strict}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({lenient}));
        TestClock::now = ANCHOR + HOUR + 7;
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(published(*context) ==
                json::array({store_exposure(1, "exp_sb", 0, ANCHOR + HOUR + 5, STRICT_MISMATCH),
                             store_exposure(1, "exp_sb", 1, ANCHOR + HOUR + 7, {true, true, false, false, false, true})}));
    }
}

TEST_CASE("Switchback: an audienceStrict-only refresh does not re-expose an ineligible arm-0 slot",
          "[switchback][context][audience][refresh]") {
    auto lenient = switchback(2, HOUR);
    lenient.audience = STRICT_GOLD_AUDIENCE;
    auto strict = lenient;
    strict.audienceStrict = true;
    SECTION("traffic miss") {
        ClockScope clock(ANCHOR + HOUR + 5);
        lenient.trafficSplit = strict.trafficSplit = {1.0, 0.0};
        auto context = create(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({strict}));
        TestClock::now = ANCHOR + HOUR + 7;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR + HOUR + 5,
                                                                   {true, false, false, false, false, true})}));
    }
    SECTION("before the anchor: the silent control recorded nothing, so the strict mismatch is recorded") {
        ClockScope clock(ANCHOR - 10);
        auto context = create(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 0);
        context->refresh(data_of({strict}));
        TestClock::now = ANCHOR - 5;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR - 5, STRICT_MISMATCH)}));
    }
    SECTION("alternating strictness records each arm of the period once") {
        // Period 1 draws 1: lenient serves 1, strict serves the mismatch's 0.
        ClockScope clock(ANCHOR + HOUR + 5);
        REQUIRE(EXPECTED_2_ARMS[1] == 1);
        auto context = create(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 1);
        for (const auto& edited : {strict, lenient, strict, lenient}) {
            context->refresh(data_of({edited}));
            TestClock::now += 1;
            REQUIRE(context->treatment("exp_sb") == (edited.audienceStrict ? 0 : 1));
        }
        REQUIRE(context->pending() == 2);
        // Each arm is kept once however often the strictness flips.
        REQUIRE(ContextTestAccess::recorded_arms(*context, "exp_sb") == 2);
    }
    SECTION("a new period records an arm the previous period already recorded") {
        // Periods 1 and 3 both draw 1: the record is per period, so period 3 exposes it again.
        ClockScope clock(ANCHOR + HOUR + 5);
        REQUIRE(EXPECTED_2_ARMS[1] == 1);
        REQUIRE(EXPECTED_2_ARMS[3] == 1);
        auto context = create(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 1);
        context->refresh(data_of({strict}));
        TestClock::now += 1;
        REQUIRE(context->treatment("exp_sb") == 0);
        TestClock::now = ANCHOR + 3 * HOUR + 5;
        context->refresh(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(context->pending() == 3);
    }
    SECTION("alternating strictness before the anchor records full-on and the mismatch once each") {
        ClockScope clock(ANCHOR - 10);
        auto full_on_strict = strict;
        auto full_on_lenient = lenient;
        full_on_strict.fullOnVariant = full_on_lenient.fullOnVariant = 1;
        auto context = create(data_of({full_on_strict}));
        REQUIRE(context->treatment("exp_sb") == 0);
        for (const auto& edited : {full_on_lenient, full_on_strict, full_on_lenient}) {
            context->refresh(data_of({edited}));
            TestClock::now += 1;
            REQUIRE(context->treatment("exp_sb") == (edited.audienceStrict ? 0 : 1));
        }
        REQUIRE(context->pending() == 2);
    }
    SECTION("before the anchor: a recorded mismatch stays recorded through a silent lenient slot") {
        ClockScope clock(ANCHOR - 10);
        auto context = create(data_of({strict}));
        REQUIRE(context->treatment("exp_sb") == 0);
        for (const auto& edited : {lenient, strict, lenient, strict}) {
            context->refresh(data_of({edited}));
            TestClock::now += 1;
            REQUIRE(context->treatment("exp_sb") == 0);
        }
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR - 10, STRICT_MISMATCH)}));
    }
}

TEST_CASE("Switchback: a same-arm strictness refresh picks a shared key's winner under the new definition",
          "[switchback][context][audience][refresh][variables]") {
    // A mismatched switchback on a traffic miss serves control (sb.arm 0) when lenient and gives
    // way when strict, to a full-on unit experiment (sb.arm 11). The arm is 0 either way.
    ClockScope clock(ANCHOR + HOUR + 5);
    auto lenient = switchback(2, HOUR);
    lenient.audience = STRICT_GOLD_AUDIENCE;
    lenient.trafficSplit = {1.0, 0.0};
    auto strict = lenient;
    strict.audienceStrict = true;
    auto unit = as_unit(switchback(2, "exp_unit", 2, HOUR));
    unit.variants = {{"A", R"({"sb.arm":10})"}, {"B", R"({"sb.arm":11})"}};
    unit.fullOnVariant = 1;
    SECTION("lenient to strict") {
        auto context = create(data_of({lenient, unit}));
        REQUIRE(context->variable_value("sb.arm", -1) == 0);
        context->refresh(data_of({strict, unit}));
        TestClock::now += 1;
        REQUIRE(context->peek_variable_value("sb.arm", -1) == 11);
        REQUIRE(context->variable_value("sb.arm", -1) == 11);
        REQUIRE(context->treatment("exp_sb") == 0);
        // The switchback's control was recorded already; only the new winner is exposed.
        REQUIRE(context->pending() == 2);
        REQUIRE(published(*context)[1]["name"] == "exp_unit");
    }
    SECTION("strict to lenient") {
        auto context = create(data_of({strict, unit}));
        REQUIRE(context->variable_value("sb.arm", -1) == 11);
        context->refresh(data_of({lenient, unit}));
        TestClock::now += 1;
        REQUIRE(context->peek_variable_value("sb.arm", -1) == 0);
        REQUIRE(context->variable_value("sb.arm", -1) == 0);
        REQUIRE(context->treatment("exp_sb") == 0);
        // The switchback lost the first walk and was never exposed; now it wins and is recorded.
        REQUIRE(context->pending() == 2);
        REQUIRE(published(*context)[1]["name"] == "exp_sb");
    }
    SECTION("an exposed control is not recorded again in either direction") {
        auto context = create(data_of({strict, unit}));
        REQUIRE(context->treatment("exp_sb") == 0);
        for (const auto& edited : {lenient, strict, lenient}) {
            context->refresh(data_of({edited, unit}));
            TestClock::now += 1;
            REQUIRE(context->treatment("exp_sb") == 0);
        }
        REQUIRE(context->pending() == 1);
    }
}

TEST_CASE("Switchback: a lenient-to-strict refresh does not re-expose a mismatch already serving control",
          "[switchback][context][audience][refresh]") {
    auto lenient = switchback(2, HOUR);
    lenient.audience = STRICT_GOLD_AUDIENCE;
    auto strict = lenient;
    strict.audienceStrict = true;
    SECTION("period 0 draws control") {
        ClockScope clock(ANCHOR + 5);
        REQUIRE(EXPECTED_2_ARMS[0] == 0);
        auto context = create(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 0);
        for (const auto& edited : {strict, lenient, strict}) {
            context->refresh(data_of({edited}));
            TestClock::now += 1;
            REQUIRE(context->treatment("exp_sb") == 0);
        }
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR + 5,
                                                                   {true, true, false, false, false, true})}));
    }
    SECTION("a custom assignment of control") {
        ClockScope clock(ANCHOR + HOUR + 5);
        REQUIRE(EXPECTED_2_ARMS[1] == 1);
        auto context = create(data_of({lenient}));
        context->set_custom_assignment("exp_sb", 0);
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({strict}));
        TestClock::now += 1;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 1);
    }
    SECTION("a lenient arm that strict would hide re-resolves") {
        ClockScope clock(ANCHOR + HOUR + 5);
        auto context = create(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 1);
        context->refresh(data_of({strict}));
        TestClock::now += 1;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 2);
    }
}

TEST_CASE("Switchback: a strict-to-lenient refresh exposes nothing again while the arm stays the same",
          "[switchback][context][audience][refresh]") {
    auto lenient = switchback(2, HOUR);
    lenient.audience = STRICT_GOLD_AUDIENCE;
    auto strict = lenient;
    strict.audienceStrict = true;
    SECTION("traffic miss: lenient also serves control") {
        ClockScope clock(ANCHOR + HOUR + 5);
        lenient.trafficSplit = strict.trafficSplit = {1.0, 0.0};
        auto context = create(data_of({strict}));
        REQUIRE(context->treatment("exp_sb") == 0);
        for (const auto& edited : {lenient, strict, lenient}) {
            context->refresh(data_of({edited}));
            TestClock::now += 1;
            REQUIRE(context->treatment("exp_sb") == 0);
        }
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR + HOUR + 5, STRICT_MISMATCH)}));
    }
    SECTION("traffic miss with a custom assignment: traffic is decided first") {
        // A custom assignment applies only to a unit in traffic, so lenient serves control too.
        ClockScope clock(ANCHOR + HOUR + 5);
        lenient.trafficSplit = strict.trafficSplit = {1.0, 0.0};
        auto context = create(data_of({strict}));
        context->set_custom_assignment("exp_sb", 1);
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({lenient}));
        TestClock::now += 1;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 1);
    }
    SECTION("before the anchor: lenient serves silent control") {
        ClockScope clock(ANCHOR - 10);
        auto context = create(data_of({strict}));
        // A custom assignment would win a period's draw, but before the anchor nothing is drawn.
        context->set_custom_assignment("exp_sb", 1);
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({lenient}));
        TestClock::now = ANCHOR - 5;
        REQUIRE(context->treatment("exp_sb") == 0);
        // Re-resolved under the lenient definition: a silent control, recorded once already.
        const auto resolved = ContextTestAccess::switchback(*context, "exp_sb");
        REQUIRE(resolved.has_value());
        REQUIRE(resolved->silent);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR - 10, STRICT_MISMATCH)}));
    }
    SECTION("full-on control: lenient is still arm 0 only when full-on is 0") {
        ClockScope clock(ANCHOR + 5);
        REQUIRE(EXPECTED_2_ARMS[0] == 0);
        auto context = create(data_of({strict}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({lenient}));
        TestClock::now += 1;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 1);
    }
    SECTION("a custom assignment of control is the lenient arm, not the draw") {
        // Period 1 draws 1, but the custom assignment gives 0: dropping strictness keeps the slot.
        ClockScope clock(ANCHOR + HOUR + 5);
        REQUIRE(EXPECTED_2_ARMS[1] == 1);
        auto context = create(data_of({strict}));
        context->set_custom_assignment("exp_sb", 0);
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({lenient}));
        TestClock::now += 2;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 1);
    }
    SECTION("full-on is the lenient arm even before the anchor") {
        ClockScope clock(ANCHOR - 10);
        strict.fullOnVariant = lenient.fullOnVariant = 1;
        auto context = create(data_of({strict}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({lenient}));
        TestClock::now += 2;
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(context->pending() == 2);
    }
    SECTION("a lenient arm that differs re-resolves") {
        ClockScope clock(ANCHOR + HOUR + 5);
        REQUIRE(EXPECTED_2_ARMS[1] == 1);
        auto context = create(data_of({strict}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({lenient}));
        TestClock::now += 2;
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(context->pending() == 2);
    }
}

TEST_CASE("Switchback: a refresh that changes or removes a strict audience re-resolves the cached slot",
          "[switchback][context][audience][refresh]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    // Period 1 draws 1, so a control 0 can only be the strict mismatch.
    REQUIRE(EXPECTED_2_ARMS[1] == 1);
    auto strict = switchback(2, HOUR);
    strict.audience = STRICT_GOLD_AUDIENCE;
    strict.audienceStrict = true;
    auto edited = strict;
    SECTION("removed") { edited.audience = nullptr; }
    SECTION("changed to one the unit matches") {
        edited.audience = R"({"filter":[{"eq":[{"var":"store_key"},{"value":"store-42"}]}]})";
    }
    auto context = create(data_of({strict}));
    REQUIRE(context->treatment("exp_sb") == 0);
    // No attribute changes between the reads: only the audience edit can re-resolve the slot.
    context->refresh(data_of({edited}));
    TestClock::now = ANCHOR + HOUR + 7;
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR + HOUR + 5, STRICT_MISMATCH),
                                               store_exposure(1, "exp_sb", 1, ANCHOR + HOUR + 7)}));
}

TEST_CASE("Switchback: an audience edit that leaves the unit's result unchanged exposes nothing again",
          "[switchback][context][audience][refresh]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    const char* matches_store = R"({"filter":[{"eq":[{"var":"store_key"},{"value":"store-42"}]}]})";
    const char* matches_store_spaced = R"({"filter": [{"eq": [{"var": "store_key"}, {"value": "store-42"}]}]})";
    const char* misses_gold = STRICT_GOLD_AUDIENCE;
    const char* misses_silver = R"({"filter":[{"eq":[{"var":"tier"},{"value":"silver"}]}]})";
    auto base = switchback(2, HOUR);
    std::vector<ExperimentData> edits;
    int expected = EXPECTED_2_ARMS[1];
    Flags flags;
    SECTION("rule-won slot, strict audience edited") {
        base.assignmentRules = ASSIGN_VARIANT_1;
        base.audienceStrict = true;
        base.audience = misses_gold;
        auto edited = base;
        edited.audience = misses_silver;
        edits = {edited};
        expected = 1;
        flags = RULE;
    }
    SECTION("matched unit, lenient audience edited") {
        base.audience = matches_store;
        auto edited = base;
        edited.audience = R"({"filter":[{"eq":[{"var":"store_key"},{"value":"store-42"}]},{"value":true}]})";
        edits = {edited};
    }
    SECTION("matched unit, strict audience reformatted") {
        base.audienceStrict = true;
        base.audience = matches_store;
        auto edited = base;
        edited.audience = matches_store_spaced;
        edits = {edited};
    }
    SECTION("mismatched unit, lenient audience alternating over four refreshes") {
        base.audience = misses_gold;
        auto silver = base;
        silver.audience = misses_silver;
        edits = {silver, base, silver, base};
        flags.audience_mismatch = true;
    }
    auto context = create(data_of({base}));
    REQUIRE(context->treatment("exp_sb") == expected);
    for (const auto& edited : edits) {
        context->refresh(data_of({edited}));
        TestClock::now += 1;
        REQUIRE(context->treatment("exp_sb") == expected);
        REQUIRE(ContextTestAccess::slot_audience(*context, "exp_sb") ==
                (flags.rule_override ? std::string() : edited.audience.get<std::string>()));
    }
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", expected, ANCHOR + HOUR + 5, flags)}));
}

TEST_CASE("Switchback: an unparseable strict audience is no mismatch", "[switchback][context][audience]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    auto experiment = switchback(2, HOUR);
    experiment.audience = "{not json";
    experiment.audienceStrict = true;
    auto context = create(data_of({experiment}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", EXPECTED_2_ARMS[1], ANCHOR + HOUR + 5)}));
}

TEST_CASE("Switchback: an identical audience after a refresh keeps the cached slot", "[switchback][context][audience][refresh]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    auto strict = switchback(2, HOUR);
    strict.audience = STRICT_GOLD_AUDIENCE;
    strict.audienceStrict = true;
    auto context = create(data_of({strict}));
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(ContextTestAccess::audience_checked_this_load(*context, "exp_sb"));
    context->refresh(data_of({strict}));
    REQUIRE_FALSE(ContextTestAccess::audience_checked_this_load(*context, "exp_sb"));
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(ContextTestAccess::audience_checked_this_load(*context, "exp_sb"));
    REQUIRE(context->pending() == 1);
}

TEST_CASE("Switchback: a strictness-only refresh keeps a slot whose arm it cannot change", "[switchback][context][audience][refresh]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    auto base = switchback(2, HOUR);
    base.audience = STRICT_GOLD_AUDIENCE;
    int expected = EXPECTED_2_ARMS[1];
    Flags flags;
    SECTION("rule winner") {
        base.assignmentRules = ASSIGN_VARIANT_1;
        expected = 1;
        flags = RULE;
    }
    SECTION("matched unit") {
        base.audience = R"({"filter":[{"eq":[{"var":"store_key"},{"value":"store-42"}]}]})";
    }
    auto flipped = base;
    flipped.audienceStrict = !base.audienceStrict;
    auto context = create(data_of({base}));
    REQUIRE(context->treatment("exp_sb") == expected);
    for (const auto& edited : {flipped, base, flipped}) {
        context->refresh(data_of({edited}));
        TestClock::now += 1;
        REQUIRE(context->treatment("exp_sb") == expected);
    }
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", expected, ANCHOR + HOUR + 5, flags)}));
}

TEST_CASE("Switchback: a strict audience mismatch exposure serializes exactly", "[switchback][context][audience]") {
    ClockScope clock;
    auto experiment = switchback(2, HOUR);
    experiment.audience = STRICT_GOLD_AUDIENCE;
    experiment.audienceStrict = true;
    auto context = create(data_of({experiment}));
    // Period 1 draws 1, so the 0 below is the strict mismatch's control, not a draw of arm 0.
    REQUIRE(EXPECTED_2_ARMS[1] == 1);
    TestClock::now = ANCHOR + HOUR + 5;
    context->treatment("exp_sb");
    TestClock::now = ANCHOR + HOUR + 9;
    const json event = context->publish();
    REQUIRE(event.dump() ==
            json::parse(std::string(R"({"attributes":[{"name":"store_key","setAt":)") + std::to_string(ANCHOR) +
                        R"(,"value":"store-42"}],"exposures":[{"assigned":false,"audienceMismatch":true,"custom":false,)"
                        R"("eligible":true,"exposedAt":)" + std::to_string(ANCHOR + HOUR + 5) +
                        R"(,"fullOn":false,"id":1,"name":"exp_sb","overridden":false,"ruleOverride":false,"unit":"store_id",)"
                        R"("variant":0}],"goals":[],"hashed":true,"publishedAt":)" + std::to_string(ANCHOR + HOUR + 9) +
                        R"(,"units":[{"type":"store_id","uid":"pAE3a1i5Drs5mKRNq56adA"}]})").dump());
}

TEST_CASE("Switchback: a strict audience mismatch on a missing or unreadable cluster map records nothing",
          "[switchback][context][audience]") {
    ClockScope clock;
    for (const ordered_json& map : {ordered_json(), clusters({{UNIT_TYPE, "'geo"}})}) {
        INFO(map.dump());
        auto experiment = switchback(2, HOUR);
        experiment.audience = STRICT_GOLD_AUDIENCE;
        experiment.audienceStrict = true;
        experiment.switchbackClusters = map;
        TestClock::now = ANCHOR + HOUR + 3;
        auto context = create(data_of({experiment}));
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 0);
    }
}

TEST_CASE("Switchback: a strict-mismatched switchback gives way on a shared variable key", "[switchback][context][variables]") {
    ClockScope clock;
    auto sb = switchback(2, HOUR);
    sb.audience = STRICT_GOLD_AUDIENCE;
    sb.audienceStrict = true;
    auto unit = as_unit(switchback(2, "exp_unit", 2, HOUR));
    unit.variants = {{"A", R"({"sb.arm":10})"}, {"B", R"({"sb.arm":11})"}};
    unit.fullOnVariant = 1;
    TestClock::now = ANCHOR + HOUR + 3;
    auto context = create(data_of({sb, unit}));
    REQUIRE(context->variable_keys() ==
            std::map<std::string, std::vector<std::string>>{{"sb.arm", {"exp_sb", "exp_unit"}}});
    REQUIRE(context->peek_variable_value("sb.arm", -1) == 11);
    REQUIRE(context->pending() == 0);
    REQUIRE(context->variable_value("sb.arm", -1) == 11);
    REQUIRE(published(*context) ==
            json::array({store_exposure(2, "exp_unit", 1, ANCHOR + HOUR + 3, {true, true, false, true})}));
}

TEST_CASE("Switchback: a unit winner after a switchback candidate is stamped when queued",
          "[switchback][context][variables][exposure]") {
    ClockScope clock;
    auto sb = switchback(2, HOUR);
    sb.audience = STRICT_GOLD_AUDIENCE;
    sb.audienceStrict = true;
    auto unit = as_unit(switchback(2, "exp_unit", 2, HOUR));
    unit.variants = {{"A", R"({"sb.arm":10})"}, {"B", R"({"sb.arm":11})"}};
    unit.fullOnVariant = 1;
    TestClock::now = ANCHOR + HOUR + 1;
    auto context = create(data_of({sb, unit}));
    // The walk reads the clock once for the switchback; the unit winner is stamped at enqueue.
    TestClock::now = ANCHOR + HOUR + 3;
    TestClock::next_read = ANCHOR + HOUR + 2;
    REQUIRE(context->variable_value("sb.arm", -1) == 11);
    REQUIRE(published(*context) ==
            json::array({store_exposure(2, "exp_unit", 1, ANCHOR + HOUR + 3, {true, true, false, true})}));
}

TEST_CASE("Switchback: a strict-mismatched switchback alone on a variable key returns the default",
          "[switchback][context][variables]") {
    ClockScope clock;
    auto sb = switchback(2, HOUR);
    sb.audience = STRICT_GOLD_AUDIENCE;
    sb.audienceStrict = true;
    TestClock::now = ANCHOR + HOUR + 3;
    auto context = create(data_of({sb}));
    REQUIRE(context->peek_variable_value("sb.arm", -1) == -1);
    REQUIRE(context->variable_value("sb.arm", -1) == -1);
    REQUIRE(context->pending() == 0);
}

namespace {

// The SWITCHBACK.md "Exposure flags" table: assigned, eligible, overridden, fullOn, custom,
// audienceMismatch, ruleOverride, and the variant served at ANCHOR + 2h + 3 (period 2, whose
// 3-arm draw is 1).
struct ParityBranch {
    const char* name;
    Flags flags;
    int variant;
    std::function<void(ExperimentData&)> configure_experiment;
    std::function<void(Context&)> configure_context;
};

void strict(ExperimentData& e) {
    e.audience = STRICT_GOLD_AUDIENCE;
    e.audienceStrict = true;
}

std::vector<ParityBranch> parity_branches() {
    const auto none = [](ExperimentData&) {};
    const auto no_context = [](Context&) {};
    const auto override2 = [](Context& c) { c.set_override("exp_parity", 2); };
    const int draw = EXPECTED_3_ARMS[2];
    return {
        {"override", OVERRIDDEN, 2, none, override2},
        {"override over strict mismatch", OVERRIDDEN, 2, strict, override2},
        {"rule", RULE, 2, [](ExperimentData& e) { e.assignmentRules = ASSIGN_VARIANT_2; }, no_context},
        {"rule over strict mismatch", RULE, 2,
         [](ExperimentData& e) { strict(e); e.assignmentRules = ASSIGN_VARIANT_2; }, no_context},
        {"strict mismatch", STRICT_MISMATCH, 0, strict, no_context},
        {"strict mismatch over full-on", STRICT_MISMATCH, 0, [](ExperimentData& e) { strict(e); e.fullOnVariant = 2; },
         no_context},
        {"strict mismatch over traffic miss", STRICT_MISMATCH, 0,
         [](ExperimentData& e) { strict(e); e.trafficSplit = {1.0, 0.0}; }, no_context},
        {"non-strict mismatch", {true, true, false, false, false, true, false}, draw,
         [](ExperimentData& e) { e.audience = STRICT_GOLD_AUDIENCE; }, no_context},
        {"full-on", {true, true, false, true}, 2, [](ExperimentData& e) { e.fullOnVariant = 2; }, no_context},
        {"traffic miss", {true, false}, 0, [](ExperimentData& e) { e.trafficSplit = {1.0, 0.0}; }, no_context},
        {"custom", {true, true, false, false, true}, 2, none,
         [](Context& c) { c.set_custom_assignment("exp_parity", 2); }},
        {"draw", {}, draw, none, no_context},
    };
}

}

TEST_CASE("Switchback: exposure flags match a unit experiment for every branch", "[switchback][context][exposure]") {
    ClockScope clock(ANCHOR + 2 * HOUR + 3);
    REQUIRE(EXPECTED_3_ARMS[2] == 1);
    for (const auto& branch : parity_branches()) {
        INFO(branch.name);
        std::vector<Exposure> exposures;
        for (bool is_switchback : {false, true}) {
            auto experiment = switchback(1, "exp_parity", 3, HOUR);
            if (!is_switchback) experiment = as_unit(experiment);
            branch.configure_experiment(experiment);
            auto context = create(data_of({experiment}));
            branch.configure_context(*context);
            context->treatment("exp_parity");
            const auto event = context->publish();
            REQUIRE(event.exposures.size() == 1);
            exposures.push_back(event.exposures[0]);
        }
        const auto& unit = exposures[0];
        const auto& sb = exposures[1];
        auto flags = [](const Exposure& e) {
            return std::vector<bool>{e.assigned, e.eligible, e.overridden, e.fullOn, e.custom, e.audienceMismatch,
                                     e.ruleOverride};
        };
        const auto& f = branch.flags;
        const std::vector<bool> expected = {f.assigned, f.eligible, f.overridden, f.full_on, f.custom,
                                            f.audience_mismatch, f.rule_override};
        REQUIRE(flags(unit) == expected);
        REQUIRE(flags(sb) == expected);
        REQUIRE(sb.variant == branch.variant);
        if (std::string(branch.name) != "draw" && std::string(branch.name) != "non-strict mismatch") {
            REQUIRE(unit.variant == branch.variant);
        }
        REQUIRE(unit.id == sb.id);
        REQUIRE(unit.name == sb.name);
        REQUIRE(unit.unit == sb.unit);
        REQUIRE(unit.exposedAt == sb.exposedAt);
    }
}

TEST_CASE("Switchback: a traffic miss on an eligible cluster publishes an ineligible exposure", "[switchback][context][traffic]") {
    ClockScope clock;
    auto miss = switchback(1, "exp_miss", 2, HOUR);
    miss.trafficSplit = {1.0, 0.0};
    auto cluster = switchback(2, "exp_cluster_ineligible", 2, HOUR);
    cluster.trafficSplit = {1.0, 0.0};
    cluster.switchbackClusterValues = std::vector<std::string>{"other-store"};
    auto context = create(data_of({miss, cluster}));
    TestClock::now = ANCHOR + 2 * HOUR + 3;
    REQUIRE(context->treatment("exp_miss") == 0);
    REQUIRE(context->treatment("exp_cluster_ineligible") == 0);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_miss", 0, ANCHOR + 2 * HOUR + 3, {true, false})}));
}

TEST_CASE("Switchback: custom fields and unit lookups work", "[switchback][context]") {
    ClockScope clock;
    auto context = create(data_of({switchback(2, HOUR)}));
    REQUIRE(context->get_unit(UNIT_TYPE) == json(UID));
    REQUIRE(context->custom_field_keys().empty());
    REQUIRE(context->custom_field_value("exp_sb", "missing").is_null());
}

TEST_CASE("Switchback: each experiment keeps at most two periods", "[switchback][context][cache]") {
    ClockScope clock;
    auto context = create(data_of({switchback(2, HOUR)}));
    for (int i = 0; i < 50; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        context->treatment("exp_sb");
    }
    REQUIRE(ContextTestAccess::switchback_slots(*context) == 2);
    REQUIRE(context->pending() == 50);
}

TEST_CASE("Switchback: unitType is never used for switchback assignment", "[switchback][context]") {
    ClockScope clock;
    auto experiment = switchback(2, HOUR);
    experiment.unitType = "user_id";
    auto context = create(data_of({experiment}), units({{UNIT_TYPE, UID}, {"user_id", "u1"}}));
    for (int i = 0; i < 3; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[static_cast<size_t>(i)]);
    }
    const auto exposures = context->publish().exposures;
    REQUIRE(exposures.size() == 3);
    for (const auto& e : exposures) REQUIRE(e.unit == UNIT_TYPE);
}

TEST_CASE("Switchback: the publish payload has no new fields", "[switchback][context][exposure]") {
    ClockScope clock;
    auto context = create(data_of({switchback(2, HOUR)}));
    TestClock::now = ANCHOR + 5;
    context->treatment("exp_sb");
    TestClock::now = ANCHOR + HOUR + 7;
    context->treatment("exp_sb");
    TestClock::now = ANCHOR + HOUR + 9;
    REQUIRE(EXPECTED_2_ARMS[0] != EXPECTED_2_ARMS[1]);
    const json event = context->publish();
    // The cluster attribute is published timestamped, as before: the Collector re-resolves the
    // cluster at exposedAt from it.
    REQUIRE(event == json{{"hashed", true},
                          {"units", {{{"type", "store_id"}, {"uid", UID_HASH}}}},
                          {"publishedAt", ANCHOR + HOUR + 9},
                          {"exposures", {store_exposure(1, "exp_sb", EXPECTED_2_ARMS[0], ANCHOR + 5),
                                         store_exposure(1, "exp_sb", EXPECTED_2_ARMS[1], ANCHOR + HOUR + 7)}},
                          {"goals", json::array()},
                          {"attributes", {{{"name", CLUSTER_PATH}, {"value", CLUSTER_KEY}, {"setAt", ANCHOR}}}}});
}

TEST_CASE("Switchback: periods published across flushes stay one per period", "[switchback][context][exposure]") {
    ClockScope clock;
    auto context = create(data_of({switchback(2, HOUR)}));
    std::vector<int> variants;
    context->treatment("exp_sb");
    for (const auto& e : context->publish().exposures) variants.push_back(e.variant);
    TestClock::now = ANCHOR + 1;
    context->treatment("exp_sb");
    REQUIRE(context->pending() == 0);
    TestClock::now = ANCHOR + HOUR;
    context->treatment("exp_sb");
    for (const auto& e : context->publish().exposures) variants.push_back(e.variant);
    REQUIRE(variants == std::vector<int>{EXPECTED_2_ARMS[0], EXPECTED_2_ARMS[1]});
}

TEST_CASE("Switchback: an exposure is stamped with the reading that chose its period", "[switchback][context][exposure]") {
    ClockScope clock;
    SECTION("treatment") {
        auto context = create(data_of({switchback(2, HOUR)}));
        TestClock::now = ANCHOR + HOUR;
        TestClock::next_read = ANCHOR + HOUR - 1;
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", EXPECTED_2_ARMS[0], ANCHOR + HOUR - 1)}));
    }
    SECTION("variable value, with a holdout that never fires") {
        auto covered = switchback(2, HOUR);
        covered.holdoutIds = {11};
        auto context = create(data_of({covered}, {holdout({0.0, 1.0})}));
        TestClock::now = ANCHOR + HOUR;
        TestClock::next_read = ANCHOR + HOUR - 1;
        REQUIRE(context->variable_value("sb.arm", -1) == EXPECTED_2_ARMS[0]);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", EXPECTED_2_ARMS[0], ANCHOR + HOUR - 1)}));
    }
    SECTION("variable value, after a unit candidate queued its holdout's exposure") {
        // The walk reads the clock at the first (losing) switchback; the unit candidate then
        // queues its holdout's exposure at a later reading, and the winning switchback is still
        // stamped with the walk's.
        auto first = switchback(1, "exp_sb_first", 2, HOUR);
        first.audience = STRICT_GOLD_AUDIENCE;
        first.audienceStrict = true;
        auto unit = as_unit(switchback(2, "exp_unit", 2, HOUR));
        unit.audience = STRICT_GOLD_AUDIENCE;
        unit.audienceStrict = true;
        unit.holdoutIds = {11};
        auto context = create(data_of({first, unit, switchback(3, "exp_sb", 2, HOUR)}, {holdout({0.0, 1.0})}));
        TestClock::now = ANCHOR + HOUR;
        TestClock::next_read = ANCHOR + HOUR - 1;
        const int arm = context->variable_value("sb.arm", -1).get<int>();
        const auto exposures = published(*context);
        REQUIRE(exposures.size() == 2);
        REQUIRE(exposures[0]["exposedAt"] == ANCHOR + HOUR);
        REQUIRE(exposures[1] == store_exposure(3, "exp_sb", arm, ANCHOR + HOUR - 1));
    }
    SECTION("after a peek, the exposing call's reading") {
        auto context = create(data_of({switchback(2, HOUR)}));
        TestClock::now = ANCHOR + 10;
        REQUIRE(context->peek("exp_sb") == EXPECTED_2_ARMS[0]);
        TestClock::now = ANCHOR + 20 * 60000;
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", EXPECTED_2_ARMS[0], ANCHOR + 20 * 60000)}));
    }
    SECTION("a unit experiment keeps stamping at enqueue time") {
        // A unit experiment reads no clock to resolve, so its one reading is the enqueue's: the
        // switchback's reading in the same call is not reused for it.
        auto unit = switchback(2, "exp_unit", 2, HOUR);
        unit.randomizationType = "unit";
        auto context = create(data_of({switchback(2, HOUR), unit}));
        TestClock::now = ANCHOR + HOUR;
        TestClock::next_read = ANCHOR + HOUR - 1;
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        const int variant = context->treatment("exp_unit");
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", EXPECTED_2_ARMS[0], ANCHOR + HOUR - 1),
                                                   store_exposure(2, "exp_unit", variant, ANCHOR + HOUR)}));
    }
}

TEST_CASE("Switchback: a refresh to a lower period index exposes once", "[switchback][context][cache]") {
    ClockScope clock;
    SECTION("restarted grid") {
        auto context = create(data_of({switchback(2, HOUR)}));
        TestClock::now = ANCHOR + 99 * HOUR;
        context->treatment("exp_sb");
        TestClock::now = ANCHOR + 100 * HOUR;
        context->treatment("exp_sb");
        REQUIRE(context->pending() == 2);
        auto restarted = switchback(2, HOUR);
        restarted.switchbackStartAt = ANCHOR + 100 * HOUR;
        context->refresh(data_of({restarted}));
        for (int i = 0; i < 3; ++i) REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->pending() == 3);
    }
    SECTION("longer period") {
        auto context = create(data_of({switchback(2, HOUR)}));
        TestClock::now = ANCHOR + 100 * HOUR;
        context->treatment("exp_sb");
        TestClock::now = ANCHOR + 101 * HOUR;
        context->treatment("exp_sb");
        context->refresh(data_of({switchback(2, 200 * HOUR)}));
        context->treatment("exp_sb");
        context->treatment("exp_sb");
        REQUIRE(context->pending() == 3);
    }
}

TEST_CASE("Switchback: a clock rewind re-exposes an evicted period at most once", "[switchback][context][cache]") {
    ClockScope clock;
    auto context = create(data_of({switchback(2, HOUR)}));
    for (int i = 0; i < 3; ++i) {
        TestClock::now = ANCHOR + i * HOUR;
        context->treatment("exp_sb");
    }
    REQUIRE(context->pending() == 3);
    TestClock::now = ANCHOR;
    for (int i = 0; i < 3; ++i) REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 4);
    // Retained {0, 2}: period 2 is still deduplicated, period 1 was evicted.
    TestClock::now = ANCHOR + 2 * HOUR;
    context->treatment("exp_sb");
    REQUIRE(context->pending() == 4);
    TestClock::now = ANCHOR + HOUR;
    for (int i = 0; i < 3; ++i) REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    REQUIRE(context->pending() == 5);
    const auto exposures = published(*context);
    REQUIRE(exposures[3] == store_exposure(1, "exp_sb", EXPECTED_2_ARMS[0], ANCHOR));
    REQUIRE(exposures[4] == store_exposure(1, "exp_sb", EXPECTED_2_ARMS[1], ANCHOR + HOUR));
}

TEST_CASE("Switchback: the slot before the anchor does not count against period retention",
          "[switchback][context][cache]") {
    SECTION("periods 0 and 1 are both kept") {
        ClockScope clock(ANCHOR - 10);
        auto context = create(data_of({switchback(2, HOUR)}));
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 0);
        TestClock::now = ANCHOR + 5;
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        TestClock::now = ANCHOR + HOUR + 5;
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
        REQUIRE(context->pending() == 2);
        REQUIRE(ContextTestAccess::switchback_slots(*context) == 3);
        TestClock::now = ANCHOR + 6;
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->pending() == 2);
    }
    SECTION("the pre-anchor slot itself is kept") {
        // A strict mismatch before the anchor is recorded, so evicting its slot would record it
        // again on a rewind.
        ClockScope clock(ANCHOR - 10);
        auto strict = switchback(2, HOUR);
        strict.audience = STRICT_GOLD_AUDIENCE;
        strict.audienceStrict = true;
        auto context = create(data_of({strict}));
        // The third period evicts period 0, never the slot before the anchor.
        for (const int64_t at : {ANCHOR - 10, ANCHOR + 5, ANCHOR + HOUR + 5, ANCHOR + 2 * HOUR + 5, ANCHOR - 5}) {
            TestClock::now = at;
            REQUIRE(context->treatment("exp_sb") == 0);
        }
        REQUIRE(context->pending() == 4);
        REQUIRE(ContextTestAccess::switchback_slots(*context) == 3);
    }
}

TEST_CASE("Switchback: an override is re-resolved when the grid changes", "[switchback][context][refresh]") {
    ClockScope clock;
    auto original = switchback(3, HOUR);
    original.holdoutIds = {11};
    auto context = create(data_of({original}, {holdout({0.0, 1.0})}));
    context->set_override("exp_sb", 2);
    TestClock::now = ANCHOR + 10;
    REQUIRE(context->treatment("exp_sb") == 2);
    REQUIRE(context->variable_value("sb.arm", -1) == 2);
    REQUIRE(context->pending() == 1);

    // Same index 0 under the new period length; variant 2 now carries another value.
    auto regridded = switchback(3, 2 * HOUR);
    regridded.holdoutIds = {11};
    regridded.variants[2] = {"C", R"({"sb.arm":22})"};
    context->refresh(data_of({regridded}, {holdout({0.0, 1.0})}));
    REQUIRE(context->treatment("exp_sb") == 2);
    REQUIRE(context->variable_value("sb.arm", -1) == 22);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 2, ANCHOR + 10, OVERRIDDEN),
                                               store_exposure(1, "exp_sb", 2, ANCHOR + 10, OVERRIDDEN)}));
}

TEST_CASE("Switchback: a new id or iteration re-exposes an exposed override", "[switchback][context][refresh]") {
    // An exposed override slot is kept without the per-slot id/iteration check, so only the epoch
    // identity can start it over.
    ClockScope clock(ANCHOR + 5);
    auto original = switchback(2, HOUR);
    auto edited = original;
    SECTION("iteration") { edited.iteration = 2; }
    SECTION("id") { edited.id = 7; }
    auto context = create(data_of({original}));
    context->set_override("exp_sb", 1);
    REQUIRE(context->treatment("exp_sb") == 1);
    context->refresh(data_of({edited}));
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(context->pending() == 2);
}

TEST_CASE("Switchback: every identity transition is a new epoch", "[switchback][context][refresh]") {
    ClockScope clock(ANCHOR + 10);
    SECTION("switchback, unit, identical switchback") {
        auto context = create(data_of({switchback(2, HOUR)}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        auto to_unit = switchback(2, HOUR);
        to_unit.randomizationType = "unit";
        context->refresh(data_of({to_unit}));
        context->treatment("exp_sb");
        REQUIRE(context->pending() == 2);
        context->refresh(data_of({switchback(2, HOUR)}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->pending() == 3);
    }
    SECTION("removed and restored") {
        auto context = create(data_of({switchback(2, HOUR)}));
        context->treatment("exp_sb");
        context->refresh(data_of({}));
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 2);
        context->refresh(data_of({switchback(2, HOUR)}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->pending() == 3);
    }
    SECTION("transitions without an intervening lookup") {
        auto context = create(data_of({switchback(2, HOUR)}));
        context->treatment("exp_sb");
        auto to_unit = switchback(2, HOUR);
        to_unit.randomizationType = "unit";
        context->refresh(data_of({to_unit}));
        context->refresh(data_of({switchback(2, HOUR)}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->pending() == 2);

        context->refresh(data_of({}));
        context->refresh(data_of({switchback(2, HOUR)}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->pending() == 3);

        auto regridded = switchback(2, HOUR);
        regridded.switchbackDesignType = "other";
        context->refresh(data_of({regridded}));
        context->refresh(data_of({switchback(2, HOUR)}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->pending() == 4);

        context->refresh(data_of({switchback(2, HOUR)}));
        context->treatment("exp_sb");
        REQUIRE(context->pending() == 4);
    }
}

TEST_CASE("Switchback: the slot before the anchor is dropped when the grid changes", "[switchback][context][refresh]") {
    ClockScope clock;
    auto grid_a = switchback(2, HOUR);
    grid_a.switchbackStartAt = ANCHOR + 10 * HOUR;
    auto context = create(data_of({grid_a}));
    TestClock::now = ANCHOR + 10;
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(context->pending() == 0);
    context->refresh(data_of({switchback(2, HOUR)}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    REQUIRE(context->pending() == 1);
    context->refresh(data_of({grid_a}));
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(context->variable_value("sb.arm", -1) == 0);
    REQUIRE(context->pending() == 1);
}

TEST_CASE("Switchback: a legacy switchback's unitType change is identity", "[switchback][context][legacy]") {
    ClockScope clock(ANCHOR + 10);
    auto legacy = switchback(2, HOUR);
    legacy.switchbackClusters = nullptr;
    auto context = create(data_of({legacy}), units({{UNIT_TYPE, UID}, {"user_id", "u1"}}));
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(context->variable_value("sb.arm", -1) == 0);
    const auto first = ContextTestAccess::switchback(*context, "exp_sb");
    REQUIRE(first.has_value());
    REQUIRE(first->unit_type == UNIT_TYPE);

    auto other = legacy;
    other.unitType = "other";
    context->refresh(data_of({other}));
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(context->variable_value("sb.arm", -1) == -1);

    auto user = legacy;
    user.unitType = "user_id";
    context->refresh(data_of({user}));
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(context->variable_value("sb.arm", -1) == 0);
    const auto resolution = ContextTestAccess::switchback(*context, "exp_sb");
    REQUIRE(resolution.has_value());
    REQUIRE(resolution->unit_type == "user_id");
    REQUIRE_FALSE(resolution->eligible);
    REQUIRE(resolution->silent);
    REQUIRE(context->pending() == 0);
}

TEST_CASE("Switchback: rules are not re-evaluated for an ineligible or absent slot", "[switchback][context][rules]") {
    ClockScope clock(ANCHOR + 10);
    auto ineligible = switchback(1, "exp_ineligible", 2, HOUR);
    ineligible.assignmentRules = ASSIGN_VARIANT_1;
    ineligible.switchbackClusterValues = std::vector<std::string>{"other-store"};
    auto absent = switchback(2, "exp_absent", 2, HOUR);
    absent.assignmentRules = ASSIGN_VARIANT_1;
    absent.switchbackClusters = clusters({{"device_id", CLUSTER_PATH}});
    auto context = create(data_of({ineligible, absent}));
    REQUIRE(context->treatment("exp_ineligible") == 0);
    REQUIRE(context->treatment("exp_absent") == 0);

    context->set_attribute("x", 1);
    const char* changed = R"({"rules":[{"type":"assign","environments":[],"variant":1,"name":"changed"}]})";
    ineligible.assignmentRules = changed;
    absent.assignmentRules = changed;
    context->refresh(data_of({ineligible, absent}));
    REQUIRE(context->treatment("exp_ineligible") == 0);
    REQUIRE(context->treatment("exp_absent") == 0);
    REQUIRE(context->pending() == 0);
}

TEST_CASE("Switchback: an in-period rule refresh keeps the variant and exposes once", "[switchback][context][rules]") {
    ClockScope clock;
    auto experiment = switchback(2, HOUR);
    experiment.assignmentRules = ASSIGN_VARIANT_1;
    auto context = create(data_of({experiment}));
    TestClock::now = ANCHOR + 5;
    REQUIRE(context->treatment("exp_sb") == 1);
    context->set_attribute("tier", "x");
    experiment.assignmentRules = R"({"rules":[{"type":"assign","environments":[],"variant":1,)"
                                 R"("conditions":{"and":[{"eq":[{"var":"tier"},{"value":"x"}]}]}}]})";
    context->refresh(data_of({experiment}));
    TestClock::now = ANCHOR + 6;
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 1, ANCHOR + 5, RULE)}));
}

TEST_CASE("Switchback: a traffic miss before the anchor is silent", "[switchback][context][traffic]") {
    ClockScope clock(ANCHOR - 1);
    auto experiment = switchback(2, HOUR);
    experiment.trafficSplit = {1.0, 0.0};
    auto context = create(data_of({experiment}));
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(context->pending() == 0);
    // From the anchor the same miss is recorded, as eligible=false.
    TestClock::now = ANCHOR;
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR, {true, false})}));
}

TEST_CASE("Switchback: an override without a serving unit on a legacy switchback uses the declared unitType",
          "[switchback][context][legacy]") {
    ClockScope clock(ANCHOR + 5);
    auto missing = switchback(1, "exp_missing_map", 2, HOUR);
    missing.unitType = "user_id";
    missing.switchbackClusters = nullptr;
    auto unreadable = switchback(2, "exp_unreadable_map", 2, HOUR);
    unreadable.unitType = "user_id";
    unreadable.switchbackClusters = clusters({{UNIT_TYPE, "'unterminated"}});
    auto context = create(data_of({missing, unreadable}));
    context->set_override("exp_missing_map", 1);
    context->set_override("exp_unreadable_map", 1);
    REQUIRE(context->treatment("exp_missing_map") == 1);
    REQUIRE(context->treatment("exp_unreadable_map") == 1);
    REQUIRE(published(*context) == json::array({exposure(1, "exp_missing_map", "user_id", 1, ANCHOR + 5, OVERRIDDEN),
                                               exposure(2, "exp_unreadable_map", "user_id", 1, ANCHOR + 5, OVERRIDDEN)}));
}

TEST_CASE("Switchback: rule-won and traffic-miss exposures serialize exactly", "[switchback][context][exposure]") {
    ClockScope clock(ANCHOR + 5);
    auto rule = switchback(1, "exp_rule", 2, HOUR);
    rule.assignmentRules = ASSIGN_VARIANT_1;
    auto miss = switchback(2, "exp_miss", 2, HOUR);
    miss.trafficSplit = {1.0, 0.0};
    TestClock::now = ANCHOR;
    auto context = create(data_of({rule, miss}));
    TestClock::now = ANCHOR + 5;
    context->treatment("exp_rule");
    context->treatment("exp_miss");
    TestClock::now = ANCHOR + 9;
    const json event = context->publish();
    REQUIRE(event["exposures"] == json::array({store_exposure(1, "exp_rule", 1, ANCHOR + 5, RULE),
                                              store_exposure(2, "exp_miss", 0, ANCHOR + 5, {true, false})}));
}

// The C++ counterpart of java-sdk's refresh-from-audience and concurrent-resolution tests: an
// event logger that refreshes, sets attributes or reads again from inside the exposure callback.
TEST_CASE("Switchback: an event logger that re-enters the context settles on one exposure", "[switchback][context][reentrancy]") {
    ClockScope clock(ANCHOR + HOUR + 10);
    auto logger = std::make_shared<ExposureLog>();
    auto experiment = switchback(2, HOUR);
    experiment.switchbackClusters = clusters({{UNIT_TYPE, "city"}});
    int calls = 0;
    logger->on_exposure = [&](Context& context) {
        if (calls++ > 0) return;
        context.set_attribute("city", "Faro");
        context.refresh(data_of({experiment}));
        REQUIRE(context.treatment("exp_sb") == 1);
        auto regridded = experiment;
        regridded.switchbackDesignType = "other";
        context.refresh(data_of({regridded}));
    };
    auto context = create(data_of({experiment}), units({{UNIT_TYPE, UID}}), logger);
    context->set_attribute("city", "Lisboa");
    REQUIRE(assign_switchback("Lisboa", 1, SEED, 2) == 1);
    REQUIRE(context->treatment("exp_sb") == 1);
    // The regridded epoch reads the cluster again: Faro now.
    REQUIRE(context->variable_value("sb.arm", -1) == assign_switchback("Faro", 1, SEED, 2));
    REQUIRE(context->pending() == 2);
}

TEST_CASE("Switchback: a payload without switchbacks creates no switchback state", "[switchback][context][cost]") {
    ClockScope clock;
    auto context = create(data_of({as_unit(switchback(2, HOUR))}));
    context->treatment("exp_sb");
    context->variable_value("sb.arm", -1);
    context->refresh(data_of({as_unit(switchback(2, HOUR))}));
    REQUIRE_FALSE(ContextTestAccess::has_switchback_state(*context));
    // A unit experiment carrying every switchback field but randomizationType "unit" is inert too.
    auto carrying = switchback(2, HOUR);
    carrying.randomizationType = "unit";
    context->refresh(data_of({carrying}));
    REQUIRE_FALSE(ContextTestAccess::has_switchback_state(*context));
}

TEST_CASE("Switchback: an unchanged switchback without a start keeps its slot over a refresh", "[switchback][context][refresh]") {
    ClockScope clock(ANCHOR + 10);
    auto pending = switchback(2, HOUR);
    pending.switchbackStartAt.reset();
    auto context = create(data_of({pending}));
    // An override is the one thing such a slot records.
    context->set_override("exp_sb", 1);
    REQUIRE(context->treatment("exp_sb") == 1);
    context->refresh(data_of({pending}));
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(context->pending() == 1);
}

TEST_CASE("Switchback: each analysis-only field alone keeps the epoch", "[switchback][context][refresh]") {
    ClockScope clock(ANCHOR + 10);
    auto context = create(data_of({switchback(2, HOUR)}));
    context->treatment("exp_sb");
    for (int field = 0; field < 4; ++field) {
        auto edited = switchback(2, HOUR);
        if (field == 0) edited.switchbackCarryoverDurationMs = 900000;
        if (field == 1) edited.switchbackBurnInDurationMs = 600000;
        if (field == 2) edited.switchbackBurnOutDurationMs = 300000;
        if (field == 3) edited.switchbackEstimand = "other";
        context->refresh(data_of({edited}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(context->pending() == 1);
    }
}

TEST_CASE("Switchback: a traffic miss beats a custom assignment", "[switchback][context][precedence]") {
    ClockScope clock(ANCHOR + 5);
    auto experiment = switchback(2, HOUR);
    experiment.trafficSplit = {1.0, 0.0};
    auto context = create(data_of({experiment}));
    context->set_custom_assignment("exp_sb", 1);
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR + 5, {true, false})}));
}

TEST_CASE("Switchback: a rule that starts matching mid-period applies in that period", "[switchback][context][rules]") {
    ClockScope clock(ANCHOR + 5);
    auto experiment = switchback(2, HOUR);
    experiment.assignmentRules = R"({"rules":[{"type":"assign","environments":[],"variant":1,)"
                                 R"("conditions":{"and":[{"eq":[{"var":"tier"},{"value":"gold"}]}]}}]})";
    auto context = create(data_of({experiment}));
    REQUIRE(context->treatment("exp_sb") == 0);
    context->set_attribute("tier", "gold");
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR + 5),
                                               store_exposure(1, "exp_sb", 1, ANCHOR + 5, RULE)}));
}

TEST_CASE("Switchback: a custom assignment set mid-period applies in that period", "[switchback][context][precedence]") {
    ClockScope clock(ANCHOR + 5);
    auto context = create(data_of({switchback(2, HOUR)}));
    REQUIRE(context->treatment("exp_sb") == 0);
    context->set_custom_assignment("exp_sb", 1);
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(context->pending() == 2);
}

TEST_CASE("Switchback: an exposed override without a linked unit survives set_unit", "[switchback][context]") {
    ClockScope clock(ANCHOR + 5);
    auto context = create(data_of({switchback(2, HOUR)}), units({{"user_id", "u1"}}));
    context->set_override("exp_sb", 1);
    REQUIRE(context->treatment("exp_sb") == 1);
    context->set_unit(UNIT_TYPE, UID);
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(context->pending() == 1);
}

TEST_CASE("Switchback: changing the override re-resolves the cached slot", "[switchback][context][override]") {
    ClockScope clock(ANCHOR + 5);
    auto context = create(data_of({switchback(3, HOUR)}));
    context->set_override("exp_sb", 1);
    REQUIRE(context->treatment("exp_sb") == 1);
    context->set_override("exp_sb", 2);
    REQUIRE(context->peek("exp_sb") == 2);
    REQUIRE(context->treatment("exp_sb") == 2);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 1, ANCHOR + 5, OVERRIDDEN),
                                               store_exposure(1, "exp_sb", 2, ANCHOR + 5, OVERRIDDEN)}));
}

TEST_CASE("Switchback: an override is recorded under the serving unit, not the first linked type",
          "[switchback][context][override]") {
    ClockScope clock(ANCHOR + 5);
    auto experiment = switchback(2, HOUR);
    // user_id is linked first but not set, so store_id serves.
    experiment.switchbackClusters = clusters({{"user_id", "ucity"}, {UNIT_TYPE, CLUSTER_PATH}});
    SECTION("with the serving unit set") {
        auto context = create(data_of({experiment}));
        context->set_override("exp_sb", 1);
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 1, ANCHOR + 5, OVERRIDDEN)}));
    }
    SECTION("an unexposed override read before any linked unit is resolved again once one is set") {
        auto context = create(data_of({experiment}), ContextConfig{});
        context->set_override("exp_sb", 1);
        REQUIRE(context->peek("exp_sb") == 1);
        context->set_unit(UNIT_TYPE, UID);
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 1, ANCHOR + 5, OVERRIDDEN)}));
    }
}

TEST_CASE("Switchback: a variable read resolves every switchback candidate at one clock reading",
          "[switchback][context][exposure]") {
    // The cluster attribute is set before the earlier reading, so both readings see it.
    ClockScope clock(ANCHOR + 5);
    // The lower id has no linked unit set, so it is visited first and gives way to exp_sb.
    auto unlinked = switchback(0, "exp_unlinked", 2, HOUR);
    unlinked.switchbackClusters = clusters({{"user_id", "ucity"}});
    auto context = create(data_of({unlinked, switchback(2, HOUR)}));
    TestClock::now = ANCHOR + HOUR;
    // Only the call's first read sees the last millisecond of period 0.
    TestClock::next_read = ANCHOR + HOUR - 1;
    REQUIRE(context->variable_value("sb.arm", -1) == EXPECTED_2_ARMS[0]);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", EXPECTED_2_ARMS[0], ANCHOR + HOUR - 1)}));
}

TEST_CASE("Switchback: a full-on refresh in the same period applies", "[switchback][context][refresh]") {
    ClockScope clock(ANCHOR + 5);
    auto context = create(data_of({switchback(2, HOUR)}));
    REQUIRE(context->treatment("exp_sb") == 0);
    auto full_on = switchback(2, HOUR);
    full_on.fullOnVariant = 1;
    context->refresh(data_of({full_on}));
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(context->pending() == 2);
}

TEST_CASE("Switchback: unit, switchback, unit again re-resolves every time", "[switchback][context][refresh]") {
    ClockScope clock(ANCHOR + 5);
    auto unit = switchback(2, HOUR);
    unit.randomizationType = "unit";
    auto context = create(data_of({unit}));
    context->treatment("exp_sb");
    context->refresh(data_of({switchback(2, HOUR)}));
    context->treatment("exp_sb");
    REQUIRE(ContextTestAccess::switchback_slots(*context) == 1);
    context->refresh(data_of({unit}));
    REQUIRE(ContextTestAccess::switchback_slots(*context) == 0);
    context->treatment("exp_sb");
    REQUIRE(context->pending() == 3);
}

TEST_CASE("Switchback: an integer allow-list entry admits the integer cluster", "[switchback][context][values]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    auto payload = json(switchback(2, HOUR));
    payload["switchbackClusterValues"] = json::array({42});
    auto experiment = payload.get<ExperimentData>();
    experiment.switchbackClusters = clusters({{UNIT_TYPE, "n"}});
    REQUIRE(experiment.switchbackClusterValues == std::vector<std::string>{"42"});
    auto context = create(data_of({experiment}));
    context->set_attribute("n", 42);
    REQUIRE(context->treatment("exp_sb") == assign_switchback("42", 1, SEED, 2));
    REQUIRE(context->pending() == 1);
}

TEST_CASE("Switchback: a logger that refreshes in a first switchback mid-call does not free the call's assignment",
          "[switchback][context][reentrancy]") {
    ClockScope clock(ANCHOR + 5);
    auto unit = as_unit(switchback(2, HOUR));
    // Full-on 1 for the unit experiment, so the outer result cannot be the nested switchback's arm.
    unit.fullOnVariant = 1;
    auto logger = std::make_shared<ExposureLog>();
    bool refreshed = false;
    logger->on_exposure = [&](Context& context) {
        if (refreshed) return;
        refreshed = true;
        context.refresh(data_of({switchback(2, HOUR)}));
        REQUIRE(context.treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    };
    SECTION("treatment") {
        auto context = create(data_of({unit}), units({{UNIT_TYPE, UID}}), logger);
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(context->pending() == 2);
    }
    SECTION("variable_value") {
        auto context = create(data_of({unit}), units({{UNIT_TYPE, UID}}), logger);
        REQUIRE(context->variable_value("sb.arm", -1) == 1);
        REQUIRE(context->pending() == 2);
    }
}

TEST_CASE("Switchback: a slot a logger drops mid-call is parked until the call returns", "[switchback][context][reentrancy]") {
    ClockScope clock(ANCHOR + 5);
    auto unit = as_unit(switchback(2, HOUR));
    auto logger = std::make_shared<ExposureLog>();
    size_t parked_during_call = 0;
    bool refreshed = false;
    logger->on_exposure = [&](Context& context) {
        if (refreshed) return;
        refreshed = true;
        context.refresh(data_of({unit}));
        parked_during_call = ContextTestAccess::retired_slots(context);
    };
    SECTION("treatment") {
        auto context = create(data_of({switchback(2, HOUR)}), units({{UNIT_TYPE, UID}}), logger);
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
        REQUIRE(parked_during_call == 1);
        REQUIRE(ContextTestAccess::retired_slots(*context) == 0);
    }
    SECTION("variable_value") {
        auto context = create(data_of({switchback(2, HOUR)}), units({{UNIT_TYPE, UID}}), logger);
        REQUIRE(context->variable_value("sb.arm", -1) == EXPECTED_2_ARMS[0]);
        REQUIRE(parked_during_call == 1);
        REQUIRE(ContextTestAccess::retired_slots(*context) == 0);
    }
}

TEST_CASE("Switchback: a slot dropped outside any call is freed at once", "[switchback][context][reentrancy]") {
    ClockScope clock(ANCHOR + 5);
    auto context = create(data_of({switchback(2, HOUR)}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[0]);
    context->refresh(data_of({as_unit(switchback(2, HOUR))}));
    REQUIRE(ContextTestAccess::switchback_slots(*context) == 0);
    REQUIRE(ContextTestAccess::retired_slots(*context) == 0);
}

TEST_CASE("Switchback: an assigned winner whose arm omits a shared key returns the default", "[switchback][context][variables]") {
    ClockScope clock(ANCHOR);
    auto sb = switchback(2, HOUR);
    sb.variants[0].config = "{}";
    auto later = as_unit(switchback(2, "later", 2, HOUR));
    later.fullOnVariant = 1;
    auto context = create(data_of({sb, later}));
    REQUIRE(context->peek_variable_value("sb.arm", -1) == -1);
    REQUIRE(context->pending() == 0);
    REQUIRE(context->variable_value("sb.arm", -1) == -1);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 0, ANCHOR)}));
}

TEST_CASE("Switchback: a split rule revalidates over the serving unit, not unitType", "[switchback][context][rules]") {
    ClockScope clock(ANCHOR + 5);
    for (int u = 0; u < 16; ++u) {
        auto experiment = switchback(2, HOUR);
        experiment.unitType = "user_id";
        experiment.assignmentRules = R"({"rules":[{"type":"split","environments":[],"percentages":"50/50"}]})";
        const std::string store = "store-" + std::to_string(u);
        auto context = create(data_of({experiment}), units({{UNIT_TYPE, store}, {"user_id", "user-" + std::to_string(u)}}));
        const int variant = context->treatment("exp_sb");
        context->set_attribute("unrelated", u);
        REQUIRE(context->treatment("exp_sb") == variant);
        REQUIRE(context->pending() == 1);
    }
}

TEST_CASE("Switchback: a unit assignment a logger drops mid-exposure is parked until the call returns",
          "[switchback][context][reentrancy]") {
    ClockScope clock(ANCHOR + 5);
    auto unit = as_unit(switchback(2, HOUR));
    auto logger = std::make_shared<ExposureLog>();
    size_t parked_during_call = 0;
    bool refreshed = false;
    logger->on_exposure = [&](Context& context) {
        if (refreshed) return;
        refreshed = true;
        context.refresh(data_of({switchback(2, HOUR)}));
        parked_during_call = ContextTestAccess::retired_assignments(context);
    };
    auto context = create(data_of({switchback(1, "other", 2, HOUR), unit}), units({{UNIT_TYPE, UID}}), logger);
    const int variant = context->treatment("exp_sb");
    REQUIRE((variant == 0 || variant == 1));
    REQUIRE(parked_during_call == 1);
    REQUIRE(ContextTestAccess::retired_assignments(*context) == 0);
}

TEST_CASE("Switchback: a malformed allow-list entry admits nothing", "[switchback][context][values]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    auto payload = json(switchback(2, HOUR));
    payload["switchbackClusterValues"] = json::array({true});
    auto experiment = payload.get<ExperimentData>();
    experiment.switchbackClusters = clusters({{UNIT_TYPE, CLUSTER_PATH}});
    REQUIRE(EXPECTED_2_ARMS[1] == 1);
    auto context = create(data_of({experiment}));
    REQUIRE(context->treatment("exp_sb") == 0);
    REQUIRE(context->pending() == 0);
}

TEST_CASE("Switchback: a refresh error logger sees the switchback, not a unit experiment", "[switchback][context][reentrancy]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    auto full_on = switchback(1, "sb", 2, HOUR);
    full_on.unitType = "u";
    full_on.fullOnVariant = 1;
    auto broken = as_unit(switchback(2, "broken", 2, HOUR));
    broken.variants[0].config = "{";
    struct ErrorLogger : ContextEventLogger {
        int reads = 0;
        void handle_event(Context& context, const std::string& type, const json&) override {
            if (type == "error" && reads++ == 0) context.treatment("sb");
        }
    };
    auto logger = std::make_shared<ErrorLogger>();
    auto context = create(data_of({}), units({{UNIT_TYPE, UID}, {"u", "x"}}), logger);
    context->refresh(data_of({full_on, broken}));
    REQUIRE(logger->reads == 1);
    REQUIRE(context->treatment("sb") == 1);
    REQUIRE(published(*context) == json::array({store_exposure(1, "sb", 1, ANCHOR + HOUR + 5, {true, true, false, true})}));
}

TEST_CASE("Switchback: an overridden winner without a config slot keeps a shared key", "[switchback][context][variables]") {
    ClockScope clock(ANCHOR + 5);
    auto sb = switchback(2, HOUR);
    auto later = as_unit(switchback(2, "later", 2, HOUR));
    later.variants = {{"A", R"({"sb.arm":10})"}, {"B", R"({"sb.arm":11})"}};
    later.fullOnVariant = 1;
    auto context = create(data_of({sb, later}));
    context->set_override("exp_sb", 9);
    REQUIRE(context->peek_variable_value("sb.arm", -1) == -1);
    REQUIRE(context->pending() == 0);
    REQUIRE(context->variable_value("sb.arm", -1) == -1);
    REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 9, ANCHOR + 5, OVERRIDDEN)}));
}

TEST_CASE("Switchback: a cached read after a same-rules refresh stamps the rules memo", "[switchback][context][cost]") {
    ClockScope clock(ANCHOR + 5);
    auto experiment = switchback(2, HOUR);
    experiment.assignmentRules = ASSIGN_VARIANT_1;
    auto context = create(data_of({experiment}));
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(ContextTestAccess::rules_checked_this_load(*context, "exp_sb"));
    context->refresh(data_of({experiment}));
    REQUIRE_FALSE(ContextTestAccess::rules_checked_this_load(*context, "exp_sb"));
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(ContextTestAccess::rules_checked_this_load(*context, "exp_sb"));
    REQUIRE(context->pending() == 1);
}

// The observer runs only inside operator new, so it sees whether the returned JSON value is
// copied under a call guard, without adding bookkeeping on production cached reads.
extern void (*allocation_observer)();
namespace {
Context* observed_context = nullptr;
int maximum_copy_depth = 0;
void observe_copy_depth() {
    maximum_copy_depth = std::max(maximum_copy_depth, ContextTestAccess::call_depth(*observed_context));
}
struct ObserveCopies {
    explicit ObserveCopies(Context& context) {
        observed_context = &context;
        maximum_copy_depth = 0;
        allocation_observer = &observe_copy_depth;
    }
    ~ObserveCopies() { allocation_observer = nullptr; observed_context = nullptr; }
};
}

TEST_CASE("Switchback: cached variable reads copy their value outside the call guard", "[switchback][context][cost]") {
    ClockScope clock(ANCHOR + 5);
    auto unit = as_unit(switchback(2, HOUR));
    unit.fullOnVariant = 1;
    const std::string text(256, 'x');
    unit.variants[1].config = json({{"sb.arm", text}}).dump();
    for (bool loaded_switchback : {false, true}) {
        INFO(loaded_switchback);
        std::vector<ExperimentData> experiments{unit};
        if (loaded_switchback) experiments.push_back(switchback(2, "other_sb", 2, HOUR));
        auto context = create(data_of(experiments));
        REQUIRE(context->variable_value("sb.arm", -1) == text);
        json result;
        {
            ObserveCopies observe(*context);
            for (int i = 0; i < 3; ++i) result = context->variable_value("sb.arm", -1);
        }
        REQUIRE(result == text);
        REQUIRE(maximum_copy_depth == 0);
    }
}

TEST_CASE("Switchback: the first unit exposure guards assignments when its logger loads the first switchback",
          "[switchback][context][reentrancy]") {
    ClockScope clock(ANCHOR + 5);
    auto unit = as_unit(switchback(2, HOUR));
    unit.fullOnVariant = 1;
    auto logger = std::make_shared<ExposureLog>();
    size_t parked = 0;
    logger->on_exposure = [&](Context& context) {
        context.refresh(data_of({switchback(2, HOUR)}));
        parked = ContextTestAccess::retired_assignments(context);
    };
    auto context = create(data_of({unit}), units({{UNIT_TYPE, UID}}), logger);
    REQUIRE_FALSE(ContextTestAccess::has_switchback_state(*context));
    REQUIRE(context->treatment("exp_sb") == 1);
    REQUIRE(parked == 1);
    REQUIRE(ContextTestAccess::retired_assignments(*context) == 0);
}

TEST_CASE("Switchback: the released Assignment positional initializer still binds holdouts", "[switchback][compat]") {
    auto pins = std::make_shared<const std::vector<HoldoutPin>>();
    Assignment assignment{1, 2, 0, "store_id", 1, true, true, false, false, false, false,
                          false, false, "", 0, false, {0, 1}, {}, false, 0, false, pins};
    REQUIRE(assignment.holdouts == pins);
}

namespace {
std::atomic<long> audience_allocations{0};
void count_audience_allocation() { ++audience_allocations; }
}

TEST_CASE("Switchback: an unchanged audience after a refresh is not evaluated again", "[switchback][context][audience][cost]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    // A long audience, so evaluating it costs allocations a plain cached read never makes.
    std::string filter = R"({"filter":[)";
    for (int i = 0; i < 32; ++i) filter += std::string(i ? "," : "") + R"({"eq":[{"var":"tier"},{"value":"gold"}]})";
    filter += "]}";
    auto experiment = switchback(2, HOUR);
    experiment.audience = filter;
    auto context = create(data_of({experiment}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    const auto read_allocations = [&] {
        audience_allocations = 0;
        allocation_observer = &count_audience_allocation;
        const int variant = context->treatment("exp_sb");
        allocation_observer = nullptr;
        REQUIRE(variant == EXPECTED_2_ARMS[1]);
        return audience_allocations.load();
    };
    context->refresh(data_of({experiment}));
    const long identical = read_allocations();
    // The same refresh with an edited, equivalent audience must evaluate it to see the result is
    // unchanged; the identical one only compares, so it costs less.
    auto reformatted = experiment;
    reformatted.audience = filter + " ";
    context->refresh(data_of({reformatted}));
    const long edited = read_allocations();
    INFO("identical " << identical << " edited " << edited);
    // Comparing an unchanged audience copies and parses nothing (a plain cached read allocates
    // once); evaluating one parses the filter.
    REQUIRE(identical <= 1);
    REQUIRE(identical * 4 < edited);
    // After an attribute write too, the edit's evaluation is reused: the filter is parsed once.
    context->set_attribute("other", 1);
    auto spaced_again = experiment;
    spaced_again.audience = filter + "  ";
    context->refresh(data_of({spaced_again}));
    const long edited_after_write = read_allocations();
    INFO("edited after a write " << edited_after_write);
    REQUIRE(edited_after_write < 2 * edited - identical);
    REQUIRE(context->pending() == 1);
}

TEST_CASE("Switchback: an audienceStrict-only refresh does not evaluate a matched unit's audience again",
          "[switchback][context][audience][cost]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    std::string filter = R"({"filter":[)";
    for (int i = 0; i < 32; ++i) filter += std::string(i ? "," : "") + R"({"eq":[{"var":"tier"},{"value":"gold"}]})";
    filter += "]}";
    auto lenient = switchback(2, HOUR);
    lenient.audience = filter;
    auto strict = lenient;
    strict.audienceStrict = true;
    auto context = create(data_of({lenient}));
    context->set_attribute("tier", "gold");
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    const auto read_allocations = [&] {
        audience_allocations = 0;
        allocation_observer = &count_audience_allocation;
        const int variant = context->treatment("exp_sb");
        allocation_observer = nullptr;
        REQUIRE(variant == EXPECTED_2_ARMS[1]);
        return audience_allocations.load();
    };
    // A matched unit's arm does not depend on strictness: the slot is kept, not re-resolved.
    context->refresh(data_of({strict}));
    REQUIRE(read_allocations() <= 1);
    context->refresh(data_of({lenient}));
    REQUIRE(read_allocations() <= 1);
    REQUIRE(context->pending() == 1);
}

TEST_CASE("Switchback: an attribute write does not rebuild an ineligible slot that carries a rule",
          "[switchback][context][rules][cost]") {
    // Rules are never consulted for an ineligible cluster, so a later write cannot make the slot
    // stale: a cached read costs the same with a matching rule as without one.
    ClockScope clock(ANCHOR + 5);
    const auto cached_read_allocations = [](const char* rules) {
        auto experiment = switchback(2, HOUR);
        experiment.assignmentRules = rules;
        experiment.switchbackClusterValues = std::vector<std::string>{"other-store"};
        auto context = create(data_of({experiment}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->set_attribute("other", 1);
        audience_allocations = 0;
        allocation_observer = &count_audience_allocation;
        const int variant = context->treatment("exp_sb");
        allocation_observer = nullptr;
        REQUIRE(variant == 0);
        REQUIRE(context->pending() == 0);
        return audience_allocations.load();
    };
    REQUIRE(cached_read_allocations(ASSIGN_VARIANT_1) == cached_read_allocations(""));
}

TEST_CASE("Switchback: a strictness-only re-resolution keeps the slot's cluster key",
          "[switchback][context][audience][refresh]") {
    // Period 1: a key whose draw differs from CLUSTER_KEY's, written mid-period (unsupported),
    // must not be read by the re-resolution the strictness change triggers.
    ClockScope clock(ANCHOR + HOUR + 5);
    std::string other;
    for (int i = 0; i < 100 && other.empty(); ++i) {
        const std::string key = "store-" + std::to_string(i);
        if (assign_switchback(key, 1, SEED, 2) != assign_switchback(CLUSTER_KEY, 1, SEED, 2)) other = key;
    }
    REQUIRE_FALSE(other.empty());
    auto lenient = switchback(2, HOUR);
    lenient.audience = STRICT_GOLD_AUDIENCE;
    auto strict = lenient;
    strict.audienceStrict = true;
    auto context = create(data_of({strict}));
    REQUIRE(context->treatment("exp_sb") == 0);
    context->set_attribute(CLUSTER_PATH, other);
    context->refresh(data_of({lenient}));
    TestClock::now += 1;
    REQUIRE(context->treatment("exp_sb") == assign_switchback(CLUSTER_KEY, 1, SEED, 2));
}

extern void (*sized_allocation_observer)(std::size_t);

namespace {
std::atomic<long> allocations_until_failure{0};
void fail_one_allocation() {
    if (allocations_until_failure > 0 && --allocations_until_failure == 0) throw std::bad_alloc();
}
// Only a slot map node is this large. Fails the nth slot node requested, or (nth 0) the first
// allocation of any size after the staged slot's node, where the cached slot is dropped.
int slot_nodes_until_failure = 0;
bool slot_node_allocated = false;
bool fault_injected = false;
void fail_slot_node_allocation(std::size_t size) {
    const bool slot_node = size >= sizeof(internal::SwitchbackSlot);
    const bool fail =
        slot_nodes_until_failure == 0 ? slot_node_allocated : slot_node && --slot_nodes_until_failure == 0;
    slot_node_allocated = slot_node_allocated || slot_node;
    if (fail) {
        sized_allocation_observer = nullptr;
        fault_injected = true;
        throw std::bad_alloc();
    }
}
}

TEST_CASE("Switchback: a strictness rebuild that runs out of memory keeps the period's recorded arms",
          "[switchback][context][audience][refresh]") {
    // Strict, lenient, strict before the anchor: the mismatch is recorded once. Each allocation of
    // the last rebuild up to its audience evaluation (which absorbs a failure) fails in turn, and
    // then the slot's node; the retry after the failure records nothing again.
    auto lenient = switchback(2, HOUR);
    lenient.audience = STRICT_GOLD_AUDIENCE;
    auto strict = lenient;
    strict.audienceStrict = true;
    bool failed = true;
    for (long nth = 1; failed && nth < 1000; ++nth) {
        ClockScope clock(ANCHOR - 10);
        auto context = create(data_of({strict}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({strict}));
        failed = false;
        allocations_until_failure = nth;
        allocation_observer = &fail_one_allocation;
        try {
            context->peek("exp_sb");
        } catch (const std::bad_alloc&) {
            failed = true;
        }
        allocation_observer = nullptr;
        allocations_until_failure = 0;
        INFO("allocation " << nth);
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 1);
    }
    REQUIRE_FALSE(failed);

    // The sweep targets the slot nodes the install can request on this toolchain; it is not
    // exhaustive, but at least one injected fault must reach the rebuild and be retried.
    int injected = 0;
    for (int nth : {1, 2, 3, 0}) {
        ClockScope clock(ANCHOR - 10);
        auto context = create(data_of({strict}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({lenient}));
        REQUIRE(context->treatment("exp_sb") == 0);
        context->refresh(data_of({strict}));
        slot_nodes_until_failure = nth;
        slot_node_allocated = false;
        fault_injected = false;
        sized_allocation_observer = &fail_slot_node_allocation;
        bool threw = false;
        try {
            context->peek("exp_sb");
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        sized_allocation_observer = nullptr;
        INFO("slot node " << nth);
        REQUIRE(slot_node_allocated);
        REQUIRE(threw == fault_injected);
        injected += fault_injected ? 1 : 0;
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->pending() == 1);
    }
    REQUIRE(injected > 0);
}

TEST_CASE("Switchback: traffic and split rules use the reference scale at a bucket boundary", "[switchback][context][traffic]") {
    // For UID, traffic seed (1, -1229392769) hashes to 0xCCCCCCCC: exactly 0.8 on java-sdk's and
    // the Collector's 1/0xffffffff scale (the second bucket of 80/20), 0.79999999981 on 1/2^32.
    ClockScope clock(ANCHOR + HOUR + 5);
    REQUIRE(EXPECTED_2_ARMS[1] == 1);
    SECTION("traffic") {
        auto experiment = switchback(2, HOUR);
        experiment.trafficSplit = {0.8, 0.2};
        experiment.trafficSeedHi = 1;
        experiment.trafficSeedLo = -1229392769;
        auto context = create(data_of({experiment}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", EXPECTED_2_ARMS[1], ANCHOR + HOUR + 5)}));
    }
    SECTION("split rule") {
        auto experiment = switchback(2, HOUR);
        experiment.seedHi = 1;
        experiment.seedLo = -1229392769;
        experiment.assignmentRules = R"({"rules":[{"type":"split","environments":[],"percentages":"80/20"}]})";
        auto context = create(data_of({experiment}));
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(published(*context) == json::array({store_exposure(1, "exp_sb", 1, ANCHOR + HOUR + 5, RULE)}));
    }
}

TEST_CASE("Switchback: an audience edit the matcher reads differently re-resolves even when JSON-equal",
          "[switchback][context][audience][refresh]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    REQUIRE(EXPECTED_2_ARMS[1] == 1);
    // -0.0 and 0.0 compare equal as JSON but the matcher compares "-0" and "0" with the string "0".
    auto strict = switchback(2, HOUR);
    strict.audience = json::parse(R"({"filter":[{"eq":[{"var":"tier"},{"value":-0.0}]}]})");
    strict.audienceStrict = true;
    auto edited = strict;
    edited.audience = json::parse(R"({"filter":[{"eq":[{"var":"tier"},{"value":0.0}]}]})");
    REQUIRE(strict.audience == edited.audience);
    auto context = create(data_of({strict}));
    context->set_attribute("tier", "0");
    TestClock::now += 1;
    const int before = context->treatment("exp_sb");
    auto fresh = create(data_of({edited}));
    fresh->set_attribute("tier", "0");
    const int expected = fresh->peek("exp_sb");
    REQUIRE(before != expected);
    context->refresh(data_of({edited}));
    REQUIRE(context->treatment("exp_sb") == expected);
}

TEST_CASE("Switchback: a unit experiment's split rule keeps the released scale at a bucket boundary",
          "[switchback][context][rules][compat]") {
    // The same boundary hash under 1.1.0's 1/2^32 scale stays in the first bucket of 80/20.
    ClockScope clock(ANCHOR + HOUR + 5);
    auto experiment = as_unit(switchback(2, HOUR));
    experiment.seedHi = 1;
    experiment.seedLo = -1229392769;
    experiment.assignmentRules = R"({"rules":[{"type":"split","environments":[],"percentages":"80/20"}]})";
    auto context = create(data_of({experiment}));
    REQUIRE(context->treatment("exp_sb") == 0);
}

TEST_CASE("Switchback: a rule or override winner never serializes the audience", "[switchback][context][audience]") {
    // A directly built model can carry an object audience nlohmann cannot dump (byte 0xff); a
    // winner that never consults the audience must not touch it.
    ClockScope clock(ANCHOR + HOUR + 5);
    const json unserializable = {{"filter", json::array({{{"eq", json::array({{{"var", "tier"}}, {{"value", std::string("\xff")}}})}}})}};
    auto valid = switchback(2, HOUR);
    valid.audience = STRICT_GOLD_AUDIENCE;
    auto broken = valid;
    broken.audience = unserializable;
    REQUIRE_THROWS(unserializable.dump());
    SECTION("rule winner, first read and after a refresh") {
        valid.assignmentRules = ASSIGN_VARIANT_1;
        broken.assignmentRules = ASSIGN_VARIANT_1;
        auto context = create(data_of({broken}));
        REQUIRE(context->treatment("exp_sb") == 1);
        auto refreshed = create(data_of({valid}));
        REQUIRE(refreshed->treatment("exp_sb") == 1);
        refreshed->refresh(data_of({broken}));
        REQUIRE(refreshed->treatment("exp_sb") == 1);
        REQUIRE(refreshed->pending() == 1);
    }
    SECTION("override") {
        auto context = create(data_of({broken}));
        context->set_override("exp_sb", 1);
        REQUIRE(context->treatment("exp_sb") == 1);
        context->refresh(data_of({broken}));
        REQUIRE(context->treatment("exp_sb") == 1);
        REQUIRE(context->pending() == 1);
    }
    SECTION("ineligible cluster, repeated reads and an attribute write") {
            auto context = std::make_unique<Context>(units({{UNIT_TYPE, UID}}), data_of({broken}));
        for (int i = 0; i < 3; ++i) REQUIRE(context->treatment("exp_sb") == 0);
        context->set_attribute("tier", "gold");
        REQUIRE(context->treatment("exp_sb") == 0);
        REQUIRE(context->peek("exp_sb") == 0);
        REQUIRE(context->pending() == 0);
    }
}

TEST_CASE("Switchback: a cached read after an attribute write evaluates only a consulted audience",
          "[switchback][context][audience][cost]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    std::string filter = R"({"filter":[)";
    for (int i = 0; i < 32; ++i) filter += std::string(i ? "," : "") + R"({"eq":[{"var":"tier"},{"value":"gold"}]})";
    filter += "]}";
    const auto read_after_write = [&](Context& context, int expected) {
        context.set_attribute("other", 1);
        audience_allocations = 0;
        allocation_observer = &count_audience_allocation;
        const int variant = context.treatment("exp_sb");
        allocation_observer = nullptr;
        REQUIRE(variant == expected);
        return audience_allocations.load();
    };
    auto consulted = switchback(2, HOUR);
    consulted.audience = filter;
    auto rule_won = consulted;
    rule_won.assignmentRules = ASSIGN_VARIANT_1;
    auto a = create(data_of({consulted}));
    REQUIRE(a->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    auto b = create(data_of({rule_won}));
    REQUIRE(b->treatment("exp_sb") == 1);
    const long evaluated = read_after_write(*a, EXPECTED_2_ARMS[1]);
    const long skipped = read_after_write(*b, 1);
    INFO("consulted " << evaluated << " rule-won " << skipped);
    REQUIRE(skipped * 4 < evaluated);
    // The consulted slot's evaluation is stamped, so a second read without a write skips it.
    audience_allocations = 0;
    allocation_observer = &count_audience_allocation;
    const int again = a->treatment("exp_sb");
    allocation_observer = nullptr;
    REQUIRE(again == EXPECTED_2_ARMS[1]);
    REQUIRE(audience_allocations.load() * 4 < evaluated);
}

TEST_CASE("Switchback: a refresh that changes an object audience serializes it once", "[switchback][context][audience][cost]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    const auto audience_object = [](const std::string& tier) {
        json filters = json::array();
        for (int i = 0; i < 64; ++i) filters.push_back({{"eq", json::array({{{"var", "tier"}}, {{"value", tier}}})}});
        return json{{"filter", filters}};
    };
    // Each read follows a refresh to a different audience given as an object or as its text, so
    // the two reads evaluate the same filter and differ only by the object's serialization.
    const auto read_after_refresh = [&](const json& audience) {
        auto experiment = switchback(2, HOUR);
        experiment.audience = audience_object("gold");
        auto context = create(data_of({experiment}));
        REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
        experiment.audience = audience;
        context->refresh(data_of({experiment}));
        audience_allocations = 0;
        allocation_observer = &count_audience_allocation;
        const int variant = context->treatment("exp_sb");
        allocation_observer = nullptr;
        // Checked outside the counted window: the reporter allocates for an assertion.
        REQUIRE(variant == EXPECTED_2_ARMS[1]);
        return audience_allocations.load();
    };
    // Longer than the stored text, so copying it into the slot (instead of moving) must allocate.
    const json edited = audience_object("silver-and-a-much-longer-tier-name");
    const long as_object = read_after_refresh(edited);
    const long as_string = read_after_refresh(edited.dump());
    const long unchanged_object = read_after_refresh(audience_object("gold"));
    const long unchanged_string = read_after_refresh(audience_object("gold").dump());
    audience_allocations = 0;
    allocation_observer = &count_audience_allocation;
    const std::string dumped = edited.dump();
    allocation_observer = nullptr;
    const long one_dump = audience_allocations.load();
    // A string audience's text is copied into a slot holding the shorter old text; an object's
    // serialized text is moved in instead.
    std::string slot_text = audience_object("gold").dump();
    audience_allocations = 0;
    allocation_observer = &count_audience_allocation;
    slot_text = dumped;
    allocation_observer = nullptr;
    const long one_copy = audience_allocations.load();
    INFO("edited: object " << as_object << " string " << as_string << "; unchanged: object " << unchanged_object
                           << " string " << unchanged_string << "; dump " << one_dump << " copy " << one_copy);
    REQUIRE(one_dump > 0);
    REQUIRE(one_copy > 0);
    REQUIRE(as_object - as_string == one_dump - one_copy);
    const auto attributes = json{{CLUSTER_PATH, CLUSTER_KEY}};
    AudienceMatcher matcher;
    const std::string edited_text = edited.dump();
    audience_allocations = 0;
    allocation_observer = &count_audience_allocation;
    const auto matched = matcher.evaluate(edited_text, attributes);
    allocation_observer = nullptr;
    const long one_evaluation = audience_allocations.load();
    INFO("evaluation " << one_evaluation);
    REQUIRE(matched.has_value());
    REQUIRE(as_string <= one_evaluation + one_copy);
    REQUIRE(unchanged_object - unchanged_string <= one_dump);
    REQUIRE(unchanged_string == 0);
}

TEST_CASE("Switchback: a unit experiment's object audience is evaluated", "[switchback][context][audience][compat]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    auto unit = as_unit(switchback(2, HOUR));
    unit.fullOnVariant = 1;
    unit.audience = json::parse(STRICT_GOLD_AUDIENCE);
    unit.audienceStrict = true;
    auto context = create(data_of({unit}));
    context->set_attribute("tier", "silver");
    REQUIRE(context->treatment("exp_sb") == 0);
    auto gold = create(data_of({unit}));
    gold->set_attribute("tier", "gold");
    REQUIRE(gold->treatment("exp_sb") == 1);
}

TEST_CASE("Switchback: a kept slot adopts an edited object audience", "[switchback][context][audience][refresh]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    auto experiment = switchback(2, HOUR);
    experiment.audience = json::parse(R"({"filter":[{"eq":[{"var":"store_key"},{"value":"store-42"}]}]})");
    auto context = create(data_of({experiment}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    auto edited = experiment;
    edited.audience = json::parse(R"({"filter":[{"eq":[{"var":"store_key"},{"value":"store-42"}]},{"value":true}]})");
    context->refresh(data_of({edited}));
    REQUIRE(context->treatment("exp_sb") == EXPECTED_2_ARMS[1]);
    REQUIRE(ContextTestAccess::slot_audience(*context, "exp_sb") == edited.audience.dump());
    REQUIRE(context->pending() == 1);
}

TEST_CASE("Switchback: an attribute write is checked against the edited object audience", "[switchback][context][audience]") {
    ClockScope clock(ANCHOR + HOUR + 5);
    REQUIRE(EXPECTED_2_ARMS[1] == 1);
    auto experiment = switchback(2, HOUR);
    experiment.audience = json::parse(R"({"filter":[{"eq":[{"var":"store_key"},{"value":"store-42"}]}]})");
    experiment.audienceStrict = true;
    auto context = create(data_of({experiment}));
    context->set_attribute("tier", "gold");
    REQUIRE(context->treatment("exp_sb") == 1);
    auto edited = experiment;
    edited.audience = json::parse(STRICT_GOLD_AUDIENCE);
    context->refresh(data_of({edited}));
    REQUIRE(context->treatment("exp_sb") == 1);
    context->set_attribute("tier", "silver");
    REQUIRE(context->treatment("exp_sb") == 0);
}

TEST_CASE("Switchback: reads of unit experiments make no switchback lookup", "[switchback][context][cost]") {
    ClockScope clock(ANCHOR + 5);
    auto unit = as_unit(switchback(2, "exp_unit", 2, HOUR));
    unit.variants = {{"A", R"({"unit.key":0})"}, {"B", R"({"unit.key":1})"}};
    auto context = create(data_of({switchback(2, HOUR), unit}));
    context->treatment("exp_sb");
    context->treatment("exp_unit");
    const auto before = ContextTestAccess::switchback_lookups(*context);
    for (int i = 0; i < 3; ++i) {
        context->treatment("exp_unit");
        context->peek("exp_unit");
        context->variable_value("unit.key", -1);
        context->peek_variable_value("unit.key", -1);
    }
    REQUIRE(ContextTestAccess::switchback_lookups(*context) == before);
    context->treatment("exp_sb");
    REQUIRE(ContextTestAccess::switchback_lookups(*context) > before);
}

TEST_CASE("Switchback: a unit experiment's split rule keeps the released scale next to a switchback",
          "[switchback][context][rules][compat]") {
    // The same boundary hash as the unit-scale test, with a switchback loaded in the same payload.
    ClockScope clock(ANCHOR + HOUR + 5);
    auto unit = as_unit(switchback(2, "exp_unit", 2, HOUR));
    unit.seedHi = 1;
    unit.seedLo = -1229392769;
    unit.assignmentRules = R"({"rules":[{"type":"split","environments":[],"percentages":"80/20"}]})";
    auto context = create(data_of({switchback(2, HOUR), unit}));
    REQUIRE(ContextTestAccess::has_switchback_state(*context));
    REQUIRE(context->treatment("exp_unit") == 0);
}
