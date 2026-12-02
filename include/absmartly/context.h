#pragma once

#include <absmartly/models.h>
#include <absmartly/context_config.h>
#include <absmartly/context_data_provider.h>
#include <absmartly/context_event_logger.h>
#include <absmartly/context_publisher.h>
#include <absmartly/audience_matcher.h>
#include <absmartly/variant_assigner.h>
#include <absmartly/hashing.h>
#include <nlohmann/json.hpp>
#include <map>
#include <set>
#include <tuple>
#include <vector>
#include <string>
#include <memory>
#include <optional>
#include <utility>
#include <future>

namespace absmartly {

namespace internal {
struct SwitchbackIndex;
struct SwitchbackSlot;
struct SwitchbackState;
struct ContextTestAccess;
}

// A unit's arm in one holdout, cached per (holdout id, unit type) while the
// holdout's iteration is unchanged. The arm count is pinned with the arm: arm 1
// means something else in a 2-arm and a 3-arm holdout.
struct HoldoutAssignment {
    int id = 0;
    int iteration = 0;
    std::string unit_type;
    int variant = 0;
    size_t arm_count = 0;
    bool exposed = false;
};

// A holdout covering an experiment, as it was when the assignment was resolved.
// `assignment` is null when the experiment's unit was missing.
struct HoldoutPin {
    int id = 0;
    int iteration = 0;
    std::string name;
    std::shared_ptr<HoldoutAssignment> assignment;
};

struct Assignment {
    int id = 0;
    int iteration = 0;
    int full_on_variant = 0;
    std::string unit_type;
    int variant = 0;
    bool assigned = false;
    bool eligible = true;
    bool overridden = false;
    bool full_on = false;
    bool custom = false;
    bool audience_mismatch = false;
    // A matching assignment rule chose the variant. It wins over the audience,
    // traffic, full-on and custom assignments; only an override beats it.
    bool rule_override = false;
    // A split rule matched while the experiment's unit was missing, giving the
    // full-on variant (0 when not full-on). Setting the unit re-resolves it while
    // it is still unexposed.
    bool rule_missing_unit = false;
    // The assignmentRules string this assignment was resolved against; a change
    // (a refresh) re-resolves the rules. The environment is fixed per context.
    std::string rule_key;
    // The data load rule_key was last checked against, so cached reads skip the
    // string comparison until the next refresh.
    int rule_data_seq = 0;
    bool exposed = false;
    std::vector<double> traffic_split;
    std::map<std::string, nlohmann::json> variables;
    bool has_variables = false;
    int attrs_seq = 0;
    bool suppressed = false;
    // The holdouts covering the experiment when this was resolved, in id order;
    // null when there are none. Exposures fire from these, never re-resolved.
    std::shared_ptr<const std::vector<HoldoutPin>> holdouts;
    // Appended after the released aggregate fields to preserve positional initializers.
    bool switchback = false;
};

struct ExperimentIndex {
    const ExperimentData* data = nullptr; // Non-owning; rebuilt whenever Context::data_ changes.
    std::vector<std::map<std::string, nlohmann::json>> variables;
    // data->assignmentRules parsed once; null when there are none or they are invalid.
    nlohmann::json assignment_rules;
    std::vector<const HoldoutData*> holdouts; // Sorted by id, unique; non-owning, like data.
    // Switchback metadata is computed once per data load, preserving cluster order.
    std::shared_ptr<internal::SwitchbackIndex> switchback{};
};

namespace detail {
// The 22 members Assignment had in 1.1.0, in order, for its structured bindings.
template <std::size_t I, typename V>
decltype(auto) assignment_member(V& v) noexcept {
    static_assert(I < 22, "Assignment has 22 structured-binding elements");
    if constexpr (I == 0) {
        return (v.id);
    } else if constexpr (I == 1) {
        return (v.iteration);
    } else if constexpr (I == 2) {
        return (v.full_on_variant);
    } else if constexpr (I == 3) {
        return (v.unit_type);
    } else if constexpr (I == 4) {
        return (v.variant);
    } else if constexpr (I == 5) {
        return (v.assigned);
    } else if constexpr (I == 6) {
        return (v.eligible);
    } else if constexpr (I == 7) {
        return (v.overridden);
    } else if constexpr (I == 8) {
        return (v.full_on);
    } else if constexpr (I == 9) {
        return (v.custom);
    } else if constexpr (I == 10) {
        return (v.audience_mismatch);
    } else if constexpr (I == 11) {
        return (v.rule_override);
    } else if constexpr (I == 12) {
        return (v.rule_missing_unit);
    } else if constexpr (I == 13) {
        return (v.rule_key);
    } else if constexpr (I == 14) {
        return (v.rule_data_seq);
    } else if constexpr (I == 15) {
        return (v.exposed);
    } else if constexpr (I == 16) {
        return (v.traffic_split);
    } else if constexpr (I == 17) {
        return (v.variables);
    } else if constexpr (I == 18) {
        return (v.has_variables);
    } else if constexpr (I == 19) {
        return (v.attrs_seq);
    } else if constexpr (I == 20) {
        return (v.suppressed);
    } else if constexpr (I == 21) {
        return (v.holdouts);
    }
}
} // namespace detail

// Keep the 22-element structured-binding shape published in 1.1.0; later members are reached by name.
template <std::size_t I>
decltype(auto) get(Assignment& v) noexcept { return detail::assignment_member<I>(v); }
template <std::size_t I>
decltype(auto) get(const Assignment& v) noexcept { return detail::assignment_member<I>(v); }
template <std::size_t I>
decltype(auto) get(Assignment&& v) noexcept { return std::move(detail::assignment_member<I>(v)); }
template <std::size_t I>
decltype(auto) get(const Assignment&& v) noexcept { return std::move(detail::assignment_member<I>(v)); }

namespace detail {
// The 4 members ExperimentIndex had in 1.1.0, in order, for its structured bindings.
template <std::size_t I, typename V>
decltype(auto) experiment_index_member(V& v) noexcept {
    static_assert(I < 4, "ExperimentIndex has 4 structured-binding elements");
    if constexpr (I == 0) {
        return (v.data);
    } else if constexpr (I == 1) {
        return (v.variables);
    } else if constexpr (I == 2) {
        return (v.assignment_rules);
    } else if constexpr (I == 3) {
        return (v.holdouts);
    }
}
} // namespace detail

// Keep the 4-element structured-binding shape published in 1.1.0; later members are reached by name.
template <std::size_t I>
decltype(auto) get(ExperimentIndex& v) noexcept { return detail::experiment_index_member<I>(v); }
template <std::size_t I>
decltype(auto) get(const ExperimentIndex& v) noexcept { return detail::experiment_index_member<I>(v); }
template <std::size_t I>
decltype(auto) get(ExperimentIndex&& v) noexcept { return std::move(detail::experiment_index_member<I>(v)); }
template <std::size_t I>
decltype(auto) get(const ExperimentIndex&& v) noexcept { return std::move(detail::experiment_index_member<I>(v)); }

struct RuleResolution {
    int variant = 0;
    bool missing_unit = false;
};

class Context {
public:
    Context(const ContextConfig& config, ContextData data,
            std::shared_ptr<ContextEventLogger> event_handler = nullptr,
            std::shared_ptr<ContextPublisher> event_publisher = nullptr,
            std::shared_ptr<ContextDataProvider> data_provider = nullptr);

