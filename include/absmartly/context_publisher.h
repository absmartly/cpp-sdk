#pragma once

#include <absmartly/models.h>
#include <future>

namespace absmartly {

class ContextPublisher {
public:
    virtual ~ContextPublisher() = default;
    virtual std::future<void> publish(const PublishEvent& event) = 0;

private:
    friend class SDK;
    friend class Context;
    bool batch_pending_ = false;
};

} // namespace absmartly
