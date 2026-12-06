#include <gtest/gtest.h>

#include <map>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "homemind/sim/anomalies.hpp"
#include "homemind/sim/sim_sensors.hpp"
#include "simulator.hpp"

using namespace homemind;
using namespace homemind::sim;

namespace {

constexpr std::int64_t kMonday = 1796598000000;  // 2026-12-07 00:00 Lyon

struct FakeFaults final : ISensorFaults {
    std::map<std::string, SensorFault> faults{{"home/kitchen/temperature", SensorFault::None},
                                              {"home/kitchen/motion", SensorFault::None}};
    bool set_fault(const std::string& topic, SensorFault f) override {
        faults[topic] = f;
        return true;
    }
    std::vector<std::string> fault_targets() const override {
        std::vector<std::string> out;
        for (const auto& [t, f] : faults) {
            out.push_back(t);
        }
        return out;
    }
};

struct FakeTransport final : core::ITransport {
    std::vector<std::pair<std::string, std::string>> sent;
    bool publish(std::string_view topic, std::string_view payload, int, bool) override {
        sent.emplace_back(topic, payload);
        return true;
    }
    bool is_connected() const override { return true; }
    std::vector<nlohmann::json> on(const std::string& topic) const {
        std::vector<nlohmann::json> out;
        for (const auto& [t, p] : sent) {
            if (t == topic) {
                out.push_back(nlohmann::json::parse(p));
            }
        }
        return out;
    }
};

std::unique_ptr<House> make_house(std::int64_t start) {
    auto room = [](const char* id, RoomRole role) {
        RoomConfig r;
        r.id = id;
        r.role = role;
        return r;
    };
    return std::make_unique<House>(HouseConfig{},
                                   std::vector<RoomConfig>{room("living_room", RoomRole::Living),
                                                           room("kitchen", RoomRole::Kitchen),
                                                           room("bedroom", RoomRole::Bedroom),
                                                           room("entrance", RoomRole::Entrance)},
                                   std::make_unique<SyntheticOutdoor>(SyntheticOutdoor::Params{}, TimeZone{}), 9, start);
}

std::vector<TruthEvent> run(House& h, AnomalyEngine& e, std::int64_t from, std::int64_t to) {
    std::vector<TruthEvent> all;
    for (std::int64_t t = from + 10'000; t <= to; t += 10'000) {
        h.step(t, 10.0);
        for (auto& ev : e.step(t)) {
            all.push_back(ev);
        }
    }
    return all;
}

}

TEST(FaultableSensor, StuckRepeatsTheLastHealthyValueAndSilentPublishesNothing) {
    double truth = 20.0;
    FaultableSensor s(std::make_unique<SimAnalogSensor>("d", "home/k/temperature", "°C", [&] { return truth; },
                                                        SimAnalogSensor::Params{0.0, 0.1, {1000, false}}, 1));
    ASSERT_EQ(std::get<double>(s.poll(0)->value), 20.0);
    s.set_fault(SensorFault::Stuck);
    truth = 12.0;
    auto stuck = s.poll(1000);
    ASSERT_TRUE(stuck);
    EXPECT_EQ(std::get<double>(stuck->value), 20.0);
    EXPECT_EQ(stuck->ts_ms, 1000);  // Timestamps keep moving: the device is alive, its reading is not.
    s.set_fault(SensorFault::Silent);
    EXPECT_FALSE(s.poll(2000));
    s.set_fault(SensorFault::None);
    EXPECT_EQ(std::get<double>(s.poll(3000)->value), 12.0);
}

TEST(AnomalyEngine, WindowOpenStartsAndEndsWithTruthEvents) {
    const std::int64_t t0 = kMonday + 5 * kMsPerDay + 10 * kMsPerHour;
    auto h = make_house(t0);
    FakeFaults faults;
    AnomalyEngine e(*h, faults, {false, 6.0}, 1);
    const auto id = e.inject({AnomalyType::WindowOpen, "kitchen", "", 30.0}, t0);
    auto events = e.step(t0);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_FALSE(events[0].ended);
    EXPECT_EQ(events[0].anomaly.id, id);
    EXPECT_TRUE(h->room(1).window_open);
    events = run(*h, e, t0, t0 + 40 * kMsPerMinute);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_TRUE(events[0].ended);
    EXPECT_EQ(events[0].anomaly.end_ms - events[0].anomaly.start_ms, 30 * kMsPerMinute);
    EXPECT_FALSE(h->room(1).window_open);
    EXPECT_TRUE(e.active().empty());
}

TEST(AnomalyEngine, HeatingWindowOpenForcesTheRadiator) {
    const std::int64_t t0 = kMonday + 5 * kMsPerDay + 10 * kMsPerHour;
    auto h = make_house(t0);
    FakeFaults faults;
    AnomalyEngine e(*h, faults, {false, 6.0}, 1);
    e.inject({AnomalyType::HeatingWindowOpen, "living_room", "", 20.0}, t0);
    run(*h, e, t0, t0 + 10 * kMsPerMinute);
    EXPECT_TRUE(h->room(0).heater_on);
    EXPECT_TRUE(h->room(0).heater_forced);
}

TEST(AnomalyEngine, RejectsInvalidOrDuplicateRequests) {
    auto h = make_house(kMonday);
    FakeFaults faults;
    AnomalyEngine e(*h, faults, {false, 6.0}, 1);
    EXPECT_THROW(e.inject({AnomalyType::WindowOpen, "garage", "", 0}, kMonday), std::invalid_argument);
    EXPECT_THROW(e.inject({AnomalyType::StuckSensor, "", "home/kitchen/motion", 0}, kMonday), std::invalid_argument);
    EXPECT_THROW(e.inject({AnomalyType::SilentSensor, "", "home/nowhere/temperature", 0}, kMonday),
                 std::invalid_argument);
    e.inject({AnomalyType::WindowOpen, "kitchen", "", 0}, kMonday);
    EXPECT_THROW(e.inject({AnomalyType::HeatingWindowOpen, "kitchen", "", 0}, kMonday), std::invalid_argument);
}

