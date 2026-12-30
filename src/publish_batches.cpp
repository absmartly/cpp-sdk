#include "publish_batches.h"
#include "absmartly/context.h"

#include <algorithm>
#include <exception>

namespace absmartly::internal {

namespace {

constexpr size_t target_bytes = 9 * 1024 * 1024;
constexpr size_t max_bytes = 10 * 1024 * 1024;
constexpr size_t max_messages = 9000;
constexpr size_t max_attempts_with_recovery = 33;

template <class T>
void retain_pending(std::vector<T>& events, std::vector<T>& confirmed, const std::vector<bool>& accepted, size_t offset) {
    size_t kept = 0;
    for (size_t i = 0; i < events.size(); ++i) {
        if (accepted[offset + i]) {
            confirmed.push_back(std::move(events[i]));
            continue;
        }
        if (kept != i) events[kept] = std::move(events[i]);
        ++kept;
    }
    events.resize(kept);
}

}

void publish_batches(ContextPublisher& publisher, PublishEvent& event, PublishEvent& confirmed,
                     DeferredPublish& deferred) {
    const size_t exposures = event.exposures.size();
    const size_t total = exposures + event.goals.size();
    const size_t limit = std::max<size_t>(1, max_messages / std::max<size_t>(1, event.units.size()));
    PublishEvent batch{event.hashed, event.units, event.publishedAt, {}, {}, event.attributes};
    const size_t envelope = nlohmann::json(batch).dump().size();
    if (envelope >= max_bytes) throw PayloadTooLarge("Publish metadata exceeds the collector size limit");

    std::vector<bool> accepted(total);
    std::exception_ptr failure;
    size_t batch_limit = limit;
    size_t rejected = 0;
    std::exception_ptr remote_failure;
    size_t attempts = 0;
    auto send_range = [&](size_t start, size_t stop, bool retrying = false) {
        while (start < stop) {
            batch.exposures.clear();
            batch.goals.clear();
            size_t bytes = envelope;
            size_t end = start;
            while (end < stop && end - start < batch_limit) {
                const bool exposure = end < exposures;
                const size_t item_size = exposure ? nlohmann::json(event.exposures[end]).dump().size()
                                                  : nlohmann::json(event.goals[end - exposures]).dump().size();
                const size_t next = bytes + item_size + (end != start && end != exposures);
                if (end != start && next > target_bytes) break;
                bytes = next;
                ++end;
            }

            auto& queue = start < exposures ? deferred.exposures : deferred.goals;
            auto defer = [&] {
                if (!retrying) {
                    ++queue.count;
                    deferred.fresh_goals_first = start < exposures;
                } else if (queue.first < queue.end) {
                    ++queue.first;
                }
            };
            if (bytes > max_bytes) {
                defer();
                failure = std::make_exception_ptr(PayloadTooLarge("Publish event exceeds the collector size limit"));
                start = end;
                continue;
            }

            if (remote_failure && attempts >= max_attempts_with_recovery) std::rethrow_exception(remote_failure);
            ++attempts;
            if (start < exposures) {
                batch.exposures.assign(event.exposures.begin() + start, event.exposures.begin() + std::min(exposures, end));
            }
            if (end > exposures) {
                batch.goals.assign(event.goals.begin() + (std::max(start, exposures) - exposures),
                                   event.goals.begin() + (end - exposures));
            }
            try {
                publisher.publish(batch).get();
                std::fill(accepted.begin() + start, accepted.begin() + end, true);
                if (retrying) {
                    queue.count -= end - start;
                    if (queue.first < queue.end) queue.end -= end - start;
                } else if (remote_failure) {
                    deferred.fresh_goals_first = end <= exposures;
                }
                if (rejected) batch_limit = limit;
                rejected = 0;
            } catch (const PayloadTooLarge&) {
                remote_failure = std::current_exception();
                if (end - start > 1) {
                    batch_limit = (end - start + 1) / 2;
                    continue;
                }
                failure = remote_failure;
                defer();
                if (++rejected >= 2) throw;
            }
            if (retrying) deferred.retry_first = false;
            start = end;
        }
    };

    if (deferred.exposures.first == deferred.exposures.end && deferred.goals.first == deferred.goals.end) {
        deferred.exposures.restart();
        deferred.goals.restart();
    }
    const auto previous = deferred;
    const auto& exp = previous.exposures;
    const auto& goals = previous.goals;
    auto send_fresh = [&] {
        if (previous.fresh_goals_first) {
            send_range(exposures + goals.count, total);
            send_range(exp.count, exposures);
        } else if (goals.count) {
            send_range(exp.count, exposures);
            send_range(exposures + goals.count, total);
        } else {
            send_range(exp.count, total);
        }
    };
    auto retry_deferred = [&] {
        send_range(exp.first, exp.end, true);
        send_range(exposures + goals.first, exposures + goals.end, true);
        send_range(0, exp.first, true);
        send_range(exposures, exposures + goals.first, true);
        send_range(exp.end, exp.count, true);
        send_range(exposures + goals.end, exposures + goals.count, true);
    };
    deferred.retry_first = false;
    try {
        if (previous.retry_first) {
            retry_deferred();
            send_fresh();
        } else {
            deferred.retry_first = exp.count + goals.count > 0;
            send_fresh();
            retry_deferred();
        }
        if (failure) std::rethrow_exception(failure);
    } catch (...) {
        confirmed.hashed = batch.hashed;
        confirmed.publishedAt = batch.publishedAt;
        confirmed.units = std::move(batch.units);
        confirmed.attributes = std::move(batch.attributes);
        retain_pending(event.exposures, confirmed.exposures, accepted, 0);
        retain_pending(event.goals, confirmed.goals, accepted, exposures);
        throw;
    }
}

}
