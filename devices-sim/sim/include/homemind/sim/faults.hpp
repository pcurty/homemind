#pragma once

#include <memory>
#include <optional>
#include <utility>

#include "homemind/core/isensor.hpp"

namespace homemind::sim {

enum class SensorFault : std::uint8_t { None, Stuck, Silent };

/// Decorator injecting hardware faults into any sensor: a stuck sensor keeps repeating its last value
/// (frozen ADC, crashed driver), a silent one stops publishing (dead battery, Wi-Fi lost).
/// The wrapped sensor keeps being polled so that its own timing is unaffected when the fault clears.
class FaultableSensor final : public core::ISensor {
public:
    explicit FaultableSensor(std::unique_ptr<core::ISensor> inner) : inner_(std::move(inner)) {}

    [[nodiscard]] std::string_view device_id() const override { return inner_->device_id(); }
    [[nodiscard]] std::string_view topic() const override { return inner_->topic(); }

    std::optional<core::Reading> poll(std::int64_t now_ms) override {
        auto reading = inner_->poll(now_ms);

        if (!reading) {
            return std::nullopt;
        }

        switch (fault_) {
            case SensorFault::Silent: return std::nullopt;
            case SensorFault::Stuck:
                if (!frozen_) {
                    frozen_ = last_value_.value_or(reading->value);
                }

                reading->value = *frozen_;

                return reading;
            case SensorFault::None: break;
        }

        last_value_ = reading->value;

        return reading;
    }

    void set_fault(SensorFault fault) {
        fault_ = fault;
        if (fault != SensorFault::Stuck) {
            frozen_.reset();
        }
    }

    [[nodiscard]] SensorFault fault() const { return fault_; }

private:
    std::unique_ptr<core::ISensor> inner_;
    SensorFault fault_{SensorFault::None};
    std::optional<core::Value> last_value_;
    std::optional<core::Value> frozen_;
};

}