    Context(const ContextConfig& config, std::future<ContextData> data_future,
            std::shared_ptr<ContextEventLogger> event_handler = nullptr,
            std::shared_ptr<ContextPublisher> event_publisher = nullptr,
            std::shared_ptr<ContextDataProvider> data_provider = nullptr);

    void wait_until_ready();

    bool is_ready();
    bool is_failed() const noexcept;
    bool is_finalized() const noexcept;
    bool is_finalizing() const noexcept;
    bool is_closed() const noexcept;
    bool is_closing() const noexcept;
    int pending() const noexcept;
    std::string ready_error() const noexcept;

    const ContextData& data() const;
    std::vector<std::string> experiments();

    void set_unit(const std::string& unit_type, const nlohmann::json& uid);
    void set_units(const std::map<std::string, nlohmann::json>& units);
    std::optional<nlohmann::json> get_unit(const std::string& unit_type) const;
    std::map<std::string, nlohmann::json> get_units() const;

    void set_attribute(const std::string& name, const nlohmann::json& value);
    void set_attributes(const std::map<std::string, nlohmann::json>& attrs);
    nlohmann::json get_attribute(const std::string& name) const;
    std::map<std::string, nlohmann::json> get_attributes() const;

    void set_override(const std::string& experiment_name, int variant);
    void set_overrides(const std::map<std::string, int>& overrides);

