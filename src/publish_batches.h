#pragma once

#include <absmartly/context_publisher.h>
#include <stdexcept>

namespace absmartly::internal {

class PayloadTooLarge : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

void publish_batches(ContextPublisher& publisher, PublishEvent& event);

}
