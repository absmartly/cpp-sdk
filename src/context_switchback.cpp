// Switchback experiments in a Context: a port of java-sdk Context's switchback branch (R33,
// SWITCHBACK.md). A switchback's assignments live in SwitchbackState, one slot per period, never
// in assignments_.
#include "absmartly/context.h"
#include "clock.h"
#include "switchback_state.h"

#include <algorithm>

namespace absmartly {

using internal::NO_SWITCHBACK_PERIOD;
using internal::SwitchbackIndex;
using internal::SwitchbackServing;
using internal::SwitchbackSlot;
using internal::SwitchbackState;

namespace {

constexpr size_t RETAINED_PERIODS = 2;

bool is_switchback(const ExperimentData& experiment) {
    return experiment.randomizationType == "switchback";
}

// The unit an override with no serving unit is recorded under: the first linked type of a
// readable cluster map, otherwise the declared unitType the legacy path reads.
const std::string& fallback_unit_type(const SwitchbackIndex& switchback) {
    return switchback.sources.empty() ? switchback.unit_type : switchback.sources.front().type;
}

std::string audience_string(const nlohmann::json& audience) {
    if (audience.is_string()) return audience.get<std::string>();
    return audience.is_null() ? std::string() : audience.dump();
}

}

void SwitchbackState::release_retired() {
    for (const auto& [period, slot] : retired) assignments.erase(&slot.assignment);
    retired.clear();
    retired_assignments.clear();
}

std::map<std::string, std::shared_ptr<SwitchbackIndex>, std::less<>>
Context::index_switchbacks(const std::map<std::string, ExperimentIndex>& index) {
    std::map<std::string, std::shared_ptr<SwitchbackIndex>, std::less<>> result;
    for (const auto& [name, entry] : index) {
        if (!is_switchback(*entry.data)) continue;
        if (!switchbacks_) {
            switchbacks_ = std::make_shared<SwitchbackState>();
        }
        auto switchback = std::make_shared<SwitchbackIndex>(internal::make_switchback_index(*entry.data));
        // An unchanged identity keeps its generation, and so its slots; anything else, including a
        // definition that was removed or a unit experiment in the previous load, starts a new one.
        // index_ is still the one being replaced.
        // switchback_index_ holds exactly the switchbacks of index_, so a hit there has an index_ entry.
        const auto previous_switchback = switchback_index_.find(name);
        const bool kept = previous_switchback != switchback_index_.end() &&
                          switchback->same_identity(*entry.data, *previous_switchback->second,
                                                    *index_.find(name)->second.data);
        switchback->generation = kept ? previous_switchback->second->generation : ++switchbacks_->generation_counter;
        result.emplace(name, std::move(switchback));
    }
    return result;
}

// Whether this load serves the experiment as a switchback, without a name lookup: index_ and
// switchback_index_ are installed together, so the definition's own field decides.
bool Context::is_switchback_experiment(const ExperimentIndex& experiment) const {
    return !switchback_index_.empty() && is_switchback(*experiment.data);
}

const SwitchbackIndex* Context::switchback_index(const ExperimentIndex& experiment) const {
    // A unit experiment answers from its own data without a name lookup.
    if (switchback_index_.empty() || !is_switchback(*experiment.data)) return nullptr;
    ++switchback_lookups_;
    const auto it = switchback_by_entry_.find(&experiment);
    return it == switchback_by_entry_.end() ? nullptr : it->second;
}

std::map<const ExperimentIndex*, const SwitchbackIndex*> Context::switchback_entries(
    const std::map<std::string, ExperimentIndex>& index,
    const std::map<std::string, std::shared_ptr<SwitchbackIndex>, std::less<>>& switchback_index) {
    std::map<const ExperimentIndex*, const SwitchbackIndex*> entries;
    for (const auto& [name, switchback] : switchback_index) {
        entries.emplace(&index.find(name)->second, switchback.get());
    }
    return entries;
}

void Context::retire_replaced_switchbacks() {
    if (!switchbacks_) return;
    const bool in_call = call_depth_ != 0;
    for (const auto& [name, switchback] : switchback_index_) {
        (void)switchback;
        // A unit assignment cached under the name of what is now a switchback.
        const auto stale = assignments_.find(name);
        if (stale != assignments_.end()) {
            SwitchbackState::retire(assignments_, stale, switchbacks_->retired_assignments, in_call);
        }
    }
    for (auto epoch = switchbacks_->epochs.begin(); epoch != switchbacks_->epochs.end();) {
        if (switchback_index_.count(epoch->first)) {
            ++epoch;
            continue;
        }
        switchbacks_->drain(epoch->second, in_call);
        epoch = switchbacks_->epochs.erase(epoch);
    }
}

int Context::switchback_peek(const std::string& experiment_name) {
    std::optional<int64_t> now;
    return get_or_create_assignment(experiment_name, now).variant;
}

int Context::switchback_treatment(const std::string& experiment_name) {
    std::optional<int64_t> now;
    auto& assignment = get_or_create_assignment(experiment_name, now);
    // Read before the exposure logger runs: it may refresh or override, replacing this entry.
    const int variant = assignment.variant;
    if (!assignment.exposed) {
        expose(experiment_name, assignment, now);
    }
    return variant;
}

Assignment& Context::get_or_create_assignment(const std::string& experiment_name, std::optional<int64_t>& now) {
    const auto it = index_.find(experiment_name);
    return get_or_create_assignment(experiment_name, it != index_.end() ? &it->second : nullptr, now);
}

Assignment& Context::get_or_create_assignment(const std::string& experiment_name, const ExperimentIndex* experiment,
                                              std::optional<int64_t>& now) {
    if (experiment == nullptr) return get_or_create_assignment(experiment_name, experiment);
    if (const auto* switchback = switchback_index(*experiment)) {
        if (!now) now = internal::now_millis();
        return switchback_assignment(experiment_name, *experiment, *switchback, *now);
    }
    return get_or_create_assignment(experiment_name, experiment);
}

void Context::invalidate_absent_switchbacks() {
    if (!switchbacks_) return;
    // A switchback resolved before any linked unit was set is resolved again now that one may be.
    // One without an override never published anything, so it goes even when exposed.
    for (auto& [name, epoch] : switchbacks_->epochs) {
        auto& slots = epoch.slots;
        for (auto it = slots.begin(); it != slots.end();) {
            const auto& slot = it->second;
            const auto next = std::next(it);
            // An exposed override is kept: it already published, and the override still wins.
            if (slot.serving.status == SwitchbackServing::Status::Absent &&
                !(slot.assignment.overridden && slot.assignment.exposed)) {
                switchbacks_->drop(slots, it, call_depth_ != 0);
            }
            it = next;
        }
    }
}

// The Collector's ContextAPI.switchbackServing at `now`. Sources are walked in declared order; the
// first linked unit whose path gives a cluster key serves, and a later different key is a
// disagreement. Only attributes set by the user at or before now are read, the latest setAt first.
static SwitchbackServing read_serving(const SwitchbackIndex& switchback, const std::map<std::string, nlohmann::json>& units,
                                      const std::vector<Attribute>& attrs, int64_t now) {
    SwitchbackServing serving;
    if (switchback.sources.empty()) {
        // The declared unitType only identifies an ineligible control response.
        if (!switchback.unit_type.empty() && units.count(switchback.unit_type) > 0) {
            serving.status = SwitchbackServing::Status::Ineligible;
            serving.unit_type = switchback.unit_type;
        }
        return serving;
    }

    const std::string* first = nullptr;
    const std::string* serving_type = nullptr;
    std::optional<std::string> key;
    bool disagreement = false;
    for (const auto& source : switchback.sources) {
        const auto& type = source.type;
        if (units.count(type) == 0) continue;
        if (first == nullptr) first = &type;

        const auto& path = source.path;
        const Attribute* latest = nullptr;
        for (const auto& attr : attrs) {
            if (attr.setAt <= now && internal::java_trim(attr.name) == path.root_key() &&
                (latest == nullptr || attr.setAt >= latest->setAt)) {
                latest = &attr;
            }
        }
        const nlohmann::json* value = latest ? path.resolve_attribute(latest->value) : nullptr;
        auto normalized = value ? internal::normalize_cluster_key(*value) : std::nullopt;
        if (!normalized) continue;
        if (!key) {
            key = std::move(normalized);
            serving_type = &type;
        } else if (*key != *normalized) {
            disagreement = true;
        }
    }

    if (first == nullptr) return serving;
    if (!key || disagreement || !switchback.allowed(*key)) {
        serving.status = SwitchbackServing::Status::Ineligible;
        serving.unit_type = *first;
        return serving;
    }
    serving.status = SwitchbackServing::Status::Eligible;
    serving.unit_type = *serving_type;
    serving.cluster_key = std::move(*key);
    return serving;
}

// A resolution stamps the audience only once it reaches it; bypassed paths leave zero.
bool Context::audience_consulted(const internal::SwitchbackSlot& slot) {
    return slot.audience_data_seq != 0;
}

Assignment& Context::switchback_assignment(const std::string& experiment_name, const ExperimentIndex& experiment,
                                           const SwitchbackIndex& switchback,
                                           int64_t now) {
    const auto& data = *experiment.data;
    const int64_t period = switchback.period(now);

    auto& epoch = switchbacks_->epochs[experiment_name];
    if (epoch.generation != switchback.generation) {
        switchbacks_->drain(epoch, call_depth_ != 0);
        epoch.generation = switchback.generation;
    }
    auto& slots = epoch.slots;

    const auto custom_it = cassignments_.find(experiment_name);
    const std::optional<int> custom =
        custom_it != cassignments_.end() ? std::optional<int>(custom_it->second) : std::nullopt;
    const auto override_it = overrides_.find(experiment_name);

    auto cached = slots.find(period);
    if (cached != slots.end()) {
        auto& slot = cached->second;
        auto& existing = slot.assignment;
        if (override_it != overrides_.end()) {
            if (existing.overridden && existing.variant == override_it->second) {
                return existing;
            }
        } else if (!existing.overridden && (existing.rule_override || custom == slot.custom)) {
            // Rules are consulted only for an eligible cluster, so they cannot make another slot stale.
            const bool rules_current = slot.serving.status != SwitchbackServing::Status::Eligible ||
                                       rule_matches(experiment, existing);
            // A refresh that changes or removes the audience re-resolves the slot only when the
            // unit's audience result flips, so a cached mismatch never outlives the audience that
            // produced it and an edit that changes nothing exposes nothing again. A slot that
            // never consulted the audience keeps no text and never reads it, so a malformed one
            // cannot throw here.
            bool audience_current = true;
            if (slot.audience_data_seq != data_seq_ && audience_consulted(slot)) {
                // A decoded audience is a string, compared in place; an object is serialized once
                // and that text is evaluated and kept.
                std::string object_text;
                const std::string* text = &object_text;
                if (data.audience.is_string()) {
                    text = &data.audience.get_ref<const std::string&>();
                } else {
                    object_text = audience_string(data.audience);
                }
                const bool changed = *text != slot.audience;
                if (changed) {
                    audience_current = audience_mismatch_for(*text) == existing.audience_mismatch;
                    // That evaluation used the current attributes: the check below need not repeat it.
                    if (audience_current) existing.attrs_seq = attrs_seq_;
                }
                if (audience_current) {
                    // Not a conditional expression: its const prvalue would copy instead of move. The
                    // `changed` guards only skip re-storing text the slot already holds.
                    if (changed && text == &object_text) {
                        slot.audience = std::move(object_text);
                    } else if (changed) {
                        slot.audience = *text;
                    }
                    slot.audience_data_seq = data_seq_;
                }
            }
            // audienceStrict decides the arm only where the unit mismatched the audience it was
            // resolved against (a rule winner never evaluates it), so a strictness edit keeps
            // every other slot and its exposure. A strict mismatch serves control, so the edit
            // keeps the slot when the other definition serves control too: a lenient mismatch
            // already on 0 made strict (an ineligible one included), or a strict mismatch whose
            // recorded lenient arm is 0.
            const bool strictness_current =
                data.audienceStrict == slot.audience_strict || !existing.audience_mismatch ||
                (slot.audience_strict ? slot.lenient_variant == existing.variant : existing.variant == 0);
            if (data.id == existing.id && data.iteration == existing.iteration &&
                data.fullOnVariant == existing.full_on_variant && data.trafficSplit == existing.traffic_split &&
                strictness_current && audience_current && rules_current &&
                audience_still_matches(slot.audience, existing)) {
                existing.attrs_seq = attrs_seq_;
                return existing;
            }
        }
    }

    SwitchbackSlot slot;
    slot.custom = custom;
    slot.audience_strict = data.audienceStrict;
    // Within a slot the serving unit and cluster key are read once: a slot rebuilt in the same
    // epoch keeps them, unless no linked unit was set then.
    if (cached != slots.end() && cached->second.serving.status != SwitchbackServing::Status::Absent) {
        slot.serving = cached->second.serving;
    } else {
        slot.serving = read_serving(switchback, units_, attrs_, now);
    }
    const auto& serving = slot.serving;
    auto& assignment = slot.assignment;
    assignment.id = data.id;
    assignment.iteration = data.iteration;
    assignment.traffic_split = data.trafficSplit;
    assignment.full_on_variant = data.fullOnVariant;
    assignment.attrs_seq = attrs_seq_;
    assignment.rule_key = data.assignmentRules;
    assignment.rule_data_seq = data_seq_;

    if (override_it != overrides_.end()) {
        assignment.unit_type = serving.unit_type.empty() ? fallback_unit_type(switchback) : serving.unit_type;
        assignment.overridden = true;
        assignment.variant = override_it->second;
    } else {
        resolve_switchback(slot, experiment, switchback, period);
    }

    if (assignment.variant >= 0 && static_cast<size_t>(assignment.variant) < experiment.variables.size()) {
        assignment.variables = experiment.variables[static_cast<size_t>(assignment.variant)];
        assignment.has_variables = true;
    }
    assignment.exposed = slot.silent;

    if (cached != slots.end()) {
        switchbacks_->drop(slots, cached, call_depth_ != 0);
    }
    auto& installed = slots.emplace(period, std::move(slot)).first->second;
    switchbacks_->assignments.insert(&installed.assignment);

    if (period != NO_SWITCHBACK_PERIOD) {
        // At most RETAINED_PERIODS periods are kept; the lowest index other than this one goes, so
        // the slot just installed always survives. Retention is by index, not recency. The slot
        // without a period sorts first (NO_SWITCHBACK_PERIOD is INT64_MIN) and is not counted.
        const auto periods = [&slots] { return slots.size() - slots.count(NO_SWITCHBACK_PERIOD); };
        while (periods() > RETAINED_PERIODS) {
            auto evicted = slots.upper_bound(NO_SWITCHBACK_PERIOD);
            if (evicted->first == period) ++evicted;
            switchbacks_->drop(slots, evicted, call_depth_ != 0);
        }
    }
    return installed.assignment;
}

// The Collector's assignExperiment order for a switchback: the serving resolution decides whether
// it applies and under which unit; for an eligible cluster, assignment rules (a split rule
// randomises over the serving unit), the audience, full-on, traffic (sticky on the serving unit's
// hash), then the custom assignment and the draw over the raw cluster key. Only the draw needs a
// period: before the anchor or with an unservable schedule the result is a silent control.
// The variant the same eligible slot serves when its audience is not strict: full-on, nothing
// before the anchor, the traffic miss's control, a custom assignment, then the draw.
int Context::lenient_switchback_variant(const SwitchbackSlot& slot, const ExperimentIndex& experiment,
                                        const SwitchbackIndex& switchback, int64_t period) {
    const auto& data = *experiment.data;
    if (data.fullOnVariant != 0) return data.fullOnVariant;
    if (period == NO_SWITCHBACK_PERIOD) return 0;
    const std::string& unit_type = slot.assignment.unit_type;
    const auto assigner_it = assigners_.try_emplace(unit_type, unit_hash(unit_type)).first;
    if (assigner_it->second.assign_holdout(data.trafficSplit, data.trafficSeedHi, data.trafficSeedLo) != 1) return 0;
    if (slot.custom) return *slot.custom;
    return assign_switchback(slot.serving.cluster_key, period, switchback.seed, switchback.arm_count);
}

void Context::resolve_switchback(SwitchbackSlot& slot, const ExperimentIndex& experiment,
                                 const SwitchbackIndex& switchback, int64_t period) {
    const auto& data = *experiment.data;
    const auto& serving = slot.serving;
    auto& assignment = slot.assignment;
    assignment.variant = 0;

    if (serving.status == SwitchbackServing::Status::Absent) {
        // No linked unit: the experiment does not apply, like an unset unit type.
        assignment.unit_type = fallback_unit_type(switchback);
        assignment.eligible = false;
        slot.silent = true;
        return;
    }
    assignment.unit_type = serving.unit_type;
    assignment.assigned = true;
    if (serving.status == SwitchbackServing::Status::Ineligible) {
        assignment.eligible = false;
        slot.silent = true;
        return;
    }

    if (auto rule = resolve_rule(experiment, assignment.unit_type, false)) {
        // Recorded like a unit experiment's rule win: ruleOverride set, not assigned.
        assignment.assigned = false;
        assignment.rule_override = true;
        assignment.rule_missing_unit = rule->missing_unit;
        assignment.variant = rule->variant;
        return;
    }

    // Serialized once: evaluated now and kept for the cache's refresh and attribute checks.
    slot.audience = audience_string(data.audience);
    slot.audience_data_seq = data_seq_;
    assignment.audience_mismatch = audience_mismatch_for(slot.audience);
    if (data.audienceStrict && assignment.audience_mismatch) {
        // Recorded like a unit experiment's strict mismatch: control, not assigned. The arm a
        // lenient definition would serve is kept, so a later strictness-only refresh that cannot
        // change the arm exposes nothing again.
        assignment.assigned = false;
        slot.lenient_variant = lenient_switchback_variant(slot, experiment, switchback, period);
        return;
    }
    if (data.fullOnVariant != 0) {
        assignment.variant = data.fullOnVariant;
        assignment.full_on = true;
        return;
    }
    if (period == NO_SWITCHBACK_PERIOD) {
        // Before the anchor or an unservable schedule: no draw, and no exposure (an SDK choice).
        assignment.eligible = false;
        slot.silent = true;
        return;
    }

    const std::string hashed = unit_hash(assignment.unit_type);
    const auto assigner_it = assigners_.try_emplace(assignment.unit_type, hashed).first;
    // The reference scale (1/0xffffffff, as java-sdk and the Collector), not assign()'s 1/2^32,
    // so a hash on a bucket boundary is admitted as the Collector admits it.
    if (assigner_it->second.assign_holdout(data.trafficSplit, data.trafficSeedHi, data.trafficSeedLo) != 1) {
        // A traffic miss on an eligible cluster is recorded, as for a unit experiment.
        assignment.eligible = false;
        return;
    }
    if (slot.custom) {
        assignment.variant = *slot.custom;
        assignment.custom = true;
        return;
    }
    assignment.variant = assign_switchback(serving.cluster_key, period, switchback.seed, switchback.arm_count);
}

}
