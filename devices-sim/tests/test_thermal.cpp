#include <gtest/gtest.h>

#include "homemind/sim/outdoor.hpp"
#include "homemind/sim/thermal.hpp"
#include "homemind/sim/time_utils.hpp"

using namespace homemind::sim;

TEST(Thermal, RelaxesTowardOutdoorWithoutHeating) {
    const ThermalParams p{10.0, 3.0};
    // After exactly one time constant, 1/e of the initial gap remains.
    const double t = thermal_step(20.0, 0.0, false, 0.0, p, 10.0 * 3600.0);
    EXPECT_NEAR(t, 20.0 / std::exp(1.0), 1e-9);
}

TEST(Thermal, ExactIntegrationIsStepSizeIndependent) {
    const ThermalParams p{8.0, 2.0};
    double fine = 19.0;
    for (int i = 0; i < 360; ++i) {
        fine = thermal_step(fine, 5.0, true, 0.0, p, 10.0);
    }
    const double coarse = thermal_step(19.0, 5.0, true, 0.0, p, 3600.0);
    EXPECT_NEAR(fine, coarse, 1e-9);
}

TEST(Thermal, HeatingRaisesEquilibrium) {
    const ThermalParams p{10.0, 3.0};
    // Equilibrium with heater on: T_out + tau * heat_rate = 5 + 30 = 35 °C.
    const double t = thermal_step(20.0, 5.0, true, 0.0, p, 1000.0 * 3600.0);
    EXPECT_NEAR(t, 35.0, 1e-6);
}

TEST(Thermostat, HysteresisBand) {
    Thermostat th(20.0, 1.0);  // ON at <= 19.5, OFF at >= 20.5
    EXPECT_FALSE(th.update(20.0));
    EXPECT_TRUE(th.update(19.5));
    EXPECT_TRUE(th.update(20.2));  // Still heating inside the band.
    EXPECT_FALSE(th.update(20.5));
    EXPECT_FALSE(th.update(19.8));  // Still off inside the band.
}

TEST(Thermostat, KeepsRoomAroundSetpointInClosedLoop) {
    Thermostat th(20.0, 0.6);
    const ThermalParams p{12.0, 2.5};
    double t = 15.0;
    double lo = 100, hi = -100;
    for (int i = 0; i < 6 * 24 * 60; ++i) {  // 24 h with 10 s steps
        t = thermal_step(t, 5.0, th.update(t), 0.0, p, 10.0);
        if (i > 6 * 60 * 6) {  // after 6 h of warm-up
            lo = std::min(lo, t);
            hi = std::max(hi, t);
        }
    }
    EXPECT_GT(lo, 19.5);
    EXPECT_LT(hi, 20.5);
}

TEST(SyntheticOutdoor, PeaksAtPeakHour) {
    SyntheticOutdoor out({6.0, 4.0, 15.0, 0.0});
    EXPECT_NEAR(out.temperature_c(15 * kMsPerHour), 10.0, 1e-9);
    EXPECT_NEAR(out.temperature_c(3 * kMsPerHour), 2.0, 1e-9);
}

TEST(TimeUtils, HourRangeAcrossMidnight) {
    EXPECT_TRUE(hour_in_range(23.5, 23.0, 7.0));
    EXPECT_TRUE(hour_in_range(2.0, 23.0, 7.0));
    EXPECT_FALSE(hour_in_range(12.0, 23.0, 7.0));
    EXPECT_NEAR(local_hour(23 * kMsPerHour, 2.0), 1.0, 1e-9);
}
