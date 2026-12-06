#include "homemind/core/isensor.hpp"

#include <utility>

namespace homemind::core {

SensorBase::SensorBase(std::string device_id, std::string topic, std::string unit,
                       PublishPolicy policy)
    : device_id_(std::move(device_id)),
      topic_(std::move(topic)),
      unit_(std::move(unit)),
      policy_(policy) {}

std::optional<Reading> SensorBase::poll(std::int64_t now_ms) {
    const bool period_elapsed =
        !last_publish_ms_ || (now_ms - *last_publish_ms_) >= policy_.period_ms;

    // Periodic-only sensors are not sampled between publications: like real firmware, they sleep.
    if (!period_elapsed && !policy_.on_change) {
        return std::nullopt;
    }

    Value value = measure(now_ms);
    const bool changed = !last_value_ || *last_value_ != value;
    if (!period_elapsed && !changed) {
        return std::nullopt;
    }

    last_publish_ms_ = now_ms;
    last_value_ = value;
    return Reading{device_id_, now_ms, value, unit_};
}

}  // namespace homemind::core
