#include <gtest/gtest.h>

#include "homemind/sim/house.hpp"
#include "homemind/sim/sim_sensors.hpp"
#include "homemind/sim/time_utils.hpp"

using namespace homemind;
using namespace homemind::sim;

namespace {

std::vector<RoomConfig> three_rooms() {
    RoomConfig living{"living_room", "Living room", 20.0, {14, 2.5}, 20.5, 0.6, 3.0, false};
    RoomConfig kitchen{"kitchen", "Kitchen", 19.5, {10, 2.8}, 19.5, 0.6, 2.0, false};
    RoomConfig bedroom{"bedroom", "Bedroom", 18.5, {12, 2.2}, 18.0, 0.6, 1.0, true};
    return {living, kitchen, bedroom};
}

House make_house(std::uint32_t seed) {
    OccupantConfig occ;
    occ.utc_offset_h = 0.0;
    return House(three_rooms(), std::make_unique<SyntheticOutdoor>(SyntheticOutdoor::Params{6, 4, 15, 0}), occ,
                 seed);
}

}  // namespace

TEST(House, SameSeedSameStory) {
    House a = make_house(7);
    House b = make_house(7);
    for (std::int64_t t = 0; t < kMsPerDay; t += 10'000) {
        a.step(t, 10.0);
        b.step(t, 10.0);
        ASSERT_EQ(a.occupant_room(), b.occupant_room());
        for (std::size_t i = 0; i < 3; ++i) {
            ASSERT_EQ(a.room(i).motion, b.room(i).motion);
            ASSERT_DOUBLE_EQ(a.room(i).temperature_c, b.room(i).temperature_c);
        }
    }
}

TEST(House, OccupantSleepsInBedroomAtNight) {
    House h = make_house(1);
    for (std::int64_t t = 0; t <= 3 * kMsPerHour; t += 10'000) {
        h.step(t, 10.0);
    }
    EXPECT_TRUE(h.occupant_asleep());
    EXPECT_EQ(h.room(h.occupant_room()).config.id, "bedroom");
}

TEST(House, MotionOnlyWhereTheOccupantIs) {
    House h = make_house(3);
    int motion_steps = 0;
    for (std::int64_t t = 9 * kMsPerHour; t < 21 * kMsPerHour; t += 10'000) {
        h.step(t, 10.0);
        for (std::size_t i = 0; i < 3; ++i) {
            // A PIR may still be high (hold time) just after the occupant left; never elsewhere for long.
            if (h.room(i).motion) {
                ++motion_steps;
                EXPECT_LE(t - h.room(i).last_trigger_ms, 60'000);
            }
        }
    }
    EXPECT_GT(motion_steps, 100);  // Daytime activity is visible.
}

TEST(House, TemperaturesStayPlausibleOverAWeek) {
    House h = make_house(11);
    for (std::int64_t t = 0; t < 7 * kMsPerDay; t += 10'000) {
        h.step(t, 10.0);
    }
    for (const auto& r : h.rooms()) {
        EXPECT_NEAR(r.temperature_c, r.config.setpoint_c, 0.6) << r.config.id;
    }
}

TEST(SimSensors, TemperatureIsNoisyAndQuantized) {
    House h = make_house(5);
    h.step(0, 0.0);
    SimTemperatureSensor sensor("esp32-kitchen-01", "home/kitchen/temperature", h.room(1), {0.1, 0.1, {1000, false}},
                                99);
    double sum = 0;
    int n = 0;
    for (std::int64_t t = 0; t < 200'000; t += 1000) {
        auto r = sensor.poll(t);
        ASSERT_TRUE(r);
        const double v = std::get<double>(r->value);
        EXPECT_NEAR(v * 10.0, std::round(v * 10.0), 1e-6);  // 0.1 °C resolution
        sum += v;
        ++n;
    }
    EXPECT_NEAR(sum / n, h.room(1).temperature_c, 0.05);
}
