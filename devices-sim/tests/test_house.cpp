#include <gtest/gtest.h>

#include <cmath>

#include "homemind/sim/house.hpp"
#include "homemind/sim/sim_sensors.hpp"

using namespace homemind;
using namespace homemind::sim;

namespace {

// Monday 2026-12-07 00:00 in Lyon (CET).
constexpr std::int64_t kMonday = 1796598000000;
constexpr double kStep = 10.0;

RoomConfig room(const char* id, RoomRole role, double heater_kw, double comfort) {
    RoomConfig r;
    r.id = id;
    r.name = id;
    r.role = role;
    r.heater_kw = heater_kw;
    r.comfort_c = comfort;
    r.initial_temp_c = comfort;
    return r;
}

std::unique_ptr<House> make_house(std::uint32_t seed, std::int64_t start = kMonday) {
    std::vector<RoomConfig> rooms = {room("living_room", RoomRole::Living, 2.0, 20.5),
                                     room("kitchen", RoomRole::Kitchen, 1.5, 19.5),
                                     room("bedroom", RoomRole::Bedroom, 1.0, 19.0),
                                     room("entrance", RoomRole::Entrance, 0.75, 17.0)};
    rooms[1].tau_window_h = 1.2;
    rooms[3].tau_h = 6.0;
    rooms[3].c_per_kwh = 4.0;
    rooms[3].heater_kw = 0.75;
    rooms[3].night_c = 16.0;
    rooms[3].away_c = 15.0;
    return std::make_unique<House>(HouseConfig{}, rooms,
                                   std::make_unique<SyntheticOutdoor>(SyntheticOutdoor::Params{}, TimeZone{}), seed,
                                   start);
}

// Runs the house until `until` and calls `check` after every step.
template <typename F>
void run(House& h, std::int64_t from, std::int64_t until, F check) {
    for (std::int64_t t = from + 10'000; t <= until; t += 10'000) {
        h.step(t, kStep);
        check(t);
    }
}

void run(House& h, std::int64_t from, std::int64_t until) {
    run(h, from, until, [](std::int64_t) {});
}

}

TEST(House, SameSeedSameStory) {
    auto a = make_house(7);
    auto b = make_house(7);
    for (std::int64_t t = kMonday + 10'000; t < kMonday + kMsPerDay; t += 10'000) {
        a->step(t, kStep);
        b->step(t, kStep);
        ASSERT_EQ(a->occupant().room, b->occupant().room);
        ASSERT_DOUBLE_EQ(a->power_w(), b->power_w());
        ASSERT_DOUBLE_EQ(a->room(1).temperature_c, b->room(1).temperature_c);
    }
}

TEST(House, SleepsInBedroomAtNight) {
    auto h = make_house(1);
    run(*h, kMonday, kMonday + 3 * kMsPerHour);
    EXPECT_TRUE(h->occupant().asleep);
    EXPECT_EQ(h->occupant().room, h->index_of("bedroom"));
}

TEST(House, WeekdayCommuteOpensTheDoorAndArmsTheAlarm) {
    auto h = make_house(2);
    int door_events = 0;
    bool was_open = false;
    run(*h, kMonday, kMonday + 12 * kMsPerHour, [&](std::int64_t) {
        door_events += h->door_open() && !was_open ? 1 : 0;
        was_open = h->door_open();
    });
    EXPECT_EQ(h->occupant().phase, OccupantPhase::Away);
    EXPECT_TRUE(h->alarm_armed());
    EXPECT_GE(door_events, 1);
    run(*h, kMonday + 12 * kMsPerHour, kMonday + 21 * kMsPerHour + 30 * kMsPerMinute);
    EXPECT_TRUE(h->occupant_home());
    EXPECT_FALSE(h->alarm_armed());
}

TEST(House, TemperaturesAndHumidityStayPlausibleOverAWeek) {
    auto h = make_house(11);
    run(*h, kMonday, kMonday + 7 * kMsPerDay, [&](std::int64_t t) {
        if (t < kMonday + 12 * kMsPerHour) {
            return;
        }
        for (const auto& r : h->rooms()) {
            ASSERT_GT(r.temperature_c, 13.5) << r.config.id;
            ASSERT_LT(r.temperature_c, 24.0) << r.config.id;
            ASSERT_GT(r.humidity_pct, 20.0) << r.config.id;
            ASSERT_LT(r.humidity_pct, 85.0) << r.config.id;
        }
    });
}

