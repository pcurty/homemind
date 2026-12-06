#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "homemind/sim/anomalies.hpp"
#include "homemind/sim/house.hpp"
#include "homemind/sim/outdoor.hpp"

namespace homemind::app {

struct MqttConfig {
    std::string host{"localhost"};
    int port{1883};
    std::string client_id{"homemind-devices-sim"};
    std::string topic_prefix{"home"};

    [[nodiscard]] std::string server_uri() const { return "tcp://" + host + ":" + std::to_string(port); }
};

struct SimulationConfig {
    double speed{60.0};           ///< Simulated seconds per real second.
    std::uint32_t seed{42};       ///< Seed of every random process -> reproducible runs.
    double physics_step_s{10.0};  ///< Simulated seconds.
    int tick_ms{100};             ///< Real time, not simulated.
    std::string start{"now"};     ///< "now" or ISO-8601 UTC, e.g. "2026-12-07T05:30:00Z".
};

struct WeatherConfig {
    bool enabled{true};
    double latitude{45.76};  ///< Lyon.
    double longitude{4.84};
    double refresh_min{60.0};  ///< Real minutes between two Open-Meteo requests.
};

struct SensorConfig {
    std::string type;  ///< temperature | humidity | motion | heater | door | alarm | power
    double period_s{60.0};
    double noise_std{0.0};
    double resolution{0.0};
};

/// One simulated ESP32: where it is (a room id, "outdoor" or "meter") and what it measures.
struct DeviceEntry {
    std::string location;
    std::string device_id;
    std::vector<SensorConfig> sensors;
};

struct AppConfig {
    MqttConfig mqtt;
    SimulationConfig simulation;
    WeatherConfig weather;
    sim::SyntheticOutdoor::Params fallback_weather;
    sim::HouseConfig house;
    sim::AnomalyConfig anomalies;
    std::vector<sim::RoomConfig> rooms;
    std::vector<DeviceEntry> devices;
};

/// Throws std::runtime_error with a readable message on invalid configuration.
AppConfig load_config(const std::string& path);

/// Applies MQTT_HOST, MQTT_PORT, SIM_SPEED, SIM_SEED, SIM_START and SIM_RANDOM_ANOMALIES so docker-compose can
/// override the YAML.
void apply_env_overrides(AppConfig& config);

/// Parses "now" (returns `now_ms`) or "YYYY-MM-DDTHH:MM:SSZ".
[[nodiscard]] std::int64_t parse_start_time(const std::string& text, std::int64_t now_ms);

}
