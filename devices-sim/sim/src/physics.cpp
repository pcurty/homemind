#include "homemind/sim/physics.hpp"

#include <algorithm>
#include <cmath>

namespace homemind::sim {

bool Thermostat::update(double temperature_c) {
    const double half = hysteresis_c_ / 2.0;

    if (heating_ && temperature_c >= setpoint_c_ + half) {
        heating_ = false;
    } else if (!heating_ && temperature_c <= setpoint_c_ - half) {
        heating_ = true;
    }

    return heating_;
}

double relax(double value, double equilibrium, double tau_h, double dt_s) {
    if (dt_s <= 0.0 || tau_h <= 0.0) {
        return value;
    }

    return equilibrium + (value - equilibrium) * std::exp(-(dt_s / 3600.0) / tau_h);
}

double thermal_step(double temperature_c, double outdoor_c, double heat_kw, double tau_h, double c_per_kwh,
                    double dt_s) {
    return relax(temperature_c, outdoor_c + tau_h * c_per_kwh * heat_kw, tau_h, dt_s);
}

double saturation_vapour_density(double temperature_c) {
    const double es_hpa = 6.112 * std::exp(17.62 * temperature_c / (243.12 + temperature_c));

    return 216.7 * es_hpa / (273.15 + temperature_c);
}

double relative_humidity(double vapour_g_m3, double temperature_c) {
    return std::clamp(100.0 * vapour_g_m3 / saturation_vapour_density(temperature_c), 0.0, 100.0);
}

double vapour_density(double relative_humidity_pct, double temperature_c) {
    return relative_humidity_pct / 100.0 * saturation_vapour_density(temperature_c);
}

double humidity_step(double vapour_g_m3, double outdoor_vapour_g_m3, double source_g_per_h, double volume_m3,
                     double tau_vent_h, double dt_s) {
    const double equilibrium = outdoor_vapour_g_m3 + tau_vent_h * source_g_per_h / std::max(volume_m3, 1.0);

    return relax(vapour_g_m3, equilibrium, tau_vent_h, dt_s);
}

}