    void set_custom_assignment(const std::string& experiment_name, int variant);
    void set_custom_assignments(const std::map<std::string, int>& assignments);

    int treatment(const std::string& experiment_name);
    int peek(const std::string& experiment_name);

    nlohmann::json variable_value(const std::string& key, const nlohmann::json& default_value);
    nlohmann::json peek_variable_value(const std::string& key, const nlohmann::json& default_value);
    std::map<std::string, std::vector<std::string>> variable_keys();

    nlohmann::json custom_field_value(const std::string& experiment_name, const std::string& key);
    std::optional<std::string> custom_field_value_type(const std::string& experiment_name, const std::string& key);
    std::vector<std::string> custom_field_keys();

    void track(const std::string& goal_name, const nlohmann::json& properties = nlohmann::json());

    PublishEvent publish();

    PublishEvent finalize();
    PublishEvent close();

    void refresh();
    void refresh(const ContextData& new_data);

private:
    // Test-only hook, not supported API: lets the tests pin the read caches, whose loss
    // changes only CPU cost.
    friend struct ContextTestAccess;

    // A supplied index must belong to the live data generation; all validation still runs.
    Assignment& get_or_create_assignment(const std::string& experiment_name, const ExperimentIndex* experiment = nullptr);
    std::pair<const std::string*, Assignment*> variable_assignment(const std::string& key,
                                                                   std::vector<nlohmann::json>* holdout_events,
                                                                   std::optional<int64_t>& now);
    void queue_exposure(const std::string& experiment_name, const Assignment& assignment,
                        const std::optional<int64_t>& now);
    void expose(const std::string& experiment_name, Assignment& assignment, std::optional<int64_t> now);
    void trigger_exposures(const std::string& experiment_name, const Assignment& assignment,
                           const std::optional<int64_t>& now);
    nlohmann::json enqueue_exposure(const std::string& experiment_name, const Assignment& assignment);
    void enqueue_holdout_exposures(const std::vector<HoldoutPin>& holdouts, std::vector<nlohmann::json>& events);
    std::shared_ptr<HoldoutAssignment> get_holdout_assignment(const HoldoutData& holdout, const std::string& unit_type);
    static bool holdouts_match(const ExperimentIndex& experiment, const Assignment& assignment);

    void build_index();
    // Indexes data into the given maps (pointers into data) and collects variant parse errors;
    // touches no member, so a throw leaves the context unchanged.
    static void index_data(const ContextData& data, std::map<std::string, ExperimentIndex>& index,
                           std::map<std::string, std::vector<const ExperimentIndex*>>& index_variables,
                           std::vector<nlohmann::json>& errors);

    bool experiment_matches(const ExperimentData& experiment, const Assignment& assignment) const;
    bool audience_matches(const ExperimentData& experiment, Assignment& assignment);
    bool rule_matches(const ExperimentIndex& experiment, Assignment& assignment);
    std::optional<RuleResolution> resolve_rule(const ExperimentIndex& experiment, bool unit_pinned_missing);
    void invalidate_assignments_pinned_with_missing_unit(const std::string& unit_type);
    const nlohmann::json& get_attributes_map() const;
    std::string unit_hash(const std::string& unit_type);

    PublishEvent flush();

    void check_not_finalized() const;
    void check_ready(bool expect_not_finalized = false);

    void emit_event(const std::string& type, const nlohmann::json& data = nlohmann::json());
    void setup_from_config(const ContextConfig& config);
    void store_unit(const std::string& unit_type, const nlohmann::json& uid);
    void become_ready(ContextData data);
    void become_failed(const std::string& error);

    ContextData data_;
    bool ready_ = false;
    bool failed_ = false;
    std::string failed_error_;
    bool finalized_ = false;
    bool finalizing_ = false;
    int pending_ = 0;

