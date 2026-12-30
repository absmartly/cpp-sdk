#pragma once

#include <absmartly/client.h>
#include <absmartly/context_publisher.h>
#include <stdexcept>
#include <utility>

namespace absmartly::internal {

class PayloadTooLarge : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

void publish_pending(ContextPublisher& publisher, PublishEvent& event, PublishEvent& confirmed,
                     std::pair<size_t, size_t>& deferred);

void publish_batches(Client& client, PublishEvent& event, PublishEvent& confirmed,
                     std::pair<size_t, size_t>& deferred);

}
