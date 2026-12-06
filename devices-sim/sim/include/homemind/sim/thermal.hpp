#pragma once
// Lumped thermal model of a room ("1R1C" model) and an on/off thermostat with hysteresis.
//
//   dT/dt = (T_out - T) / tau  +  heater_on * heat_rate  +  extra_gain
//
//   tau         [h]     thermal time constant (insulation x thermal mass): how fast the room drifts
//                       toward the outdoor temperature when nothing heats it.
//   heat_rate   [°C/h]  temperature rise provided by the radiator at full power.
//   extra_gain  [°C/h]  other heat sources (people, cooking...) — used from phase 2.
//
// With constant inputs over a step the ODE has an exact solution, so we integrate it exactly:
// stable for any step size, which matters at x600 time acceleration.

namespace homemind::sim {

class Thermostat {
public:
    Thermostat(double setpoint_c, double hysteresis_c)
        : setpoint_c_(setpoint_c), hysteresis_c_(hysteresis_c) {}

    /// Updates the relay state from the measured temperature and returns it.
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

struct ThermalParams {
    double tau_h{10.0};
    double heat_rate_c_per_h{3.0};
};

/// Advances a room temperature by `dt_s` seconds and returns the new temperature.
[[nodiscard]] double thermal_step(double temperature_c, double outdoor_c, bool heater_on,
                                  double extra_gain_c_per_h, const ThermalParams& params, double dt_s);

}  // namespace homemind::sim
