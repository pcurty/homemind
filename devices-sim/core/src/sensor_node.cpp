#include "homemind/core/sensor_node.hpp"

namespace homemind::core {

std::size_t SensorNode::poll(std::int64_t now_ms) {
    std::size_t sent = 0;
    for (auto& sensor : sensors_) {
        auto reading = sensor->poll(now_ms);
        if (!reading) {
            continue;
        }
        // A real device without connectivity loses its QoS 0 readings too: no unbounded buffering.
        if (transport_.publish(sensor->topic(), to_json(*reading))) {
            ++stats_.published;
            ++sent;
        } else {
            ++stats_.dropped;
        }
    }
    return sent;
}

}  // namespace homemind::core