TEST(AnomalyEngine, SensorFaultsAreAppliedAndCleared) {
    auto h = make_house(kMonday);
    FakeFaults faults;
    AnomalyEngine e(*h, faults, {false, 6.0}, 1);
    e.inject({AnomalyType::StuckSensor, "", "home/kitchen/temperature", 0}, kMonday);
    auto events = e.step(kMonday);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].anomaly.room, "kitchen");
    EXPECT_EQ(events[0].anomaly.sensor, "temperature");
    EXPECT_EQ(faults.faults["home/kitchen/temperature"], SensorFault::Stuck);
    e.clear_all(kMonday + kMsPerMinute);
    EXPECT_EQ(faults.faults["home/kitchen/temperature"], SensorFault::None);
    events = e.step(kMonday + kMsPerMinute);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_TRUE(events[0].ended);
}

TEST(AnomalyEngine, IntrusionTruthStartsWhenTheIntruderEnters) {
    const std::int64_t t0 = kMonday + 5 * kMsPerDay + 10 * kMsPerHour;  // Saturday morning
    auto h = make_house(t0);
    FakeFaults faults;
    AnomalyEngine e(*h, faults, {false, 6.0}, 1);
    run(*h, e, t0, t0 + kMsPerHour);
    e.inject({AnomalyType::Intrusion, "", "", 20.0}, t0 + kMsPerHour);
    EXPECT_TRUE(e.step(t0 + kMsPerHour).empty());  // Pending: the house is not empty yet.
    const auto events = run(*h, e, t0 + kMsPerHour, t0 + 4 * kMsPerHour);
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[0].anomaly.room, "entrance");
    EXPECT_GT(events[0].anomaly.start_ms, t0 + kMsPerHour);
    EXPECT_TRUE(events[1].ended);
}

TEST(AnomalyEngine, RandomAnomaliesFollowTheConfiguredRate) {
    auto h = make_house(kMonday);
    FakeFaults faults;
    AnomalyEngine on(*h, faults, {true, 2.0}, 3);
    int started = 0;
    for (const auto& ev : run(*h, on, kMonday, kMonday + 4 * kMsPerDay)) {
        started += ev.ended ? 0 : 1;
    }
    EXPECT_GE(started, 15);
    EXPECT_LE(started, 70);

    auto h2 = make_house(kMonday);
    AnomalyEngine off(*h2, faults, {false, 2.0}, 3);
    EXPECT_TRUE(run(*h2, off, kMonday, kMonday + 2 * kMsPerDay).empty());
}

TEST(Simulator, CommandsDriveTheWorldAndPublishGroundTruth) {
    auto cfg = app::load_config(std::string(HOMEMIND_CONFIG_DIR) + "/config.yaml");
    cfg.weather.enabled = false;
    cfg.anomalies.random_enabled = false;
    FakeTransport transport;
    app::Simulator sim(cfg, transport, kMonday + 5 * kMsPerDay + 10 * kMsPerHour);
    sim.start_weather();

    EXPECT_TRUE(sim.handle_command(R"({"cmd":"speed","value":600})").ok);
    EXPECT_DOUBLE_EQ(sim.clock().speed(), 600.0);
    EXPECT_FALSE(sim.handle_command(R"({"cmd":"speed","value":-1})").ok);
    EXPECT_FALSE(sim.handle_command("garbage").ok);
    EXPECT_FALSE(sim.handle_command(R"({"cmd":"teleport"})").ok);

    const auto r = sim.handle_command(R"({"cmd":"inject","type":"window_open","room":"kitchen","duration_min":15})");
    EXPECT_TRUE(r.ok) << r.message;
    EXPECT_TRUE(sim.handle_command(R"({"cmd":"inject","type":"silent_sensor","room":"bedroom","sensor":"humidity"})").ok);
    auto truth = transport.on("home/_truth/events");
    ASSERT_EQ(truth.size(), 2u);
    EXPECT_EQ(truth[0]["type"], "window_open");
    EXPECT_EQ(truth[0]["status"], "started");
    EXPECT_EQ(truth[1]["sensor"], "humidity");

    const auto state = nlohmann::json::parse(sim.state_json(0));
    EXPECT_EQ(state["anomalies"].size(), 2u);
    EXPECT_EQ(state["catalog"]["anomaly_types"].size(), 6u);
    EXPECT_FALSE(state["catalog"]["fault_sensors"].empty());

    EXPECT_TRUE(sim.handle_command(R"({"cmd":"pause"})").ok);
    const auto before = sim.physics_ms();
    sim.advance(10.0);
    EXPECT_EQ(sim.physics_ms(), before);
    EXPECT_TRUE(sim.handle_command(R"({"cmd":"resume"})").ok);
    sim.advance(1.0);
    EXPECT_GT(sim.physics_ms(), before);

    EXPECT_TRUE(sim.handle_command(R"({"cmd":"seed","value":7})").ok);
    EXPECT_EQ(sim.seed(), 7u);
    EXPECT_TRUE(nlohmann::json::parse(sim.state_json(0))["anomalies"].empty());
    EXPECT_EQ(transport.on("home/_truth/events").size(), 4u);  // Both anomalies ended by the reset.
}
