#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

#include "homemind/sim/physics.hpp"

using namespace homemind::sim;

TEST(Thermal, RelaxesTowardOutdoorWithoutHeating) {
    // After exactly one time constant, 1/e of the initial gap remains.
    const double t = thermal_step(20.0, 0.0, 0.0, 10.0, 1.5, 10.0 * 3600.0);

    EXPECT_NEAR(t, 20.0 / std::exp(1.0), 1e-9);
}

TEST(Thermal, ExactIntegrationIsStepSizeIndependent) {
    double fine = 19.0;
    for (int i = 0; i < 360; ++i) {
        fine = thermal_step(fine, 5.0, 1.0, 8.0, 2.0, 10.0);
    }

    EXPECT_NEAR(fine, thermal_step(19.0, 5.0, 1.0, 8.0, 2.0, 3600.0), 1e-9);
}

TEST(Thermal, HeatingRaisesEquilibrium) {
    // Equilibrium: T_out + tau * k * P = 5 + 10 * 1.5 * 2 = 35 °C.
    EXPECT_NEAR(thermal_step(20.0, 5.0, 2.0, 10.0, 1.5, 1e7), 35.0, 1e-6);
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

    double t = 15.0, lo = 100, hi = -100;
    for (int i = 0; i < 6 * 24 * 60; ++i) {  // 24 h with 10 s steps
        t = thermal_step(t, 5.0, th.update(t) ? 1.5 : 0.0, 12.0, 1.7, 10.0);
        if (i > 6 * 60 * 6) {  // after 6 h of warm-up
            lo = std::min(lo, t);
            hi = std::max(hi, t);
        }
    }

    EXPECT_GT(lo, 19.5);
    EXPECT_LT(hi, 20.5);
}

TEST(Humidity, SaturationDensityMatchesTables) {
    EXPECT_NEAR(saturation_vapour_density(20.0), 17.3, 0.1);
    EXPECT_NEAR(saturation_vapour_density(0.0), 4.85, 0.05);
}

TEST(Humidity, RelativeAbsoluteRoundTrip) {
    EXPECT_NEAR(relative_humidity(vapour_density(55.0, 21.0), 21.0), 55.0, 1e-9);
    EXPECT_DOUBLE_EQ(relative_humidity(100.0, 20.0), 100.0);  // Clamped: condensation.
}

TEST(Humidity, WinterAirIsDryOnceHeated) {
    // Outdoor air at 5 °C / 85 % warmed to 20 °C without moisture sources ends around 30 %.
    const double w_out = vapour_density(85.0, 5.0);
    const double w = humidity_step(8.0, w_out, 0.0, 40.0, 2.0, 1e7);

    EXPECT_NEAR(relative_humidity(w, 20.0), 33.0, 3.0);
}

TEST(Humidity, OccupantRaisesHumidity) {
    const double w_out = vapour_density(85.0, 5.0);
    const double with_person = humidity_step(w_out, w_out, 50.0, 40.0, 2.0, 1e7);

    EXPECT_NEAR(with_person - w_out, 2.0 * 50.0 / 40.0, 1e-6);
}
