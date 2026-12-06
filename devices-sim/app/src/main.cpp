// Usage: devices-sim [config.yaml]   (or SIM_CONFIG=...; defaults to config/config.yaml)

#include <curl/curl.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <thread>

#include "config.hpp"
#include "mqtt_transport.hpp"
#include "simulator.hpp"

namespace {

std::atomic<bool> g_stop{false};

void on_signal(int) { g_stop.store(true); }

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

}

int main(int argc, char** argv) {
    using namespace homemind;
    using clock = std::chrono::steady_clock;

    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    spdlog::set_pattern("%Y-%m-%d %H:%M:%S.%e [%^%l%$] %v");
    curl_global_init(CURL_GLOBAL_DEFAULT);

    app::AppConfig cfg;
    std::int64_t start_ms = 0;
    try {
        cfg = app::load_config(config_path(argc, argv));
        app::apply_env_overrides(cfg);
        start_ms = app::parse_start_time(cfg.simulation.start, wall_clock_ms());
    } catch (const std::exception& e) {
        spdlog::critical("{}", e.what());
        return EXIT_FAILURE;
    }

    app::MqttTransport transport(cfg.mqtt.server_uri(), cfg.mqtt.client_id, cfg.mqtt.topic_prefix + "/_sim/status");
    spdlog::info("HomeMind devices-sim: {} rooms, {} devices, speed x{}, seed {}", cfg.rooms.size(),
                 cfg.devices.size(), cfg.simulation.speed, cfg.simulation.seed);
    const auto tick = std::chrono::milliseconds(cfg.simulation.tick_ms);
    app::Simulator simulator(std::move(cfg), transport, start_ms);

    if (!transport.connect([] { return !g_stop.load(); })) {
        spdlog::info("stopped before connecting");
        return EXIT_SUCCESS;
    }
    simulator.start_weather();

    auto last = clock::now();
    auto next_tick = last + tick;
    auto next_report = last + std::chrono::seconds(10);
    while (!g_stop.load()) {
        std::this_thread::sleep_until(next_tick);
        next_tick += tick;
        const auto now = clock::now();
        simulator.advance(std::chrono::duration<double>(now - last).count());
        last = now;

        if (now >= next_report) {
            next_report = now + std::chrono::seconds(10);
            spdlog::info("{}", simulator.status_line());
        }
        if (next_tick < clock::now()) {
            next_tick = clock::now() + tick;  // We fell behind (e.g. suspended): do not try to catch up.
        }
    }

    spdlog::info("shutting down ({} messages published)", simulator.stats().published);
    transport.disconnect();
    curl_global_cleanup();
    return EXIT_SUCCESS;
}
