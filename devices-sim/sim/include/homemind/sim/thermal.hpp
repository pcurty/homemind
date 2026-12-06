#pragma once

namespace homemind::sim {

class Thermostat {
public:
    Thermostat(double setpoint_c, double hysteresis_c)
        : setpoint_c_(setpoint_c), hysteresis_c_(hysteresis_c) {}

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

[[nodiscard]] double thermal_step(double temperature_c, double outdoor_c, bool heater_on,
                                  double extra_gain_c_per_h, const ThermalParams& params, double dt_s);

}
