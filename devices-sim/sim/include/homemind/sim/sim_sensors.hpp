#pragma once

#include <cstdint>
#include <string>

#include "homemind/core/isensor.hpp"
#include "homemind/core/measurement.hpp"
#include "homemind/sim/house.hpp"

namespace homemind::sim {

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
    core::Value measure(std::int64_t) override {
        return core::quantize(room_.temperature_c + noise_(), params_.resolution_c);
    }

private:
    const RoomState& room_;
    Params params_;
    core::GaussianNoise noise_;
};

class SimMotionSensor final : public core::SensorBase {
public:
    SimMotionSensor(std::string device_id, std::string topic, const RoomState& room,
                    core::PublishPolicy policy = {300'000, true})
        : SensorBase(std::move(device_id), std::move(topic), "bool", policy), room_(room) {}

protected:
    core::Value measure(std::int64_t) override { return room_.motion; }

private:
    const RoomState& room_;
};

}