TEST(House, OpenWindowCoolsFastAndTheValveCutsTheHeater) {
    auto h = make_house(3, kMonday + 5 * kMsPerDay + 10 * kMsPerHour);  // Saturday morning, at home.
    const std::int64_t t0 = kMonday + 5 * kMsPerDay + 10 * kMsPerHour;
    run(*h, t0, t0 + kMsPerHour);
    const auto kitchen = static_cast<std::size_t>(h->index_of("kitchen"));
    const double before = h->room(kitchen).temperature_c;
    h->set_window(kitchen, true);
    run(*h, t0 + kMsPerHour, t0 + kMsPerHour + 30 * kMsPerMinute,
        [&](std::int64_t) { ASSERT_FALSE(h->room(kitchen).heater_on); });
    EXPECT_LT(h->room(kitchen).temperature_c, before - 3.0);

    h->set_window(kitchen, true, true);
    run(*h, t0 + 90 * kMsPerMinute, t0 + 100 * kMsPerMinute,
        [&](std::int64_t) { ASSERT_TRUE(h->room(kitchen).heater_on); });
}

TEST(House, FridgeCyclesThenDiesWhenFailed) {
    auto h = make_house(4);
    int running_steps = 0;
    run(*h, kMonday, kMonday + 4 * kMsPerHour, [&](std::int64_t) { running_steps += h->fridge().running() ? 1 : 0; });
    EXPECT_GT(running_steps, 100);
    EXPECT_LT(running_steps, 4 * 360 * 2 / 3);
    h->set_fridge_failed(true);
    run(*h, kMonday + 4 * kMsPerHour, kMonday + 6 * kMsPerHour,
        [&](std::int64_t) { ASSERT_DOUBLE_EQ(h->fridge().power_w(), 0.0); });
}

TEST(House, IntrusionOnlyHappensDuringAnAbsence) {
    const std::int64_t t0 = kMonday + 6 * kMsPerDay + 11 * kMsPerHour;  // Sunday 11:00, at home.
    auto h = make_house(5, t0);
    std::int64_t t = t0;
    while (h->occupant().phase != OccupantPhase::Home && t < t0 + 12 * kMsPerHour) {
        t += 10'000;
        h->step(t, kStep);
    }
    ASSERT_EQ(h->occupant().phase, OccupantPhase::Home);
    h->start_intrusion(t, 30 * kMsPerMinute);
    bool seen_active = false, motion_while_away = false;
    run(*h, t, t + 3 * kMsPerHour, [&](std::int64_t) {
        if (h->intruder().active) {
            seen_active = true;
            ASSERT_EQ(h->occupant().phase, OccupantPhase::Away);
            ASSERT_TRUE(h->alarm_armed());
            for (const auto& r : h->rooms()) {
                motion_while_away |= r.motion;
            }
        }
    });
    EXPECT_TRUE(seen_active);
    EXPECT_TRUE(motion_while_away);
    EXPECT_FALSE(h->intruder().active);
}

TEST(House, MeterAddsUpAllLoads) {
    auto h = make_house(6);
    run(*h, kMonday, kMonday + 2 * kMsPerDay, [&](std::int64_t) {
        double heaters = 0;
        for (const auto& r : h->rooms()) {
            heaters += r.heater_on ? r.config.heater_kw * 1000.0 : 0.0;
        }
        ASSERT_GE(h->power_w(), 75.0 + heaters - 1e-9);
        ASSERT_LT(h->power_w(), 75.0 + heaters + 120.0 + 120.0 + 2000.0 + 1500.0 + 2000.0 + 150.0);
    });
}

TEST(SimSensors, AnalogIsNoisyAndQuantized) {
    double truth = 21.234;
    sim::SimAnalogSensor sensor("esp32-kitchen-01", "home/kitchen/temperature", "°C", [&] { return truth; },
                                {0.1, 0.1, {1000, false}}, 99);
    double sum = 0;
    int n = 0;
    for (std::int64_t t = 0; t < 400'000; t += 1000) {
        auto r = sensor.poll(t);
        ASSERT_TRUE(r);
        const double v = std::get<double>(r->value);
        EXPECT_NEAR(v * 10.0, std::round(v * 10.0), 1e-6);  // 0.1 °C resolution
        sum += v;
        ++n;
    }
    EXPECT_NEAR(sum / n, truth, 0.03);
}
