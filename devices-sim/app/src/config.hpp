#pragma once
// Simulator configuration: loaded from config.yaml, then overridden by environment variables
// (so docker-compose can point the simulator at the broker without editing the file).

#include <cstdint>
#include <string>
#include <vector>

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
    double speed{60.0};          ///< Simulated seconds per real second (1, 60, 600...).
    std::uint32_t seed{42};      ///< Seed of every random process -> reproducible runs.
    double physics_step_s{10.0};  ///< Simulated seconds per physics step.
    int tick_ms{100};             ///< Real-time period of the main loop.
    double utc_offset_h{1.0};     ///< Local time of the house (Lyon, winter).
};

struct SensorConfig {
    std::string type;  ///< "temperature" | "motion"
    double period_s{60.0};
    double noise_std{0.1};
    double resolution{0.1};
};

struct RoomEntry {
    sim::RoomConfig room;
    std::string device_id;  ///< The ESP32 node of the room, e.g. "esp32-kitchen-01".
    std::vector<SensorConfig> sensors;
};

struct AppConfig {
    MqttConfig mqtt;
    SimulationConfig simulation;
    sim::SyntheticOutdoor::Params outdoor;
    sim::OccupantConfig occupant;
    std::vector<RoomEntry> rooms;
};

/// Parses `path`. Throws std::runtime_error with a readable message on invalid configuration.
AppConfig load_config(const std::string& path);

/// Applies MQTT_HOST, MQTT_PORT, SIM_SPEED and SIM_SEED when they are set.
void apply_env_overrides(AppConfig& config);

}  // namespace homemind::app
