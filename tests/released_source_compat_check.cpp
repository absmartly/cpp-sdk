// Compiled into the test build (tests/CMakeLists.txt): source shapes a 1.1.0 consumer could
// write against the installed headers. A header change that breaks one fails the build.
#include <absmartly/context.h>
#include <absmartly/models.h>

#include <type_traits>
#include <utility>

namespace {

static_assert(std::tuple_size_v<absmartly::Assignment> == 22);
static_assert(std::tuple_size_v<absmartly::ExperimentIndex> == 4);
static_assert(std::tuple_size_v<absmartly::ExperimentData> == 19);
static_assert(std::tuple_size_v<absmartly::ContextData> == 1);

[[maybe_unused]] bool released_assignment_bindings() {
    absmartly::Assignment a;
    auto& [id, iteration, full_on_variant, unit_type, variant, assigned, eligible, overridden, full_on, custom,
           audience_mismatch, rule_override, rule_missing_unit, rule_key, rule_data_seq, exposed, traffic_split,
           variables, has_variables, attrs_seq, suppressed, holdouts] = a;
    const auto& [cid, ci, cf, cu, cv, ca, ce, co, cfo, cc, cam, cro, crm, crk, crd, cex, cts, cvs, chv, cas, csu, cho] =
        std::as_const(a);
    auto [copy_id, c1, c2, c3, c4, c5, c6, c7, c8, c9, c10, c11, c12, c13, c14, c15, c16, c17, c18, c19, c20,
          copy_holdouts] = a;
    return &holdouts == &a.holdouts && &cho == &a.holdouts && &rule_key == &a.rule_key && copy_id == id && !copy_holdouts;
}

[[maybe_unused]] bool released_assignment_initializer() {
    absmartly::Assignment a{1, 2, 0, "u", 1, true, true, false, false, false, false,
                            false, false, "", 0, false, {0, 1}, {}, false, 0, false, nullptr};
    return a.id == 1 && !a.holdouts;
}

// Every member 1.1.0 had, listed positionally: built with -Wextra -Werror, so a new member
// without a default initializer fails as -Wmissing-field-initializers.
[[maybe_unused]] bool released_full_initializers() {
    absmartly::ExperimentData e{1, "n", "u", 1, 0, 0, {0.5, 0.5}, false, 0, 0, {0, 1}, 0, nullptr, {}, false, {},
                                "a", "p", "", {}, ""};
    absmartly::ExperimentIndex x{nullptr, {}, nullptr, {}};
    return e.id == 1 && !x.data;
}

[[maybe_unused]] bool released_experiment_index_bindings() {
    absmartly::ExperimentIndex x;
    auto& [data, variables, assignment_rules, holdouts] = x;
    const auto& [cdata, cvariables, crules, choldouts] = std::as_const(x);
    return !data && &holdouts == &x.holdouts && &choldouts == &x.holdouts && &variables == &x.variables;
}

[[maybe_unused]] bool released_braced_from_json() {
    absmartly::ExperimentData e;
    absmartly::from_json({{"id", 1}, {"name", "n"}, {"unitType", "u"}, {"iteration", 1}, {"seedHi", 0}, {"seedLo", 0}},
                         e);
    absmartly::ContextData c;
    absmartly::from_json({{"experiments", nlohmann::json::array()}}, c);
    return e.id == 1 && c.experiments.empty();
}

} // namespace
