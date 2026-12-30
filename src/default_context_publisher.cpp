#include "absmartly/default_context_publisher.h"

#include "publish_batches.h"

#include <stdexcept>

namespace absmartly {

namespace {

struct PendingPublish {
    ContextPublisher& publisher;
    PublishEvent& event;
    PublishEvent& confirmed;
    std::pair<size_t, size_t>& deferred;
    static thread_local PendingPublish* current;
    PendingPublish* previous = std::exchange(current, this);

    ~PendingPublish() { current = previous; }
};

thread_local PendingPublish* PendingPublish::current = nullptr;

}

void internal::publish_pending(ContextPublisher& publisher, PublishEvent& event, PublishEvent& confirmed,
                               std::pair<size_t, size_t>& deferred) {
    PendingPublish pending{publisher, event, confirmed, deferred};
    auto future = publisher.publish(event);
    if (future.valid()) future.get();
}

DefaultContextPublisher::DefaultContextPublisher(std::shared_ptr<Client> client)
    : client_(std::move(client)) {
    if (!client_) {
        throw std::invalid_argument("client must not be null");
    }
}

std::future<void> DefaultContextPublisher::publish(const PublishEvent& event) {
    auto pending = PendingPublish::current;
    if (!pending || &pending->publisher != this || &pending->event != &event) {
        return client_->publish(event);
    }
    std::promise<void> done;
    internal::publish_batches(*client_, pending->event, pending->confirmed, pending->deferred);
    done.set_value();
    return done.get_future();
}

} // namespace absmartly
