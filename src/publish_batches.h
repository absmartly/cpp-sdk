#pragma once

#include <absmartly/context_publisher.h>
#include <stdexcept>
#include <utility>

namespace absmartly::internal {

struct DeferredPublish;

class PayloadTooLarge : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

void publish_batches(ContextPublisher& publisher, PublishEvent& event, PublishEvent& confirmed,
                     DeferredPublish& deferred);

}
