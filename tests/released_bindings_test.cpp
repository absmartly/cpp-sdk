// Every released structured-binding position must alias the member it named in 1.1.0: a shim
// that compiles but maps a position to another member would silently misbind consumer code.
#include <catch2/catch_test_macros.hpp>
#include <absmartly/context.h>
#include <absmartly/models.h>

#include <utility>

TEST_CASE("Released structured bindings alias the members they named in 1.1.0", "[compat]") {
    SECTION("Assignment") {
        absmartly::Assignment a;
        auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18, b19, b20, b21] = a;
        const auto& [c0, c1, c2, c3, c4, c5, c6, c7, c8, c9, c10, c11, c12, c13, c14, c15, c16, c17, c18, c19, c20, c21] = std::as_const(a);
        REQUIRE(static_cast<const void*>(&b0) == static_cast<const void*>(&a.id));
        REQUIRE(static_cast<const void*>(&c0) == static_cast<const void*>(&a.id));
        REQUIRE(static_cast<const void*>(&b1) == static_cast<const void*>(&a.iteration));
        REQUIRE(static_cast<const void*>(&c1) == static_cast<const void*>(&a.iteration));
        REQUIRE(static_cast<const void*>(&b2) == static_cast<const void*>(&a.full_on_variant));
        REQUIRE(static_cast<const void*>(&c2) == static_cast<const void*>(&a.full_on_variant));
        REQUIRE(static_cast<const void*>(&b3) == static_cast<const void*>(&a.unit_type));
        REQUIRE(static_cast<const void*>(&c3) == static_cast<const void*>(&a.unit_type));
        REQUIRE(static_cast<const void*>(&b4) == static_cast<const void*>(&a.variant));
        REQUIRE(static_cast<const void*>(&c4) == static_cast<const void*>(&a.variant));
        REQUIRE(static_cast<const void*>(&b5) == static_cast<const void*>(&a.assigned));
        REQUIRE(static_cast<const void*>(&c5) == static_cast<const void*>(&a.assigned));
        REQUIRE(static_cast<const void*>(&b6) == static_cast<const void*>(&a.eligible));
        REQUIRE(static_cast<const void*>(&c6) == static_cast<const void*>(&a.eligible));
        REQUIRE(static_cast<const void*>(&b7) == static_cast<const void*>(&a.overridden));
        REQUIRE(static_cast<const void*>(&c7) == static_cast<const void*>(&a.overridden));
        REQUIRE(static_cast<const void*>(&b8) == static_cast<const void*>(&a.full_on));
        REQUIRE(static_cast<const void*>(&c8) == static_cast<const void*>(&a.full_on));
        REQUIRE(static_cast<const void*>(&b9) == static_cast<const void*>(&a.custom));
        REQUIRE(static_cast<const void*>(&c9) == static_cast<const void*>(&a.custom));
        REQUIRE(static_cast<const void*>(&b10) == static_cast<const void*>(&a.audience_mismatch));
        REQUIRE(static_cast<const void*>(&c10) == static_cast<const void*>(&a.audience_mismatch));
        REQUIRE(static_cast<const void*>(&b11) == static_cast<const void*>(&a.rule_override));
        REQUIRE(static_cast<const void*>(&c11) == static_cast<const void*>(&a.rule_override));
        REQUIRE(static_cast<const void*>(&b12) == static_cast<const void*>(&a.rule_missing_unit));
        REQUIRE(static_cast<const void*>(&c12) == static_cast<const void*>(&a.rule_missing_unit));
        REQUIRE(static_cast<const void*>(&b13) == static_cast<const void*>(&a.rule_key));
        REQUIRE(static_cast<const void*>(&c13) == static_cast<const void*>(&a.rule_key));
        REQUIRE(static_cast<const void*>(&b14) == static_cast<const void*>(&a.rule_data_seq));
        REQUIRE(static_cast<const void*>(&c14) == static_cast<const void*>(&a.rule_data_seq));
        REQUIRE(static_cast<const void*>(&b15) == static_cast<const void*>(&a.exposed));
        REQUIRE(static_cast<const void*>(&c15) == static_cast<const void*>(&a.exposed));
        REQUIRE(static_cast<const void*>(&b16) == static_cast<const void*>(&a.traffic_split));
        REQUIRE(static_cast<const void*>(&c16) == static_cast<const void*>(&a.traffic_split));
        REQUIRE(static_cast<const void*>(&b17) == static_cast<const void*>(&a.variables));
        REQUIRE(static_cast<const void*>(&c17) == static_cast<const void*>(&a.variables));
        REQUIRE(static_cast<const void*>(&b18) == static_cast<const void*>(&a.has_variables));
        REQUIRE(static_cast<const void*>(&c18) == static_cast<const void*>(&a.has_variables));
        REQUIRE(static_cast<const void*>(&b19) == static_cast<const void*>(&a.attrs_seq));
        REQUIRE(static_cast<const void*>(&c19) == static_cast<const void*>(&a.attrs_seq));
        REQUIRE(static_cast<const void*>(&b20) == static_cast<const void*>(&a.suppressed));
        REQUIRE(static_cast<const void*>(&c20) == static_cast<const void*>(&a.suppressed));
        REQUIRE(static_cast<const void*>(&b21) == static_cast<const void*>(&a.holdouts));
        REQUIRE(static_cast<const void*>(&c21) == static_cast<const void*>(&a.holdouts));
    }
    SECTION("ExperimentIndex") {
        absmartly::ExperimentIndex x;
        auto& [b0, b1, b2, b3] = x;
        const auto& [c0, c1, c2, c3] = std::as_const(x);
        REQUIRE(static_cast<const void*>(&b0) == static_cast<const void*>(&x.data));
        REQUIRE(static_cast<const void*>(&c0) == static_cast<const void*>(&x.data));
        REQUIRE(static_cast<const void*>(&b1) == static_cast<const void*>(&x.variables));
        REQUIRE(static_cast<const void*>(&c1) == static_cast<const void*>(&x.variables));
        REQUIRE(static_cast<const void*>(&b2) == static_cast<const void*>(&x.assignment_rules));
        REQUIRE(static_cast<const void*>(&c2) == static_cast<const void*>(&x.assignment_rules));
        REQUIRE(static_cast<const void*>(&b3) == static_cast<const void*>(&x.holdouts));
        REQUIRE(static_cast<const void*>(&c3) == static_cast<const void*>(&x.holdouts));
    }
    SECTION("ExperimentData") {
        absmartly::ExperimentData e;
        auto& [b0, b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16, b17, b18] = e;
        const auto& [c0, c1, c2, c3, c4, c5, c6, c7, c8, c9, c10, c11, c12, c13, c14, c15, c16, c17, c18] = std::as_const(e);
        REQUIRE(static_cast<const void*>(&b0) == static_cast<const void*>(&e.id));
        REQUIRE(static_cast<const void*>(&c0) == static_cast<const void*>(&e.id));
        REQUIRE(static_cast<const void*>(&b1) == static_cast<const void*>(&e.name));
        REQUIRE(static_cast<const void*>(&c1) == static_cast<const void*>(&e.name));
        REQUIRE(static_cast<const void*>(&b2) == static_cast<const void*>(&e.unitType));
        REQUIRE(static_cast<const void*>(&c2) == static_cast<const void*>(&e.unitType));
        REQUIRE(static_cast<const void*>(&b3) == static_cast<const void*>(&e.iteration));
        REQUIRE(static_cast<const void*>(&c3) == static_cast<const void*>(&e.iteration));
        REQUIRE(static_cast<const void*>(&b4) == static_cast<const void*>(&e.seedHi));
        REQUIRE(static_cast<const void*>(&c4) == static_cast<const void*>(&e.seedHi));
        REQUIRE(static_cast<const void*>(&b5) == static_cast<const void*>(&e.seedLo));
        REQUIRE(static_cast<const void*>(&c5) == static_cast<const void*>(&e.seedLo));
        REQUIRE(static_cast<const void*>(&b6) == static_cast<const void*>(&e.split));
        REQUIRE(static_cast<const void*>(&c6) == static_cast<const void*>(&e.split));
        REQUIRE(static_cast<const void*>(&b7) == static_cast<const void*>(&e.seedStrictMode));
        REQUIRE(static_cast<const void*>(&c7) == static_cast<const void*>(&e.seedStrictMode));
        REQUIRE(static_cast<const void*>(&b8) == static_cast<const void*>(&e.trafficSeedHi));
        REQUIRE(static_cast<const void*>(&c8) == static_cast<const void*>(&e.trafficSeedHi));
        REQUIRE(static_cast<const void*>(&b9) == static_cast<const void*>(&e.trafficSeedLo));
        REQUIRE(static_cast<const void*>(&c9) == static_cast<const void*>(&e.trafficSeedLo));
        REQUIRE(static_cast<const void*>(&b10) == static_cast<const void*>(&e.trafficSplit));
        REQUIRE(static_cast<const void*>(&c10) == static_cast<const void*>(&e.trafficSplit));
        REQUIRE(static_cast<const void*>(&b11) == static_cast<const void*>(&e.fullOnVariant));
        REQUIRE(static_cast<const void*>(&c11) == static_cast<const void*>(&e.fullOnVariant));
        REQUIRE(static_cast<const void*>(&b12) == static_cast<const void*>(&e.audience));
        REQUIRE(static_cast<const void*>(&c12) == static_cast<const void*>(&e.audience));
        REQUIRE(static_cast<const void*>(&b13) == static_cast<const void*>(&e.variants));
        REQUIRE(static_cast<const void*>(&c13) == static_cast<const void*>(&e.variants));
        REQUIRE(static_cast<const void*>(&b14) == static_cast<const void*>(&e.audienceStrict));
        REQUIRE(static_cast<const void*>(&c14) == static_cast<const void*>(&e.audienceStrict));
        REQUIRE(static_cast<const void*>(&b15) == static_cast<const void*>(&e.customFieldValues));
        REQUIRE(static_cast<const void*>(&c15) == static_cast<const void*>(&e.customFieldValues));
        REQUIRE(static_cast<const void*>(&b16) == static_cast<const void*>(&e.application));
        REQUIRE(static_cast<const void*>(&c16) == static_cast<const void*>(&e.application));
        REQUIRE(static_cast<const void*>(&b17) == static_cast<const void*>(&e.environment));
        REQUIRE(static_cast<const void*>(&c17) == static_cast<const void*>(&e.environment));
        REQUIRE(static_cast<const void*>(&b18) == static_cast<const void*>(&e.assignmentRules));
        REQUIRE(static_cast<const void*>(&c18) == static_cast<const void*>(&e.assignmentRules));
    }
    SECTION("ContextData") {
        absmartly::ContextData d;
        auto& [experiments] = d;
        const auto& [const_experiments] = std::as_const(d);
        REQUIRE(&experiments == &d.experiments);
        REQUIRE(&const_experiments == &d.experiments);
    }
}
