#include "config.hpp"

#include <yaml-cpp/yaml.h>

#include <cstdlib>
#include <set>
#include <stdexcept>

namespace homemind::app {

namespace {

// Reads node[key] as T if present, keeping `fallback` otherwise.
template <typename T>
T get_or(const YAML::Node& node, const char* key, T fallback) {
    if (node && node[key]) {
        return node[key].as<T>();
    }
    return fallback;
}

SensorConfig parse_sensor(const YAML::Node& node, const std::string& room_id) {
    SensorConfig s;
    s.type = get_or<std::string>(node, "type", "");
    if (s.type != "temperature" && s.type != "motion") {
        throw std::runtime_error("room '" + room_id + "': unknown sensor type '" + s.type + "'");
    }
    const bool binary = s.type == "motion";
    s.period_s = get_or(node, "period_s", binary ? 300.0 : 60.0);
    s.noise_std = get_or(node, "noise_std", binary ? 0.0 : 0.1);
    s.resolution = get_or(node, "resolution", binary ? 0.0 : 0.1);
    if (s.period_s <= 0) {
        throw std::runtime_error("room '" + room_id + "': period_s must be > 0");
    }
    return s;
}

RoomEntry parse_room(const YAML::Node& node) {
    RoomEntry entry;
    sim::RoomConfig& r = entry.room;
    r.id = get_or<std::string>(node, "id", "");
    if (r.id.empty()) {
        throw std::runtime_error("every room needs an 'id'");
    }
    r.name = get_or<std::string>(node, "name", r.id);
    r.initial_temp_c = get_or(node, "initial_temp_c", r.initial_temp_c);
    r.thermal.tau_h = get_or(node, "tau_h", r.thermal.tau_h);
    r.thermal.heat_rate_c_per_h = get_or(node, "heat_rate_c_per_h", r.thermal.heat_rate_c_per_h);
    r.setpoint_c = get_or(node, "setpoint_c", r.setpoint_c);
    r.hysteresis_c = get_or(node, "hysteresis_c", r.hysteresis_c);
    r.presence_weight = get_or(node, "presence_weight", r.presence_weight);
    r.is_bedroom = get_or(node, "bedroom", false);
    entry.device_id = get_or<std::string>(node, "device_id", "esp32-" + r.id);

    for (const auto& s : node["sensors"]) {
        entry.sensors.push_back(parse_sensor(s, r.id));
    }
    return entry;
}

}  // namespace

AppConfig load_config(const std::string& path) {
    YAML::Node root;
    try {
        root = YAML::LoadFile(path);
    } catch (const YAML::Exception& e) {
        throw std::runtime_error("cannot read config '" + path + "': " + e.what());
    }

    AppConfig cfg;
    try {
        const auto mqtt = root["mqtt"];
        cfg.mqtt.host = get_or(mqtt, "host", cfg.mqtt.host);
        cfg.mqtt.port = get_or(mqtt, "port", cfg.mqtt.port);
        cfg.mqtt.client_id = get_or(mqtt, "client_id", cfg.mqtt.client_id);
        cfg.mqtt.topic_prefix = get_or(mqtt, "topic_prefix", cfg.mqtt.topic_prefix);

        const auto sim = root["simulation"];
        cfg.simulation.speed = get_or(sim, "speed", cfg.simulation.speed);
        cfg.simulation.seed = get_or(sim, "seed", cfg.simulation.seed);
        cfg.simulation.physics_step_s = get_or(sim, "physics_step_s", cfg.simulation.physics_step_s);
        cfg.simulation.tick_ms = get_or(sim, "tick_ms", cfg.simulation.tick_ms);
        cfg.simulation.utc_offset_h = get_or(sim, "utc_offset_h", cfg.simulation.utc_offset_h);

        const auto outdoor = root["outdoor"];
        cfg.outdoor.mean_c = get_or(outdoor, "mean_c", cfg.outdoor.mean_c);
        cfg.outdoor.amplitude_c = get_or(outdoor, "amplitude_c", cfg.outdoor.amplitude_c);
        cfg.outdoor.peak_hour = get_or(outdoor, "peak_hour", cfg.outdoor.peak_hour);
        cfg.outdoor.utc_offset_h = cfg.simulation.utc_offset_h;

        const auto occ = root["occupant"];
        cfg.occupant.night_start_h = get_or(occ, "night_start_h", cfg.occupant.night_start_h);
        cfg.occupant.night_end_h = get_or(occ, "night_end_h", cfg.occupant.night_end_h);
        cfg.occupant.mean_dwell_min = get_or(occ, "mean_dwell_min", cfg.occupant.mean_dwell_min);
        cfg.occupant.pir_hold_s = get_or(occ, "pir_hold_s", cfg.occupant.pir_hold_s);
        cfg.occupant.utc_offset_h = cfg.simulation.utc_offset_h;

        std::set<std::string> ids;
        for (const auto& room : root["rooms"]) {
            auto entry = parse_room(room);
            if (!ids.insert(entry.room.id).second) {
                throw std::runtime_error("duplicate room id '" + entry.room.id + "'");
            }
            cfg.rooms.push_back(std::move(entry));
        }
    } catch (const YAML::Exception& e) {
        throw std::runtime_error("invalid config '" + path + "': " + e.what());
    }

    if (cfg.rooms.empty()) {
        throw std::runtime_error("config '" + path + "' defines no room");
    }
    if (cfg.simulation.speed <= 0 || cfg.simulation.physics_step_s <= 0 || cfg.simulation.tick_ms <= 0) {
        throw std::runtime_error("simulation.speed, physics_step_s and tick_ms must be > 0");
    }
    return cfg;
}

void apply_env_overrides(AppConfig& config) {
    if (const char* v = std::getenv("MQTT_HOST"); v && *v) {
        config.mqtt.host = v;
    }
    if (const char* v = std::getenv("MQTT_PORT"); v && *v) {
        config.mqtt.port = std::stoi(v);
    }
    if (const char* v = std::getenv("SIM_SPEED"); v && *v) {
        config.simulation.speed = std::stod(v);
    }
    if (const char* v = std::getenv("SIM_SEED"); v && *v) {
        config.simulation.seed = static_cast<std::uint32_t>(std::stoul(v));
    }
}

}  // namespace homemind::app
