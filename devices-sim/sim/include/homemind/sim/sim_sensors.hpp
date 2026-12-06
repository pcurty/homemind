#pragma once
// Simulated sensors: they implement the portable core::ISensor interface but read their physical
// quantity from the House model instead of from hardware. Swapping one of them for a real driver
// does not change anything downstream (same topic, same payload).

#include <cstdint>
#include <string>

#include "homemind/core/isensor.hpp"
#include "homemind/core/measurement.hpp"
#include "homemind/sim/house.hpp"

namespace homemind::sim {

/// Temperature probe (DHT22-like: ±0.1-0.2 °C noise, 0.1 °C resolution).
class SimTemperatureSensor final : public core::SensorBase {
public:
    struct Params {
        double noise_std_c{0.1};
        double resolution_c{0.1};
        core::PublishPolicy policy{60'000, false};
    };

    SimTemperatureSensor(std::string device_id, std::string topic, const RoomState& room, Params params,
                         std::uint32_t seed)
        : SensorBase(std::move(device_id), std::move(topic), "°C", params.policy),
          room_(room),
          params_(params),
          noise_(params.noise_std_c, seed) {}

protected:
    core::Value measure(std::int64_t /*now_ms*/) override {
        return core::quantize(room_.temperature_c + noise_(), params_.resolution_c);
    }

private:
    const RoomState& room_;
    Params params_;
    core::GaussianNoise noise_;
};

/// PIR motion detector: publishes on every state change plus a periodic heartbeat.
class SimMotionSensor final : public core::SensorBase {
public:
    SimMotionSensor(std::string device_id, std::string topic, const RoomState& room,
                    core::PublishPolicy policy = {300'000, true})
        : SensorBase(std::move(device_id), std::move(topic), "bool", policy), room_(room) {}

protected:
    core::Value measure(std::int64_t /*now_ms*/) override { return room_.motion; }

private:
    const RoomState& room_;
};

}  // namespace homemind::sim
