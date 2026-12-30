#include "publish_batches.h"

#include <algorithm>
#include <exception>

namespace absmartly::internal {

namespace {

constexpr size_t target_bytes = 9 * 1024 * 1024;
constexpr size_t max_bytes = 10 * 1024 * 1024;
constexpr size_t max_messages = 9000;

template <class T>
void retain_pending(std::vector<T>& events, const std::vector<bool>& accepted, size_t offset) {
    size_t kept = 0;
    for (size_t i = 0; i < events.size(); ++i) {
        if (accepted[offset + i]) continue;
        if (kept != i) events[kept] = std::move(events[i]);
        ++kept;
    }
    events.resize(kept);
}

}

void publish_batches(ContextPublisher& publisher, PublishEvent& event) {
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
    try {
        for (size_t start = 0; start < total;) {
            batch.exposures.clear();
            batch.goals.clear();
            size_t bytes = envelope;
            size_t end = start;
            while (end < total && end - start < batch_limit) {
                const bool exposure = end < exposures;
                const size_t item_size = exposure ? nlohmann::json(event.exposures[end]).dump().size()
                                                  : nlohmann::json(event.goals[end - exposures]).dump().size();
                const size_t next = bytes + item_size + (end != start && end != exposures);
                if (end != start && next > target_bytes) break;
                bytes = next;
                ++end;
            }

            if (bytes > max_bytes) {
                failure = std::make_exception_ptr(PayloadTooLarge("Publish event exceeds the collector size limit"));
                start = end;
                continue;
            }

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
                if (rejected) batch_limit = limit;
                rejected = 0;
            } catch (const PayloadTooLarge&) {
                if (end - start > 1) {
                    batch_limit = (end - start + 1) / 2;
                    continue;
                }
                failure = std::current_exception();
                if (++rejected >= 2) throw;
            }
            start = end;
        }
        if (failure) std::rethrow_exception(failure);
    } catch (...) {
        retain_pending(event.exposures, accepted, 0);
        retain_pending(event.goals, accepted, exposures);
        throw;
    }
}

}
