// devices-sim — simulated ESP32 sensor nodes for the HomeMind virtual house.
//
// Main loop (real time, every `tick_ms`):
//   1. advance the simulated clock by real_elapsed * speed;
//   2. step the physical models in fixed `physics_step_s` sub-steps (deterministic for a given seed);
//   3. after each sub-step, let every sensor node publish the readings that are due.
//
// Usage: devices-sim [config.yaml]   (or SIM_CONFIG=...; defaults to config/config.yaml)

#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <memory>
#include <thread>

#include "config.hpp"
#include "homemind/core/reading.hpp"
#include "homemind/core/sensor_node.hpp"
#include "homemind/sim/house.hpp"
#include "homemind/sim/sim_sensors.hpp"
#include "mqtt_transport.hpp"
#include "sim_clock.hpp"

namespace {

std::atomic<bool> g_stop{false};

void on_signal(int /*signum*/) { g_stop.store(true); }

std::string config_path(int argc, char** argv) {
    if (argc > 1) {
        return argv[1];
    }
    if (const char* env = std::getenv("SIM_CONFIG"); env && *env) {
        return env;
    }
    return "config/config.yaml";
}

std::int64_t wall_clock_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// Builds the sensors of every room and attaches them to the node.
void attach_sensors(const homemind::app::AppConfig& cfg, const homemind::sim::House& house,
                    homemind::core::SensorNode& node) {
    using namespace homemind;
    std::uint32_t sensor_index = 0;
    for (std::size_t i = 0; i < cfg.rooms.size(); ++i) {
        const auto& entry = cfg.rooms[i];
        const auto& room_state = house.room(i);
        for (const auto& s : entry.sensors) {
            const std::string topic = cfg.mqtt.topic_prefix + "/" + entry.room.id + "/" + s.type;
            const auto period_ms = static_cast<std::int64_t>(s.period_s * 1000.0);
            // Each sensor gets its own noise stream derived from the global seed.
            const std::uint32_t seed = cfg.simulation.seed * 7919u + ++sensor_index;

            if (s.type == "temperature") {
                sim::SimTemperatureSensor::Params p{s.noise_std, s.resolution, {period_ms, false}};
                node.add_sensor(std::make_unique<sim::SimTemperatureSensor>(entry.device_id, topic, room_state, p, seed));
            } else if (s.type == "motion") {
                node.add_sensor(
                    std::make_unique<sim::SimMotionSensor>(entry.device_id, topic, room_state,
                                                           core::PublishPolicy{period_ms, true}));
            }
            spdlog::info("  sensor {:<32} device={} period={}s", topic, entry.device_id, s.period_s);
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    using namespace homemind;
    using clock = std::chrono::steady_clock;

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    spdlog::set_pattern("%Y-%m-%d %H:%M:%S.%e [%^%l%$] %v");

    app::AppConfig cfg;
    try {
        cfg = app::load_config(config_path(argc, argv));
        app::apply_env_overrides(cfg);
    } catch (const std::exception& e) {
        spdlog::critical("{}", e.what());
        return EXIT_FAILURE;
    }

    // --- Build the simulated house ---------------------------------------------------------------
    std::vector<sim::RoomConfig> rooms;
    for (const auto& entry : cfg.rooms) {
        rooms.push_back(entry.room);
    }
    // NOTE: sensors keep references to the house rooms: `house` must outlive `node` and never be moved.
    sim::House house(std::move(rooms), std::make_unique<sim::SyntheticOutdoor>(cfg.outdoor), cfg.occupant,
                     cfg.simulation.seed);

    app::MqttTransport transport(cfg.mqtt.server_uri(), cfg.mqtt.client_id,
                                 cfg.mqtt.topic_prefix + "/_sim/status");
    core::SensorNode node(transport);
    spdlog::info("HomeMind devices-sim: {} rooms, speed x{}, seed {}", cfg.rooms.size(), cfg.simulation.speed,
                 cfg.simulation.seed);
    attach_sensors(cfg, house, node);

    if (!transport.connect([] { return !g_stop.load(); })) {
        spdlog::info("stopped before connecting");
        return EXIT_SUCCESS;
    }

    // --- Main loop -------------------------------------------------------------------------------
    app::SimClock sim_clock(wall_clock_ms(), cfg.simulation.speed);
    const double step_s = cfg.simulation.physics_step_s;
    const auto step_ms = static_cast<std::int64_t>(step_s * 1000.0);
    const auto tick = std::chrono::milliseconds(cfg.simulation.tick_ms);

    std::int64_t physics_ms = sim_clock.now_ms();  // Time up to which the models have been integrated.
    house.step(physics_ms, 0.0);
    node.poll(physics_ms);  // Initial readings, like a device publishing right after boot.

    auto last = clock::now();
    auto next_tick = last + tick;
    auto next_report = last + std::chrono::seconds(10);

    while (!g_stop.load()) {
        std::this_thread::sleep_until(next_tick);
        next_tick += tick;
        const auto now = clock::now();
        sim_clock.advance(std::chrono::duration<double>(now - last).count());
        last = now;

        // Fixed-step integration: same results whatever the real-time tick jitter.
        while (physics_ms + step_ms <= sim_clock.now_ms()) {
            physics_ms += step_ms;
            house.step(physics_ms, step_s);
            node.poll(physics_ms);
        }

        if (now >= next_report) {
            next_report = now + std::chrono::seconds(10);
            const auto& st = node.stats();
            std::string temps;
            for (const auto& r : house.rooms()) {
                temps += fmt::format(" {}={:.1f}°C{}", r.config.id, r.temperature_c,
                                     r.thermostat.is_heating() ? "(heat)" : "");
            }
            spdlog::info("sim {} | out={:.1f}°C{} | occupant={}{} | published={} dropped={}",
                         core::format_iso8601_utc(physics_ms), house.outdoor_c(), temps,
                         house.room(house.occupant_room()).config.id, house.occupant_asleep() ? "(asleep)" : "",
                         st.published, st.dropped);
        }
        if (next_tick < clock::now()) {
            next_tick = clock::now() + tick;  // We fell behind (e.g. suspended): do not try to catch up.
        }
    }

    spdlog::info("shutting down ({} messages published)", node.stats().published);
    transport.disconnect();
    return EXIT_SUCCESS;
}
