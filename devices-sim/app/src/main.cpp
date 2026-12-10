// Usage: devices-sim [config.yaml]   (or SIM_CONFIG=...; defaults to config/config.yaml)

#include <curl/curl.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <nlohmann/json.hpp>
#include <thread>

#include "config.hpp"
#include "mqtt_transport.hpp"
#include "simulator.hpp"

namespace {

std::atomic<bool> g_stop{false};

void on_signal(int) {
    g_stop.store(true);
}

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

// At x600 the simulated clock runs weeks ahead of the real one. Restarting at "now" would write readings that
// overlap those already stored, so by default the simulation resumes from its last retained state.
std::int64_t resume_point(homemind::app::MqttTransport& transport, const std::string& state_topic) {
    std::atomic<std::int64_t> resumed{-1};

    transport.subscribe(state_topic, [&](const std::string&, const std::string& payload) {
        const auto j = nlohmann::json::parse(payload, nullptr, false);

        if (!j.is_discarded() && j.contains("sim_ms") && j["sim_ms"].is_number_integer()) {
            resumed = j["sim_ms"].get<std::int64_t>();
        }
    });
    for (int i = 0; i < 15 && resumed < 0 && !g_stop.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    transport.unsubscribe(state_topic);

    return resumed;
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

    try {
        cfg = app::load_config(config_path(argc, argv));
        app::apply_env_overrides(cfg);
        (void)app::parse_start_time(cfg.simulation.start, 0);
    } catch (const std::exception& e) {
        spdlog::critical("{}", e.what());

        return EXIT_FAILURE;
    }

    const std::string prefix = cfg.mqtt.topic_prefix;
    app::MqttTransport transport(cfg.mqtt.server_uri(), cfg.mqtt.client_id, prefix + "/_sim/status");

    if (!transport.connect([] { return !g_stop.load(); })) {
        spdlog::info("stopped before connecting");
        return EXIT_SUCCESS;
    }

    std::int64_t start_ms = app::parse_start_time(cfg.simulation.start, wall_clock_ms());
    const char* resume_env = std::getenv("SIM_RESUME");

    if (cfg.simulation.start == "now" && !(resume_env && std::string(resume_env) == "false")) {
        const std::int64_t resumed = resume_point(transport, prefix + "/_sim/state");

        if (resumed > start_ms) {
            spdlog::info("resuming the simulated clock from the last retained state");
            start_ms = resumed;
        }
    }

    spdlog::info("HomeMind devices-sim: {} rooms, {} devices, speed x{}, seed {}", cfg.rooms.size(), cfg.devices.size(),
                 cfg.simulation.speed, cfg.simulation.seed);

    const auto tick = std::chrono::milliseconds(cfg.simulation.tick_ms);
    app::Simulator simulator(std::move(cfg), transport, start_ms);

    simulator.start_weather();

    std::mutex commands_mutex;
    std::deque<std::string> commands;

    transport.subscribe(prefix + "/_sim/cmd", [&](const std::string&, const std::string& payload) {
        std::lock_guard lock(commands_mutex);

        commands.push_back(payload);
    });

    auto last = clock::now();
    auto next_tick = last + tick;
    auto next_state = last;
    auto next_report = last + std::chrono::seconds(10);

    while (!g_stop.load()) {
        std::this_thread::sleep_until(next_tick);
        next_tick += tick;

        std::deque<std::string> pending;

        {
            std::lock_guard lock(commands_mutex);
            pending.swap(commands);
        }

        for (const auto& payload : pending) {
            const auto result = simulator.handle_command(payload);

            spdlog::info("command {}: {}", result.cmd.empty() ? "?" : result.cmd, result.message);

            const nlohmann::json ack = {
                {"cmd", result.cmd}, {"ok", result.ok}, {"message", result.message}, {"wall_ts", wall_clock_ms()}};

            transport.publish(prefix + "/_sim/ack", ack.dump(), 1, false);
            next_state = clock::now();  // Reflect the change in the UI immediately.
        }

        const auto now = clock::now();

        simulator.advance(std::chrono::duration<double>(now - last).count());
        last = now;

        if (now >= next_state) {
            next_state = now + std::chrono::seconds(1);
            simulator.publish_state(wall_clock_ms());
        }

        if (now >= next_report) {
            next_report = now + std::chrono::seconds(10);
            spdlog::info("{}", simulator.status_line());
        }

        if (next_tick < clock::now()) {
            next_tick = clock::now() + tick;  // We fell behind (e.g. suspended): do not try to catch up.
        }
    }

    spdlog::info("shutting down ({} messages published)", simulator.stats().published);
    // Close the ground truth: an anomaly left open would count as undetected forever.
    simulator.handle_command(R"({"cmd":"clear"})");
    simulator.publish_state(wall_clock_ms());
    transport.disconnect();
    curl_global_cleanup();

    return EXIT_SUCCESS;
}
