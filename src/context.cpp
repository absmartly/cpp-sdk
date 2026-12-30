#include "absmartly/context.h"
#include "publish_batches.h"
#include "absmartly/errors.h"
#include "clock.h"
#include "switchback_state.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <iterator>

namespace absmartly {

using internal::now_millis;

// Arm 0 always holds the unit out. In a 3-arm holdout, arm 1 holds it out only of
// covered experiments that are not full-on. The arity is the split's length, never
// holdoutType (javascript-sdk isHeldOutBy).
static bool is_held_out_by(int holdout_variant, size_t holdout_arm_count, int full_on_variant) {
    if (holdout_variant == 0) return true;
    if (holdout_arm_count == 3 && holdout_variant == 1) return full_on_variant == 0;
    return false;
}

template <typename T>
static void prepend_all(std::vector<T>& queue, std::vector<T>& items) {
    queue.insert(queue.begin(),
                 std::make_move_iterator(items.begin()),
                 std::make_move_iterator(items.end()));
}

Context::Context(const ContextConfig& config, ContextData data,
                 std::shared_ptr<ContextEventLogger> event_handler,
                 std::shared_ptr<ContextPublisher> event_publisher,
                 std::shared_ptr<ContextDataProvider> data_provider)
    : event_handler_(std::move(event_handler))
    , event_publisher_(std::move(event_publisher))
    , data_provider_(std::move(data_provider)) {
    setup_from_config(config);
    become_ready(std::move(data));
}

Context::Context(const ContextConfig& config, std::future<ContextData> data_future,
                 std::shared_ptr<ContextEventLogger> event_handler,
                 std::shared_ptr<ContextPublisher> event_publisher,
                 std::shared_ptr<ContextDataProvider> data_provider)
    : event_handler_(std::move(event_handler))
    , event_publisher_(std::move(event_publisher))
    , data_provider_(std::move(data_provider))
    , data_future_(std::move(data_future)) {
    setup_from_config(config);
}

void Context::setup_from_config(const ContextConfig& config) {
    for (const auto& [type, uid] : config.units) {
        store_unit(type, uid);
    }
    overrides_ = config.overrides;
    cassignments_ = config.custom_assignments;
    application_ = config.application;
    environment_ = config.environment;
}

void Context::become_ready(ContextData data) {
    data_ = std::move(data);
    build_index();
    ready_ = true;

    nlohmann::json ready_data;
    nlohmann::json exps = nlohmann::json::array();
    for (const auto& exp : data_.experiments) {
        exps.push_back({{"id", exp.id}, {"name", exp.name}});
    }
    ready_data["experiments"] = exps;
    emit_event("ready", ready_data);
}

void Context::become_failed(const std::string& error) {
    // Like the JS SDK, a failed load leaves the context ready with empty data
    // so reads return control/default values.
    data_ = ContextData{};
    build_index();
    failed_ = true;
    ready_ = true;
    failed_error_ = error;
    emit_event("error", {{"message", error}});
}

void Context::wait_until_ready() {
    if (ready_ || failed_) {
        return;
    }

    if (!data_future_.valid()) {
        become_failed("No data future available");
        return;
    }

    try {
        auto data = data_future_.get();
        become_ready(std::move(data));
    } catch (const std::exception& e) {
        become_failed(e.what());
    }
}

bool Context::is_ready() {
    if (!ready_ && !failed_ && data_future_.valid()) {
        if (data_future_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            wait_until_ready();
        }
    }
    return ready_;
}

bool Context::is_failed() const noexcept {
    return failed_;
}

std::string Context::ready_error() const noexcept {
    return failed_error_;
}

bool Context::is_finalized() const noexcept {
    return finalized_;
}

bool Context::is_finalizing() const noexcept {
    return !finalized_ && finalizing_;
}

bool Context::is_closed() const noexcept {
    return is_finalized();
}

bool Context::is_closing() const noexcept {
    return is_finalizing();
}

int Context::pending() const noexcept {
    return pending_;
}

const ContextData& Context::data() const {
    return data_;
}

std::vector<std::string> Context::experiments() {
    check_ready();

    std::vector<std::string> result;
    result.reserve(data_.experiments.size());
    for (const auto& exp : data_.experiments) {
        result.push_back(exp.name);
    }
    return result;
}

void Context::set_unit(const std::string& unit_type, const nlohmann::json& uid) {
    check_not_finalized();
    store_unit(unit_type, uid);
    invalidate_assignments_pinned_with_missing_unit(unit_type);
    invalidate_absent_switchbacks();
}

void Context::invalidate_assignments_pinned_with_missing_unit(const std::string& unit_type) {
    // A split rule that matched without its unit gave the full-on variant, and a holdout
    // could not be resolved without it (a null pin). With the unit now set the assignment
    // is resolved again, but only while unexposed: rebuilding an exposed one would queue a
    // second, conflicting exposure.
    for (auto it = assignments_.begin(); it != assignments_.end();) {
        const auto& assignment = it->second;
        bool missing_holdout = false;
        if (assignment.holdouts) {
            for (const auto& pin : *assignment.holdouts) {
                missing_holdout = missing_holdout || !pin.assignment;
            }
        }
        if ((missing_holdout || (assignment.rule_override && assignment.rule_missing_unit)) &&
            !assignment.exposed && assignment.unit_type == unit_type) {
            it = assignments_.erase(it);
        } else {
            ++it;
        }
    }
}

void Context::store_unit(const std::string& unit_type, const nlohmann::json& uid) {
    nlohmann::json value = uid;
    if (value.is_string()) {
        static const char* ws = " \t\n\r\f\v";
        std::string s = value.get<std::string>();
        auto first = s.find_first_not_of(ws);
        s = first == std::string::npos ? std::string() : s.substr(first, s.find_last_not_of(ws) - first + 1);
        if (s.empty()) {
            throw std::runtime_error("Unit '" + unit_type + "' UID must not be blank.");
        }
        value = s;
    } else if (!value.is_number()) {
        throw std::runtime_error("Unit '" + unit_type + "' must be a string or a number.");
    }

    auto it = units_.find(unit_type);
    if (it != units_.end()) {
        // Numbers compare as JavaScript Numbers (doubles); the first value is kept.
        const auto& prev = it->second;
        bool same = prev.is_number() && value.is_number()
            ? prev.get<double>() == value.get<double>()
            : prev == value;
        if (!same) {
            throw std::runtime_error("Unit '" + unit_type + "' UID already set.");
        }
        return;
    }

    units_[unit_type] = value;
}

void Context::set_units(const std::map<std::string, nlohmann::json>& units) {
    for (const auto& [type, uid] : units) {
        set_unit(type, uid);
    }
}

std::optional<nlohmann::json> Context::get_unit(const std::string& unit_type) const {
    auto it = units_.find(unit_type);
    if (it != units_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::map<std::string, nlohmann::json> Context::get_units() const {
    return units_;
}

void Context::set_attribute(const std::string& name, const nlohmann::json& value) {
    check_not_finalized();

    Attribute attr;
    attr.name = name;
    attr.value = value;
    attr.setAt = now_millis();
    attrs_.push_back(std::move(attr));
    attrs_seq_++;
}

void Context::set_attributes(const std::map<std::string, nlohmann::json>& attrs) {
    for (const auto& [name, value] : attrs) {
        set_attribute(name, value);
    }
}

nlohmann::json Context::get_attribute(const std::string& name) const {
    nlohmann::json result = nullptr;
    for (const auto& attr : attrs_) {
        if (attr.name == name) {
            result = attr.value;
        }
    }
    return result;
}

std::map<std::string, nlohmann::json> Context::get_attributes() const {
    std::map<std::string, nlohmann::json> result;
    for (const auto& attr : attrs_) {
        result[attr.name] = attr.value;
    }
    return result;
}

void Context::set_override(const std::string& experiment_name, int variant) {
    overrides_[experiment_name] = variant;
}

void Context::set_overrides(const std::map<std::string, int>& overrides) {
    for (const auto& [name, variant] : overrides) {
        set_override(name, variant);
    }
}

void Context::set_custom_assignment(const std::string& experiment_name, int variant) {
    cassignments_[experiment_name] = variant;
}

void Context::set_custom_assignments(const std::map<std::string, int>& assignments) {
    for (const auto& [name, variant] : assignments) {
        set_custom_assignment(name, variant);
    }
}

int Context::treatment(const std::string& experiment_name) {
    check_ready(true);

    if (switchbacks_) {
        return switchback_treatment(experiment_name);
    }

    auto& assignment = get_or_create_assignment(experiment_name);
    // Read before the exposure logger runs: it may refresh or override, replacing this entry.
    const int variant = assignment.variant;

    if (!assignment.exposed) {
        expose(experiment_name, assignment, std::nullopt);
    }

    return variant;
}

int Context::peek(const std::string& experiment_name) {
    check_ready(true);

    if (switchbacks_) {
        return switchback_peek(experiment_name);
    }
    return get_or_create_assignment(experiment_name).variant;
}

// The candidates for a key are the experiments whose variants define it, by id ascending. The
// first one the unit is in (assigned, overridden or rule-assigned) wins, and only it is exposed:
// a candidate that was checked but lost was never seen by the user. If the winner's variant does
// not define the key the caller default applies; later candidates are not tried, or the arm the
// unit got would decide which experiment it is counted in. With no winner, the first held-out
// candidate supplies its control value. Each candidate visited queues its holdouts' exposures
// into holdout_events (null for peek). Matches the Java SDK's Context.getVariableAssignment; a
// switchback competes the same way, at the call's one clock reading. On return `now` is the
// winner's exposure time: that reading for a switchback, none for a unit experiment.
std::pair<const std::string*, Assignment*> Context::variable_assignment(const std::string& key,
                                                                        std::vector<nlohmann::json>* holdout_events,
                                                                        std::optional<int64_t>& now) {
    auto var_it = index_variables_.find(key);
    if (var_it == index_variables_.end()) {
        return {nullptr, nullptr};
    }

    std::pair<const std::string*, Assignment*> suppressed_fallback{nullptr, nullptr};
    for (const auto* experiment_index : var_it->second) {
        const std::string& experiment_name = experiment_index->data->name;
        auto& assignment = switchbacks_ ? get_or_create_assignment(experiment_name, experiment_index, now)
                                        : get_or_create_assignment(experiment_name, experiment_index);
        if (holdout_events != nullptr && assignment.holdouts) {
            enqueue_holdout_exposures(*assignment.holdouts, *holdout_events);
        }
        if (assignment.assigned || assignment.overridden || assignment.rule_override) {
            if (now && !is_switchback_experiment(*experiment_index)) now.reset();
            return {&experiment_name, &assignment};
        }
        if (assignment.suppressed && suppressed_fallback.second == nullptr) {
            suppressed_fallback = {&experiment_name, &assignment};
        }
    }

    // A held-out fallback queues only its holdouts' exposures, never its own.
    return suppressed_fallback;
}

nlohmann::json Context::variable_value(const std::string& key, const nlohmann::json& default_value) {
    check_ready(true);

    // No event logger runs until every exposure of this read is queued, so a logger that
    // refreshes or finalizes cannot change the walk or leave part of the read unpublished.
    std::vector<nlohmann::json> events;
    std::optional<int64_t> now;
    auto [experiment_name, assignment] = variable_assignment(key, &events, now);
    if (events.empty() && (assignment == nullptr || assignment->exposed)) {
        if (assignment == nullptr) return default_value;
        auto value_it = assignment->variables.find(key);
        return value_it != assignment->variables.end() ? value_it->second : default_value;
    }
    // Only an exposure runs the event logger, which may call back in and drop state.
    const internal::SwitchbackCallGuard guard(call_depth_, switchbacks_);
    if (assignment == nullptr) {
        for (const auto& event : events) {
            emit_event("exposure", event);
        }
        return default_value;
    }

    auto value_it = assignment->variables.find(key);
    nlohmann::json value = value_it != assignment->variables.end() ? value_it->second : default_value;

    if (!assignment->exposed) {
        assignment->exposed = true;
        // A held-out winner publishes no exposure of its own; its holdouts were queued above.
        if (!assignment->suppressed || assignment->overridden || assignment->rule_override) {
            if (events.empty()) {
                // No holdout exposures: no batch, as in 1.0.1.
                queue_exposure(*experiment_name, *assignment, now);
                return value;
            }
            events.push_back(enqueue_exposure(*experiment_name, *assignment, now ? *now : now_millis()));
        }
    }

    for (const auto& event : events) {
        emit_event("exposure", event);
    }
    return value;
}

nlohmann::json Context::peek_variable_value(const std::string& key, const nlohmann::json& default_value) {
    check_ready(true);

    std::optional<int64_t> now;
    const auto* assignment = variable_assignment(key, nullptr, now).second;
    if (assignment == nullptr) {
        return default_value;
    }

    auto value_it = assignment->variables.find(key);
    return value_it != assignment->variables.end() ? value_it->second : default_value;
}

std::map<std::string, std::vector<std::string>> Context::variable_keys() {
    check_ready(true);

    std::map<std::string, std::vector<std::string>> result;

    for (const auto& [key, experiments_for_var] : index_variables_) {
        for (const auto* exp_index : experiments_for_var) {
            result[key].push_back(exp_index->data->name);
        }
    }

    return result;
}

nlohmann::json Context::custom_field_value(const std::string& experiment_name, const std::string& key) {
    check_ready(true);

    auto it = index_.find(experiment_name);
    if (it == index_.end()) {
        return nullptr;
    }

    const auto* exp_data = it->second.data;
    for (const auto& field : exp_data->customFieldValues) {
        if (field.name == key) {
            if (!field.value.has_value()) {
                return nullptr;
            }
            const std::string& val = field.value.value();
            if (field.type == "text" || field.type == "string") {
                return val;
            }
            if (field.type == "number") {
                double result = 0.0;
                auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), result);
                if (ec == std::errc{} && ptr == val.data() + val.size() && std::isfinite(result)) {
                    return result;
                }
                return nullptr;
            }
            if (field.type == "json") {
                try {
                    if (val.empty()) return "";
                    return nlohmann::json::parse(val);
                } catch (const nlohmann::json::parse_error&) {
                    return nullptr;
                }
            }
            if (field.type == "boolean") {
                return val == "true";
            }
            return nullptr;
        }
    }

    return nullptr;
}

std::optional<std::string> Context::custom_field_value_type(const std::string& experiment_name, const std::string& key) {
    check_ready(true);

    auto it = index_.find(experiment_name);
    if (it == index_.end()) {
        return std::nullopt;
    }

    const auto* exp_data = it->second.data;
    for (const auto& field : exp_data->customFieldValues) {
        if (field.name == key) {
            return field.type;
        }
    }

    return std::nullopt;
}

std::vector<std::string> Context::custom_field_keys() {
    check_ready(true);

    std::set<std::string> keys;
    for (const auto& exp : data_.experiments) {
        for (const auto& field : exp.customFieldValues) {
            keys.insert(field.name);
        }
    }
    return {keys.begin(), keys.end()};
}

void Context::track(const std::string& goal_name, const nlohmann::json& properties) {
    check_not_finalized();

    if (!properties.is_null() && !properties.is_object()) {
        throw std::runtime_error("Goal '" + goal_name + "' properties must be of type object.");
    }

    GoalAchievement goal;
    goal.name = goal_name;
    goal.achievedAt = now_millis();
    goal.properties = properties;

    nlohmann::json goal_data;
    goal_data["name"] = goal.name;
    goal_data["achievedAt"] = goal.achievedAt;
    goal_data["properties"] = properties;

    goals_.push_back(std::move(goal));
    pending_++;

    emit_event("goal", goal_data);
}

PublishEvent Context::publish() {
    check_ready(true);

    return flush();
}

PublishEvent Context::flush() {
    if (pending_ == 0) {
        return {};
    }

    if (failed_) {
        // Same as JS: a context that failed to load has nothing valid to
        // publish against, so its queued events are dropped and reported.
        const std::string message = "Discarding " + std::to_string(exposures_.size()) +
            " exposures and " + std::to_string(goals_.size()) +
            " goals because context failed to initialize";
        exposures_.clear();
        goals_.clear();
        pending_ = 0;
        emit_event("error", {{"message", message}});
        return {};
    }

    PublishEvent event;
    event.hashed = true;
    event.publishedAt = now_millis();

    for (const auto& [type, uid] : units_) {
        Unit u;
        u.type = type;
        u.uid = unit_hash(type);
        event.units.push_back(std::move(u));
    }

    event.exposures = std::move(exposures_);
    exposures_.clear();

    event.goals = std::move(goals_);
    goals_.clear();

    if (!attrs_.empty()) {
        event.attributes = attrs_;
    }

    pending_ = 0;

    if (event_publisher_) {
        PublishEvent confirmed;
        auto deferred = std::exchange(deferred_publish_, {});
        auto requeue = [&]() {
            deferred_publish_ = deferred;
            pending_ += static_cast<int>(event.exposures.size() + event.goals.size());
            prepend_all(exposures_, event.exposures);
            prepend_all(goals_, event.goals);
            if (!confirmed.exposures.empty() || !confirmed.goals.empty()) emit_event("publish", confirmed);
        };

        try {
            if (event_publisher_->batch_pending_) {
                internal::publish_batches(*event_publisher_, event, confirmed, deferred);
            } else {
                auto future = event_publisher_->publish(event);
                if (future.valid()) future.get();
            }
        } catch (const std::exception& e) {
            requeue();
            emit_event("error", {{"message", e.what()}});
            throw;
        } catch (...) {
            requeue();
            emit_event("error", {{"message", "Unknown publish error"}});
            throw;
        }
    }

    nlohmann::json pub_data = event;
    emit_event("publish", pub_data);

    return event;
}

PublishEvent Context::finalize() {
    // A finalize() re-entered from a publisher or event logger callback while
    // the outer one is still flushing must not seal the context ahead of the
    // outer flush's outcome; the outer call decides.
    if (finalized_ || finalizing_) {
        return {};
    }

    finalizing_ = true;
    PublishEvent result;
    try {
        result = flush();
    } catch (...) {
        finalizing_ = false;
        throw;
    }
    finalized_ = true;
    finalizing_ = false;

    emit_event("finalize");

    return result;
}

PublishEvent Context::close() {
    return finalize();
}

void Context::refresh() {
    check_ready(true);

    if (failed_) {
        return;
    }

    if (!data_provider_) {
        throw std::runtime_error("Cannot refresh: no data provider configured");
    }
    auto future = data_provider_->get_context_data();
    auto new_data = future.get();
    refresh(new_data);
}

void Context::refresh(const ContextData& new_data) {
    check_ready(true);

    if (failed_) {
        return;
    }

    // Cached assignments are kept (sticky): get_or_create_assignment() decides
    // per experiment whether a cached one is still valid against the new data.
    // An override stays valid while its variant is unchanged, as in JS.
    // An override cached while its experiment was not loaded holds no experiment data, so when
    // the experiment arrives it is dropped and the next read binds it to that data. One already
    // bound to the same experiment data is kept, so it is not exposed again.
    std::vector<std::string> unloaded_overrides;
    for (const auto& [name, assignment] : assignments_) {
        if (assignment.overridden && index_.count(name) == 0) {
            unloaded_overrides.push_back(name);
        }
    }

    // The payload is copied and indexed before anything is installed, so a failure (bad_alloc)
    // leaves the installed data and its index untouched. new_data may be data() itself.
    ContextData installed = new_data;
    std::map<std::string, ExperimentIndex> index;
    std::map<std::string, std::vector<const ExperimentIndex*>> index_variables;
    std::vector<nlohmann::json> errors;
    index_data(installed, index, index_variables, errors);
    auto switchback_index = index_switchbacks(index);
    auto switchback_by_entry = switchback_entries(index, switchback_index);
    // Moving keeps the element addresses the new index points to.
    data_ = std::move(installed);
    index_ = std::move(index);
    index_variables_ = std::move(index_variables);
    switchback_index_ = std::move(switchback_index);
    switchback_by_entry_ = std::move(switchback_by_entry);
    ++data_seq_;

    for (const auto& name : unloaded_overrides) {
        auto exp_it = index_.find(name);
        if (exp_it == index_.end()) {
            continue;
        }
        const auto& existing = assignments_[name];
        const auto& exp_data = *exp_it->second.data;
        bool variant_has_variables = existing.variant >= 0 &&
            static_cast<size_t>(existing.variant) < exp_it->second.variables.size();
        if (existing.id != exp_data.id || existing.unit_type != exp_data.unitType ||
            existing.iteration != exp_data.iteration || existing.has_variables != variant_has_variables) {
            assignments_.erase(name);
        }
    }
    retire_replaced_switchbacks();
    hashes_.clear();
    assigners_.clear();

    for (const auto& error : errors) {
        emit_event("error", error);
    }

    nlohmann::json refresh_data;
    nlohmann::json refresh_exps = nlohmann::json::array();
    for (const auto& exp : data_.experiments) {
        refresh_exps.push_back({{"id", exp.id}, {"name", exp.name}});
    }
    refresh_data["experiments"] = refresh_exps;
    emit_event("refresh", refresh_data);
}

Assignment& Context::get_or_create_assignment(const std::string& experiment_name, const ExperimentIndex* experiment) {
    bool has_custom = cassignments_.count(experiment_name) > 0;
    bool has_override = overrides_.count(experiment_name) > 0;
    if (experiment == nullptr) {
        auto exp_it = index_.find(experiment_name);
        experiment = (exp_it != index_.end()) ? &exp_it->second : nullptr;
    } else {
        ++index_reuses_;
    }

    auto ass_it = assignments_.find(experiment_name);
    if (ass_it != assignments_.end()) {
        auto& existing = ass_it->second;
        if (has_override) {
            if (existing.overridden && existing.variant == overrides_[experiment_name] &&
                (experiment == nullptr || holdouts_match(*experiment, existing))) {
                return existing;
            }
        } else if (experiment == nullptr) {
            // A rule-won assignment is also unassigned, but its experiment is gone.
            if (!existing.assigned && !existing.rule_override) {
                return existing;
            }
        } else if (existing.suppressed || existing.rule_override || !has_custom ||
                   cassignments_[experiment_name] == existing.variant) {
            // A suppressed assignment is forced to variant 0 and a matching rule wins over a
            // custom assignment, so a custom mismatch is not staleness for either; treating it
            // as stale rebuilt the assignment (and re-queued its exposure) on every call.
            // Coverage changes only with the data: an assignment already validated against this
            // data load (rule_data_seq) skips the holdout comparison.
            if (experiment_matches(*experiment->data, existing) &&
                (existing.rule_data_seq == data_seq_ || holdouts_match(*experiment, existing)) &&
                rule_matches(*experiment, existing) &&
                audience_matches(*experiment->data, existing)) {
                // Both checks ran against the current attributes; advance the sequence
                // so later reads skip them until an attribute changes again.
                existing.attrs_seq = attrs_seq_;
                return existing;
            }
        }
    }

    Assignment assignment;

    // Resolved for overrides too: an override wins, but the holdouts still fire.
    if (experiment != nullptr && !experiment->holdouts.empty()) {
        const std::string& unit_type = experiment->data->unitType;
        auto pins = std::make_shared<std::vector<HoldoutPin>>();
        pins->reserve(experiment->holdouts.size());
        for (const auto* holdout : experiment->holdouts) {
            HoldoutPin pin;
            pin.id = holdout->id;
            pin.iteration = holdout->iteration;
            pin.name = holdout->name;
            // The covered experiment's unit type, never the holdout's own.
            if (!unit_type.empty()) {
                pin.assignment = get_holdout_assignment(*holdout, unit_type);
            }
            if (pin.assignment &&
                is_held_out_by(pin.assignment->variant, pin.assignment->arm_count,
                               experiment->data->fullOnVariant)) {
                assignment.suppressed = true;
            }
            pins->push_back(std::move(pin));
        }
        assignment.holdouts = std::move(pins);
    }

    if (has_override) {
        if (experiment != nullptr) {
            assignment.id = experiment->data->id;
            assignment.unit_type = experiment->data->unitType;
            assignment.iteration = experiment->data->iteration;
        }
        assignment.overridden = true;
        assignment.variant = overrides_[experiment_name];
    } else {
        if (experiment != nullptr) {
            const auto& exp_data = *experiment->data;
            const std::string& unit_type = exp_data.unitType;

            assignment.rule_key = exp_data.assignmentRules;
            assignment.rule_data_seq = data_seq_;
            auto rule = resolve_rule(*experiment, false);
            if (rule.has_value()) {
                // The rule's variant wins; the audience is not consulted, so
                // audienceMismatch stays false. assigned=false/eligible=true.
                assignment.rule_override = true;
                assignment.rule_missing_unit = rule->missing_unit;
                assignment.variant = rule->variant;
            } else if (assignment.suppressed) {
                // Held out: control, unassigned. Audience, full-on, traffic and custom
                // assignment are not consulted, so a holdout beats all of them.
                assignment.variant = 0;
            } else {
                assignment.audience_mismatch = audience_mismatch_for(exp_data);

                if (exp_data.audienceStrict && assignment.audience_mismatch) {
                    assignment.variant = 0;
                } else if (exp_data.fullOnVariant == 0) {
                    if (!unit_type.empty()) {
                        auto unit_it = units_.find(unit_type);
                        if (unit_it != units_.end()) {
                            std::string hashed = unit_hash(unit_type);
                            if (!hashed.empty()) {
                                auto assigner_it = assigners_.find(unit_type);
                                if (assigner_it == assigners_.end()) {
                                    assigner_it = assigners_.emplace(unit_type, VariantAssigner(hashed)).first;
                                }
                                auto& assigner = assigner_it->second;

                                bool eligible = assigner.assign(
                                    exp_data.trafficSplit,
                                    exp_data.trafficSeedHi,
                                    exp_data.trafficSeedLo) == 1;

                                assignment.assigned = true;
                                assignment.eligible = eligible;

                                if (eligible) {
                                    if (has_custom) {
                                        assignment.variant = cassignments_[experiment_name];
                                        assignment.custom = true;
                                    } else {
                                        assignment.variant = assigner.assign(
                                            exp_data.split, exp_data.seedHi, exp_data.seedLo);
                                    }
                                } else {
                                    assignment.variant = 0;
                                }
                            }
                        }
                    }
                } else {
                    assignment.assigned = true;
                    assignment.eligible = true;
                    assignment.variant = exp_data.fullOnVariant;
                    assignment.full_on = true;
                }
            }

            assignment.unit_type = unit_type;
            assignment.id = exp_data.id;
            assignment.iteration = exp_data.iteration;
            assignment.traffic_split = exp_data.trafficSplit;
            assignment.full_on_variant = exp_data.fullOnVariant;
            assignment.attrs_seq = attrs_seq_;
        }
    }

    if (experiment != nullptr &&
        assignment.variant >= 0 &&
        static_cast<size_t>(assignment.variant) < experiment->variables.size()) {
        assignment.variables = experiment->variables[assignment.variant];
        assignment.has_variables = true;
    }

    assignments_[experiment_name] = std::move(assignment);
    return assignments_[experiment_name];
}

// treatment()'s exposure tail, shared by unit experiments and switchbacks. Never inlined, and
// `now` is taken by value, so treatment()'s cached path keeps no address-taken local (and no
// stack canary).
#if defined(__GNUC__)
__attribute__((noinline))
#elif defined(_MSC_VER)
__declspec(noinline)
#endif
void Context::expose(const std::string& experiment_name, Assignment& assignment, std::optional<int64_t> now) {
    // Only an exposure runs the event logger, which may call back in and drop or load state.
    const internal::SwitchbackCallGuard guard(call_depth_, switchbacks_);
    assignment.exposed = true;
    trigger_exposures(experiment_name, assignment, now);
}

void Context::trigger_exposures(const std::string& experiment_name, const Assignment& assignment,
                                const std::optional<int64_t>& now) {
    const bool own = !assignment.suppressed || assignment.overridden || assignment.rule_override;
    if (!assignment.holdouts) {
        if (own) {
            queue_exposure(experiment_name, assignment, now);
        }
        return;
    }

    // Every exposure of this call is queued before any event logger runs, so a logger that
    // finalizes (or refreshes) from the first callback still flushes the whole batch. JS
    // queues each exposure just before its callback, so there an exposure a logger queues
    // from that callback lands between the experiment's and its holdouts'; here it follows
    // them. The set published is the same.
    // Held by value: a re-entrant event logger may replace this assignment.
    const auto holdouts = assignment.holdouts;
    std::vector<nlohmann::json> events;
    events.reserve(holdouts->size() + 1);

    // A suppressed experiment publishes no exposure of its own; the holdouts record it.
    if (own) {
        events.push_back(enqueue_exposure(experiment_name, assignment));
    }

    enqueue_holdout_exposures(*holdouts, events);

    for (const auto& event : events) {
        emit_event("exposure", event);
    }
}

// The pins from the decision, not a live re-resolution, so a refresh between the decision and
// here cannot publish a holdout exposure from another iteration.
void Context::enqueue_holdout_exposures(const std::vector<HoldoutPin>& holdouts, std::vector<nlohmann::json>& events) {
    for (const auto& pin : holdouts) {
        if (pin.assignment && !pin.assignment->exposed) {
            pin.assignment->exposed = true;
            Assignment exposed;
            exposed.id = pin.assignment->id;
            exposed.unit_type = pin.assignment->unit_type;
            exposed.variant = pin.assignment->variant;
            exposed.assigned = true;
            exposed.eligible = true;
            events.push_back(enqueue_exposure(pin.name, exposed));
        }
    }
}

std::shared_ptr<HoldoutAssignment> Context::get_holdout_assignment(const HoldoutData& holdout,
                                                                  const std::string& unit_type) {
    // Valid while the iteration is unchanged: a same-iteration seed or split edit neither
    // re-randomises nor re-exposes the unit.
    auto key = std::make_pair(holdout.id, unit_type);
    auto it = holdout_assignments_.find(key);
    if (it != holdout_assignments_.end() && it->second->iteration == holdout.iteration) {
        return it->second;
    }

    // Never cached when the unit is missing: it can still be set later.
    if (units_.count(unit_type) == 0) {
        return nullptr;
    }
    const std::string hashed = unit_hash(unit_type);
    if (hashed.empty()) {
        return nullptr;
    }

    auto assigner_it = assigners_.find(unit_type);
    if (assigner_it == assigners_.end()) {
        assigner_it = assigners_.emplace(unit_type, VariantAssigner(hashed)).first;
    }

    auto assignment = std::make_shared<HoldoutAssignment>();
    assignment->id = holdout.id;
    assignment->iteration = holdout.iteration;
    assignment->unit_type = unit_type;
    assignment->variant = assigner_it->second.assign_holdout(holdout.split, holdout.seedHi, holdout.seedLo);
    assignment->arm_count = holdout.split.size();
    holdout_assignments_[std::move(key)] = assignment;
    return assignment;
}

bool Context::holdouts_match(const ExperimentIndex& experiment, const Assignment& assignment) {
    // (id, iteration) only: a seed, split or name edit must not force a second exposure.
    if (!assignment.holdouts) {
        return experiment.holdouts.empty();
    }
    const size_t pinned = assignment.holdouts->size();
    if (experiment.holdouts.size() != pinned) {
        return false;
    }
    for (size_t i = 0; i < pinned; ++i) {
        const auto& pin = (*assignment.holdouts)[i];
        if (experiment.holdouts[i]->id != pin.id || experiment.holdouts[i]->iteration != pin.iteration) {
            return false;
        }
    }
    return true;
}

void Context::queue_exposure(const std::string& experiment_name, const Assignment& assignment,
                             const std::optional<int64_t>& now) {
    // A switchback is stamped with the reading that chose its period; a unit experiment when queued.
    emit_event("exposure", enqueue_exposure(experiment_name, assignment, now ? *now : now_millis()));
}

nlohmann::json Context::enqueue_exposure(const std::string& experiment_name, const Assignment& assignment) {
    return enqueue_exposure(experiment_name, assignment, now_millis());
}

nlohmann::json Context::enqueue_exposure(const std::string& experiment_name, const Assignment& assignment,
                                         int64_t exposed_at) {
    Exposure exposure;
    exposure.id = assignment.id;
    exposure.name = experiment_name;
    exposure.unit = assignment.unit_type;
    exposure.variant = assignment.variant;
    exposure.exposedAt = exposed_at;
    exposure.assigned = assignment.assigned;
    exposure.eligible = assignment.eligible;
    exposure.overridden = assignment.overridden;
    exposure.fullOn = assignment.full_on;
    exposure.custom = assignment.custom;
    exposure.audienceMismatch = assignment.audience_mismatch;
    exposure.ruleOverride = assignment.rule_override;

    nlohmann::json exposure_data = exposure;
    if (exposure.unit.empty()) {
        exposure_data["unit"] = nullptr;
    }

    exposures_.push_back(std::move(exposure));
    pending_++;

    return exposure_data;
}

void Context::index_data(const ContextData& data, std::map<std::string, ExperimentIndex>& index,
                         std::map<std::string, std::vector<const ExperimentIndex*>>& index_variables,
                         std::vector<nlohmann::json>& errors) {
    std::map<int, const HoldoutData*> holdouts_by_id;

    // A holdout without a split cannot be assigned, so it covers nothing.
    for (const auto& holdout : data.holdouts) {
        if (!holdout.split.empty()) {
            holdouts_by_id[holdout.id] = &holdout;
        }
    }

    for (const auto& exp : data.experiments) {
        ExperimentIndex entry;
        entry.data = &exp;

        // Dangling ids are ignored and duplicates collapse, as in javascript-sdk.
        for (int holdout_id : exp.holdoutIds) {
            auto holdout_it = holdouts_by_id.find(holdout_id);
            if (holdout_it == holdouts_by_id.end()) {
                continue;
            }
            auto pos = std::lower_bound(entry.holdouts.begin(), entry.holdouts.end(), holdout_id,
                [](const HoldoutData* existing, int id) { return existing->id < id; });
            if (pos == entry.holdouts.end() || (*pos)->id != holdout_id) {
                entry.holdouts.insert(pos, holdout_it->second);
            }
        }

        // A value that is not a JSON object, like an object without a "rules" array,
        // means no rules for this experiment. No error event: JS and Java only log it,
        // and the context is healthy, so a logger must not see it as a failure.
        if (!exp.assignmentRules.empty()) {
            auto rules = nlohmann::json::parse(exp.assignmentRules, nullptr, false);
            if (rules.is_object()) {
                entry.assignment_rules = std::move(rules);
            }
        }

        for (size_t i = 0; i < exp.variants.size(); ++i) {
            const auto& variant = exp.variants[i];
            std::map<std::string, nlohmann::json> parsed;

            if (variant.config.is_string()) {
                const auto& config_str = variant.config.get_ref<const std::string&>();
                if (!config_str.empty()) {
                    try {
                        auto config_json = nlohmann::json::parse(config_str);
                        if (config_json.is_object()) {
                            for (auto it = config_json.begin(); it != config_json.end(); ++it) {
                                parsed[it.key()] = it.value();
                            }
                        }
                    } catch (const nlohmann::json::exception& e) {
                        errors.push_back({{"message", "Failed to parse variant config for " + exp.name},
                                          {"error", e.what()}, {"variant", i}});
                    }
                }
            } else if (variant.config.is_object()) {
                for (auto it = variant.config.begin(); it != variant.config.end(); ++it) {
                    parsed[it.key()] = it.value();
                }
            }

            entry.variables.push_back(std::move(parsed));
        }

        index[exp.name] = std::move(entry);
    }

    for (auto& [exp_name, entry] : index) {
        for (const auto& var_map : entry.variables) {
            for (const auto& [key, _] : var_map) {
                auto& vec = index_variables[key];
                auto pos = std::lower_bound(vec.begin(), vec.end(), entry.data->id,
                    [](const ExperimentIndex* existing, int id) { return existing->data->id < id; });
                if (pos == vec.end() || (*pos)->data->id != entry.data->id) {
                    vec.insert(pos, &entry);
                }
            }
        }
    }

}

void Context::build_index() {
    std::map<std::string, ExperimentIndex> index;
    std::map<std::string, std::vector<const ExperimentIndex*>> index_variables;
    std::vector<nlohmann::json> errors;
    index_data(data_, index, index_variables, errors);
    auto switchback_index = index_switchbacks(index);
    auto switchback_by_entry = switchback_entries(index, switchback_index);
    index_ = std::move(index);
    index_variables_ = std::move(index_variables);
    switchback_index_ = std::move(switchback_index);
    switchback_by_entry_ = std::move(switchback_by_entry);
    ++data_seq_;
    retire_replaced_switchbacks();
    // Reported once the index is installed, so a logger reading the context sees the new data.
    for (const auto& error : errors) {
        emit_event("error", error);
    }
}

bool Context::experiment_matches(const ExperimentData& experiment, const Assignment& assignment) const {
    return experiment.id == assignment.id
        && experiment.unitType == assignment.unit_type
        && experiment.iteration == assignment.iteration
        && experiment.fullOnVariant == assignment.full_on_variant
        && experiment.trafficSplit == assignment.traffic_split;
}

std::optional<RuleResolution> Context::resolve_rule(const ExperimentIndex& experiment, bool unit_pinned_missing) {
    return resolve_rule(experiment, experiment.data->unitType, unit_pinned_missing);
}

std::optional<RuleResolution> Context::resolve_rule(const ExperimentIndex& experiment, const std::string& unit_type,
                                                   bool unit_pinned_missing) {
    if (experiment.assignment_rules.is_null()) {
        return std::nullopt;
    }

    const auto& data = *experiment.data;
    auto action = audience_matcher_.evaluate_rules(experiment.assignment_rules, environment_, get_attributes_map());
    if (!action.has_value()) {
        return std::nullopt;
    }

    // Like an out-of-range assign variant, a split without one percentage per variant
    // stops rule evaluation (first match wins) and normal assignment applies.
    const size_t variant_count = data.variants.size();
    if (!action->is_split) {
        if (action->variant < 0 || static_cast<size_t>(action->variant) >= variant_count) {
            return std::nullopt;
        }
        return RuleResolution{action->variant, false};
    }

    if (action->split.size() != variant_count) {
        return std::nullopt;
    }

    // Without the unit there is nothing to randomise over: the experiment's own no-unit
    // result applies (the full-on variant, or 0 when it is not full-on).
    std::string hashed;
    if (!unit_type.empty() && !unit_pinned_missing && units_.count(unit_type) > 0) {
        hashed = unit_hash(unit_type);
    }
    if (hashed.empty()) {
        return RuleResolution{data.fullOnVariant, true};
    }

    auto assigner_it = assigners_.find(unit_type);
    if (assigner_it == assigners_.end()) {
        assigner_it = assigners_.emplace(unit_type, VariantAssigner(hashed)).first;
    }
    // The experiment's own seed: a rule whose split equals the experiment's keeps every
    // unit on the variant it would have had anyway. A switchback uses the reference scale, as
    // the Collector; unit experiments keep their released scale.
    const auto& assigner = assigner_it->second;
    return RuleResolution{is_switchback_experiment(experiment) ? assigner.assign_holdout(action->split, data.seedHi, data.seedLo)
                                                : assigner.assign(action->split, data.seedHi, data.seedLo),
                          false};
}

bool Context::rule_matches(const ExperimentIndex& experiment, Assignment& assignment) {
    // The rules string is compared once per data load, not on every cached read.
    bool rules_changed = false;
    if (assignment.rule_data_seq != data_seq_) {
        if (experiment.data->assignmentRules == assignment.rule_key) {
            assignment.rule_data_seq = data_seq_;
        } else {
            rules_changed = true;
        }
    }
    if (!rules_changed && attrs_seq_ <= assignment.attrs_seq) {
        return true;
    }

    // An exposed split resolved without its unit keeps resolving as if the unit were
    // still missing, so a unit set afterwards cannot switch the variant the user saw.
    const bool unit_pinned_missing = assignment.exposed && assignment.rule_missing_unit;
    // A switchback's split rule randomises over the unit that serves it.
    const std::string& unit_type = is_switchback_experiment(experiment) ? assignment.unit_type : experiment.data->unitType;
    auto rule = resolve_rule(experiment, unit_type, unit_pinned_missing);

    if (rule.has_value() != assignment.rule_override ||
        (rule.has_value() && rule->variant != assignment.variant)) {
        return false;
    }

    // Same outcome. Refresh the bookkeeping so an unexposed split now resolved without
    // its unit (or no longer so) is re-resolved, or kept, correctly on set_unit().
    // The caller advances attrs_seq once the audience check has also run.
    if (rules_changed) {
        assignment.rule_key = experiment.data->assignmentRules;
        assignment.rule_data_seq = data_seq_;
    }
    if (rule.has_value()) {
        assignment.rule_missing_unit = rule->missing_unit;
    }
    return true;
}

// The audience result a resolution records now: no audience, or one that cannot be evaluated,
// is no mismatch.
bool Context::audience_mismatch_for(const ExperimentData& data) {
    if (data.audience.is_null()) return false;
    return data.audience.is_string() ? audience_mismatch_for(data.audience.get_ref<const std::string&>())
                                     : audience_mismatch_for(data.audience.dump());
}

bool Context::audience_mismatch_for(const std::string& audience) const {
    if (audience.empty()) return false;
    const auto result = audience_matcher_.evaluate(audience, get_attributes_map());
    return result.has_value() && !*result;
}

// After an attribute write, a cached switchback whose resolution consulted `audience` is stale
// only if its audience result flips. Whether an audience evaluates depends only on its text, so
// an unevaluable one stays no mismatch, as at resolution. The caller advances attrs_seq.
bool Context::audience_still_matches(const std::string& audience, const Assignment& assignment) const {
    if (attrs_seq_ <= assignment.attrs_seq) return true;
    return audience_mismatch_for(audience) == assignment.audience_mismatch;
}

bool Context::audience_matches(const ExperimentData& experiment, Assignment& assignment) {
    // A rule-won or held-out assignment never consulted the audience, so an audience change
    // cannot make it stale.
    if (assignment.rule_override || assignment.suppressed) {
        return true;
    }

    std::string audience_str;
    if (experiment.audience.is_string()) {
        audience_str = experiment.audience.get<std::string>();
    } else if (!experiment.audience.is_null()) {
        audience_str = experiment.audience.dump();
    }

    if (!audience_str.empty()) {
        if (attrs_seq_ > assignment.attrs_seq) {
            auto result = audience_matcher_.evaluate(audience_str, get_attributes_map());
            bool new_audience_mismatch = result.has_value() ? !result.value() : assignment.audience_mismatch;

            if (new_audience_mismatch != assignment.audience_mismatch) {
                return false;
            }

            assignment.attrs_seq = attrs_seq_;
        }
    }
    return true;
}

const nlohmann::json& Context::get_attributes_map() const {
    if (attrs_map_cache_seq_ == attrs_seq_) {
        return attrs_map_cache_;
    }
    nlohmann::json attrs = nlohmann::json::object();
    // System attributes (application/environment from the client config) go in
    // first; user-set attributes overlay them, so a value the user sets under the
    // same name always wins, even one set after an assignment was cached (the
    // attrs_seq bump invalidates the cached audience result). An empty name is
    // omitted rather than set to null/"", so the key is simply absent and the
    // filter decides the result (an eq equality filter, for example, does not
    // match an absent key). app_version is intentionally not injected.
    if (!application_.empty()) {
        attrs["application"] = application_;
    }
    if (!environment_.empty()) {
        attrs["environment"] = environment_;
    }
    for (const auto& attr : attrs_) {
        attrs[attr.name] = attr.value;
    }
    attrs_map_cache_ = std::move(attrs);
    attrs_map_cache_seq_ = attrs_seq_;
    return attrs_map_cache_;
}

std::string Context::unit_hash(const std::string& unit_type) {
    auto it = hashes_.find(unit_type);
    if (it != hashes_.end()) {
        return it->second;
    }

    auto unit_it = units_.find(unit_type);
    if (unit_it == units_.end()) {
        hashes_[unit_type] = "";
        return "";
    }

    std::string hashed = hash_unit(unit_it->second);
    hashes_[unit_type] = hashed;
    return hashed;
}

void Context::check_not_finalized() const {
    if (finalized_) {
        throw ContextFinalizedException();
    }
    if (finalizing_) {
        throw ContextFinalizingException();
    }
}

void Context::check_ready(bool expect_not_finalized) {
    // A failed load leaves the context usable with empty data, so only a
    // pending load is "not ready". is_ready() picks up a completed load future.
    if (!is_ready() && !failed_) {
        throw ContextNotReadyException();
    }

    if (expect_not_finalized) {
        check_not_finalized();
    }
}

void Context::emit_event(const std::string& type, const nlohmann::json& data) {
    if (event_handler_) {
        // Logging is a side effect: an exception from a user logger must not
        // fail initialization, turn a delivered publish into a failure, or
        // abort the operation that emitted the event.
        try {
            event_handler_->handle_event(*this, type, data);
        } catch (...) {
        }
    }
}

} // namespace absmartly