    std::map<std::string, nlohmann::json> units_;
    std::vector<Attribute> attrs_;
    int attrs_seq_ = 0;
    mutable nlohmann::json attrs_map_cache_;
    mutable int attrs_map_cache_seq_ = -1;
    int data_seq_ = 0;
    // System attribute names from the client config; injected under the "application"
    // and "environment" keys when the audience evaluation map is built. Empty means
    // the key is omitted. User-set attributes override them.
    std::string application_;
    std::string environment_;

    std::map<std::string, Assignment> assignments_;

    std::map<std::string, int> overrides_;
    std::map<std::string, int> cassignments_;

    std::vector<Exposure> exposures_;
    std::vector<GoalAchievement> goals_;

    std::map<std::string, ExperimentIndex> index_;
    std::map<std::string, std::vector<const ExperimentIndex*>> index_variables_;

    std::map<std::string, std::string> hashes_;
    std::map<std::string, VariantAssigner> assigners_;

    std::shared_ptr<ContextEventLogger> event_handler_;
    std::shared_ptr<ContextPublisher> event_publisher_;
    std::shared_ptr<ContextDataProvider> data_provider_;

    std::future<ContextData> data_future_;

    AudienceMatcher audience_matcher_;

    // Kept across refreshes so a holdout exposure fires once per (id, unit type) and iteration.
    std::map<std::pair<int, std::string>, std::shared_ptr<HoldoutAssignment>> holdout_assignments_;

    // Variable reads that reused their candidate's index entry instead of looking the name up.
    unsigned long long index_reuses_ = 0;

    // Switchback experiments (src/context_switchback.cpp). A call reads the clock at most once,
    // when it first meets a switchback, and resolves and exposes every switchback at that reading.
    // treatment() and peek() once a switchback has been loaded; out of line, off the unit path.
    int switchback_treatment(const std::string& experiment_name);
    int switchback_peek(const std::string& experiment_name);
    Assignment& get_or_create_assignment(const std::string& experiment_name, std::optional<int64_t>& now);
    Assignment& get_or_create_assignment(const std::string& experiment_name, const ExperimentIndex* experiment,
                                         std::optional<int64_t>& now);
    Assignment& switchback_assignment(const std::string& experiment_name, const ExperimentIndex& experiment,
                                      int64_t now);
    void resolve_switchback(internal::SwitchbackSlot& slot, const ExperimentIndex& experiment, int64_t period);
    bool audience_mismatch_for(const ExperimentData& data);
    bool audience_mismatch_for(const std::string& audience) const;
    bool audience_still_matches(const std::string& audience, const Assignment& assignment) const;
    static bool audience_consulted(const internal::SwitchbackSlot& slot);
    static int64_t exposure_time(const Assignment& assignment, const std::optional<int64_t>& now);
    nlohmann::json enqueue_exposure(const std::string& experiment_name, const Assignment& assignment,
                                    int64_t exposed_at);
    std::optional<RuleResolution> resolve_rule(const ExperimentIndex& experiment, const std::string& unit_type,
                                               bool unit_pinned_missing);
    // Gives a new index's switchbacks their generations; touches nothing installed, so a later
    // failure before the index is installed leaves the context as it was.
    void index_switchbacks(std::map<std::string, ExperimentIndex>& index);
    // Once the new index is installed: drops what a switchback replaced or what was removed.
    void retire_replaced_switchbacks();
    void invalidate_absent_switchbacks();
    // The SDK's own tests only (tests/switchback_support.h); not API.
    friend struct internal::ContextTestAccess;

    // Null until the first data load that has a switchback.
    std::shared_ptr<internal::SwitchbackState> switchbacks_;
    // treatment() and variable_value() calls in progress, re-entrant ones included.
    int call_depth_ = 0;

};

} // namespace absmartly

namespace std {
template <>
struct tuple_size<absmartly::Assignment> : integral_constant<size_t, 22> {};
template <size_t I>
struct tuple_element<I, absmartly::Assignment> {
    using type = remove_reference_t<decltype(absmartly::get<I>(declval<absmartly::Assignment&>()))>;
};
template <>
struct tuple_size<absmartly::ExperimentIndex> : integral_constant<size_t, 4> {};
template <size_t I>
struct tuple_element<I, absmartly::ExperimentIndex> {
    using type = remove_reference_t<decltype(absmartly::get<I>(declval<absmartly::ExperimentIndex&>()))>;
};
} // namespace std
