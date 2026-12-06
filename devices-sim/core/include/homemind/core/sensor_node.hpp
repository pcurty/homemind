#pragma once
// A "node" = one microcontroller: a set of sensors sharing one transport.
//
// PORTABLE: this is the main loop body an ESP32 firmware would call from loop() / a FreeRTOS task.

#include <cstdint>
#include <memory>
#include <vector>

#include "homemind/core/isensor.hpp"
#include "homemind/core/itransport.hpp"

namespace homemind::core {

struct NodeStats {
    std::uint64_t published{0};
    std::uint64_t dropped{0};  ///< Readings lost because the transport refused them (QoS 0 semantics).
};

class SensorNode {
public:
    explicit SensorNode(ITransport& transport) : transport_(transport) {}

    void add_sensor(std::unique_ptr<ISensor> sensor) { sensors_.push_back(std::move(sensor)); }

    /// Polls every sensor once and publishes the readings that are due.
    /// Returns the number of messages successfully published during this call.
    std::size_t poll(std::int64_t now_ms);

    [[nodiscard]] const NodeStats& stats() const { return stats_; }
    [[nodiscard]] std::size_t sensor_count() const { return sensors_.size(); }

private:
    ITransport& transport_;
    std::vector<std::unique_ptr<ISensor>> sensors_;
    NodeStats stats_;
};

}  // namespace homemind::core
