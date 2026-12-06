#pragma once
// Abstract sensor, plus a reusable base class implementing the usual firmware publishing policy.
//
// PORTABLE: standard library only. A simulated sensor (devices-sim/sim) and a real one (e.g. a DHT22
// driver on an ESP32) implement the same interface, so the rest of the pipeline cannot tell them apart.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "homemind/core/reading.hpp"

namespace homemind::core {

class ISensor {
public:
    virtual ~ISensor() = default;

    /// Hardware-like identifier, e.g. "esp32-kitchen-01".
    [[nodiscard]] virtual std::string_view device_id() const = 0;

    /// Full MQTT topic, e.g. "home/kitchen/temperature".
    [[nodiscard]] virtual std::string_view topic() const = 0;

    /// Called frequently by the node loop. Returns a reading when one must be published at `now_ms`
    /// (period elapsed, or state change for event-driven sensors), std::nullopt otherwise.
    virtual std::optional<Reading> poll(std::int64_t now_ms) = 0;
};

/// Publishing policy shared by most sensors.
struct PublishPolicy {
    std::int64_t period_ms{60'000};  ///< Heartbeat: publish at least this often.
    bool on_change{false};           ///< Also publish immediately when the value changes (binary sensors).
};

/// Base class handling ids, topic and publishing policy. Subclasses only implement `measure()`,
/// which is exactly the part that differs between a simulated and a physical sensor.
class SensorBase : public ISensor {
public:
    SensorBase(std::string device_id, std::string topic, std::string unit, PublishPolicy policy);

    [[nodiscard]] std::string_view device_id() const override { return device_id_; }
    [[nodiscard]] std::string_view topic() const override { return topic_; }
    [[nodiscard]] std::string_view unit() const { return unit_; }

    std::optional<Reading> poll(std::int64_t now_ms) final;

protected:
    /// Reads the current value from the hardware (or from the simulation model).
    virtual Value measure(std::int64_t now_ms) = 0;

private:
    std::string device_id_;
    std::string topic_;
    std::string unit_;
    PublishPolicy policy_;
    std::optional<std::int64_t> last_publish_ms_;
    std::optional<Value> last_value_;
};

}  // namespace homemind::core
