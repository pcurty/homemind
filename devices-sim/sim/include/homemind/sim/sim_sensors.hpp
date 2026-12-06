#pragma once

// Simulated sensors implement the portable core::ISensor interface but read their physical quantity from
// the House model instead of from hardware. Swapping one of them for a real driver does not change anything
// downstream (same topic, same payload).

#include <cstdint>
#include <functional>
#include <string>
#include <utility>

#include "homemind/core/isensor.hpp"
#include "homemind/core/measurement.hpp"

namespace homemind::sim {

/// Analog probe: true value + Gaussian noise, quantized to the sensor resolution.
class SimAnalogSensor final : public core::SensorBase {
public:
    struct Params {
        double noise_std{0.1};
        double resolution{0.1};
        core::PublishPolicy policy{60'000, false};
    };

    SimAnalogSensor(std::string device_id, std::string topic, std::string unit, std::function<double()> source,
                    Params params, std::uint32_t seed)
        : SensorBase(std::move(device_id), std::move(topic), std::move(unit), params.policy),
          source_(std::move(source)),
          params_(params),
          noise_(params.noise_std, seed) {}

protected:
    core::Value measure(std::int64_t) override { return core::quantize(source_() + noise_(), params_.resolution); }

private:
    std::function<double()> source_;
    Params params_;
    core::GaussianNoise noise_;
};

/// Binary sensor (PIR, reed switch, relay state): publishes on every change plus a periodic heartbeat.
class SimBinarySensor final : public core::SensorBase {
public:
    SimBinarySensor(std::string device_id, std::string topic, std::function<bool()> source,
                    core::PublishPolicy policy = {300'000, true})
        : SensorBase(std::move(device_id), std::move(topic), "bool", policy), source_(std::move(source)) {}

protected:
    core::Value measure(std::int64_t) override { return source_(); }

private:
    std::function<bool()> source_;
};

}
