#pragma once

// Lumped room models ("1R1C"). Both quantities relax exponentially toward an equilibrium:
//
//   temperature:  dT/dt = (T_out - T) / tau  +  k * P          tau [h], k [°C/h per kW], P [kW]
//   vapour:       dw/dt = (w_out - w) / tau_v  +  S / V         w [g/m³], S [g/h], V [m³]
//
// With inputs held constant over a step the ODE has an exact solution, so we integrate it exactly:
// stable for any step size, which matters at x600 time acceleration.

namespace homemind::sim {

class Thermostat {
public:
    Thermostat(double setpoint_c, double hysteresis_c) : setpoint_c_(setpoint_c), hysteresis_c_(hysteresis_c) {}

    /// Heats when T <= setpoint - h/2, stops when T >= setpoint + h/2, keeps its state in between.
    bool update(double temperature_c);

    void set_setpoint(double setpoint_c) { setpoint_c_ = setpoint_c; }
    [[nodiscard]] double setpoint() const { return setpoint_c_; }
    [[nodiscard]] double hysteresis() const { return hysteresis_c_; }
    [[nodiscard]] bool is_heating() const { return heating_; }

private:
    double setpoint_c_;
    double hysteresis_c_;
    bool heating_{false};
};

/// Exponential relaxation of `value` toward `equilibrium` with time constant `tau_h`, over `dt_s` seconds.
[[nodiscard]] double relax(double value, double equilibrium, double tau_h, double dt_s);

[[nodiscard]] double thermal_step(double temperature_c, double outdoor_c, double heat_kw, double tau_h,
                                  double c_per_kwh, double dt_s);

/// Saturation water-vapour density in g/m³ (Magnus formula, valid for -45..60 °C).
[[nodiscard]] double saturation_vapour_density(double temperature_c);
[[nodiscard]] double relative_humidity(double vapour_g_m3, double temperature_c);
[[nodiscard]] double vapour_density(double relative_humidity_pct, double temperature_c);

[[nodiscard]] double humidity_step(double vapour_g_m3, double outdoor_vapour_g_m3, double source_g_per_h,
                                   double volume_m3, double tau_vent_h, double dt_s);

}
