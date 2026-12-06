// Physical models: outdoor curve and room thermal behaviour.
#include <cmath>
#include <numbers>

#include "homemind/sim/outdoor.hpp"
#include "homemind/sim/thermal.hpp"
#include "homemind/sim/time_utils.hpp"

namespace homemind::sim {

double SyntheticOutdoor::temperature_c(std::int64_t ts_ms) const {
    const double hour = local_hour(ts_ms, p_.utc_offset_h);
    const double phase = 2.0 * std::numbers::pi * (hour - p_.peak_hour) / 24.0;
    return p_.mean_c + p_.amplitude_c * std::cos(phase);
}

bool Thermostat::update(double temperature_c) {
    const double half = hysteresis_c_ / 2.0;
    if (heating_ && temperature_c >= setpoint_c_ + half) {
        heating_ = false;
    } else if (!heating_ && temperature_c <= setpoint_c_ - half) {
        heating_ = true;
    }
    return heating_;
}

double thermal_step(double temperature_c, double outdoor_c, bool heater_on, double extra_gain_c_per_h,
                    const ThermalParams& params, double dt_s) {
    if (dt_s <= 0.0 || params.tau_h <= 0.0) {
        return temperature_c;
    }
    const double gain = (heater_on ? params.heat_rate_c_per_h : 0.0) + extra_gain_c_per_h;
    // Equilibrium temperature for constant inputs, then exponential relaxation toward it.
    const double equilibrium = outdoor_c + params.tau_h * gain;
    const double decay = std::exp(-(dt_s / 3600.0) / params.tau_h);
    return equilibrium + (temperature_c - equilibrium) * decay;
}

}  // namespace homemind::sim
