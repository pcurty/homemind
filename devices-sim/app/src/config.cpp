#include "config.hpp"

#include <yaml-cpp/yaml.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <stdexcept>

#include "homemind/sim/time_utils.hpp"

namespace homemind::app {

namespace {

template <typename T>
T get_or(const YAML::Node& node, const char* key, T fallback) {
    if (node && node[key]) {
        return node[key].as<T>();
    }

    return fallback;
}

// Default publishing behaviour per sensor type, modelled on common ESP32 hardware
// (DHT22 / SHT31 probes, HC-SR501 PIR, reed switch, Linky TIC reader).
SensorConfig sensor_defaults(const std::string& type) {
    static const std::map<std::string, SensorConfig> defaults = {
        {"temperature", {"temperature", 60.0, 0.1, 0.1}},
        {"humidity", {"humidity", 120.0, 0.6, 0.1}},
        {"power", {"power", 30.0, 3.0, 1.0}},
        {"motion", {"motion", 300.0, 0.0, 0.0}},
        {"heater", {"heater", 300.0, 0.0, 0.0}},
        {"door", {"door", 300.0, 0.0, 0.0}},
        {"alarm", {"alarm", 300.0, 0.0, 0.0}},
    };

    const auto it = defaults.find(type);

    if (it == defaults.end()) {
        throw std::runtime_error("unknown sensor type '" + type + "'");
    }

    return it->second;
}

DeviceEntry parse_device(const YAML::Node& node, const std::string& location, const std::set<std::string>& allowed) {
    DeviceEntry d;

    d.location = location;
    d.device_id = get_or<std::string>(node, "device_id", "esp32-" + location);
    for (const auto& s : node["sensors"]) {
        const std::string type = s.IsScalar() ? s.as<std::string>() : get_or<std::string>(s, "type", "");

        if (!allowed.contains(type)) {
            throw std::runtime_error("'" + location + "': sensor '" + type + "' is not supported here");
        }

        SensorConfig cfg = sensor_defaults(type);

        if (s.IsMap()) {
            cfg.period_s = get_or(s, "period_s", cfg.period_s);
            cfg.noise_std = get_or(s, "noise_std", cfg.noise_std);
            cfg.resolution = get_or(s, "resolution", cfg.resolution);
        }

        if (cfg.period_s <= 0) {
            throw std::runtime_error("'" + location + "': period_s must be > 0");
        }

        d.sensors.push_back(cfg);
    }

    return d;
}

sim::RoomConfig parse_room(const YAML::Node& node) {
    sim::RoomConfig r;

    r.id = get_or<std::string>(node, "id", "");
    if (r.id.empty()) {
        throw std::runtime_error("every room needs an 'id'");
    }

    r.name = get_or<std::string>(node, "name", r.id);
    r.role = sim::role_from_string(get_or<std::string>(node, "role", "other"));
    r.volume_m3 = get_or(node, "volume_m3", r.volume_m3);
    r.initial_temp_c = get_or(node, "initial_temp_c", r.initial_temp_c);
    r.initial_rh = get_or(node, "initial_rh", r.initial_rh);
    r.tau_h = get_or(node, "tau_h", r.tau_h);
    r.tau_window_h = get_or(node, "tau_window_h", r.tau_window_h);
    r.c_per_kwh = get_or(node, "c_per_kwh", r.c_per_kwh);
    r.heater_kw = get_or(node, "heater_kw", r.heater_kw);
    r.comfort_c = get_or(node, "comfort_c", r.comfort_c);
    r.night_c = get_or(node, "night_c", r.night_c);
    r.away_c = get_or(node, "away_c", r.away_c);
    r.hysteresis_c = get_or(node, "hysteresis_c", r.hysteresis_c);
    r.tau_vent_h = get_or(node, "tau_vent_h", r.tau_vent_h);
    r.tau_vent_window_h = get_or(node, "tau_vent_window_h", r.tau_vent_window_h);

    return r;
}

}

std::int64_t parse_start_time(const std::string& text, std::int64_t now_ms) {
    if (text.empty() || text == "now") {
        return now_ms;
    }

    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;

    if (std::sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &y, &mo, &d, &h, &mi, &s) != 6) {
        throw std::runtime_error("invalid start time '" + text + "' (expected now or YYYY-MM-DDTHH:MM:SSZ)");
    }

    return sim::days_from_civil(y, mo, d) * sim::kMsPerDay + h * sim::kMsPerHour + mi * sim::kMsPerMinute +
           s * sim::kMsPerSecond;
}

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
        cfg.simulation.start = get_or(sim, "start", cfg.simulation.start);

        const auto tz = root["timezone"];

        cfg.house.tz.base_offset_h = get_or(tz, "base_offset_h", cfg.house.tz.base_offset_h);
        cfg.house.tz.eu_dst = get_or(tz, "eu_dst", cfg.house.tz.eu_dst);

        const auto weather = root["weather"];

        cfg.weather.enabled = get_or(weather, "enabled", cfg.weather.enabled);
        cfg.weather.latitude = get_or(weather, "latitude", cfg.weather.latitude);
        cfg.weather.longitude = get_or(weather, "longitude", cfg.weather.longitude);
        cfg.weather.refresh_min = get_or(weather, "refresh_min", cfg.weather.refresh_min);

        const auto fb = weather["fallback"];

        cfg.fallback_weather.mean_c = get_or(fb, "mean_c", cfg.fallback_weather.mean_c);
        cfg.fallback_weather.amplitude_c = get_or(fb, "amplitude_c", cfg.fallback_weather.amplitude_c);
        cfg.fallback_weather.peak_hour = get_or(fb, "peak_hour", cfg.fallback_weather.peak_hour);
        cfg.fallback_weather.mean_rh = get_or(fb, "mean_rh", cfg.fallback_weather.mean_rh);
        cfg.fallback_weather.amplitude_rh = get_or(fb, "amplitude_rh", cfg.fallback_weather.amplitude_rh);

        const auto house = root["house"];

        cfg.house.standby_w = get_or(house, "standby_w", cfg.house.standby_w);
        cfg.house.lights_w = get_or(house, "lights_w", cfg.house.lights_w);
        cfg.house.tv_w = get_or(house, "tv_w", cfg.house.tv_w);
        cfg.house.oven_probability = get_or(house, "oven_probability", cfg.house.oven_probability);

        const auto routine = root["routine"];

        cfg.house.routine.daily_shift_min = get_or(routine, "daily_shift_min", cfg.house.routine.daily_shift_min);
        cfg.house.routine.boundary_jitter_min =
            get_or(routine, "boundary_jitter_min", cfg.house.routine.boundary_jitter_min);
        cfg.house.routine.unexpected_outing_prob =
            get_or(routine, "unexpected_outing_prob", cfg.house.routine.unexpected_outing_prob);
        cfg.house.routine.weekend_outing_prob =
            get_or(routine, "weekend_outing_prob", cfg.house.routine.weekend_outing_prob);

        const auto anomalies = root["anomalies"];

        cfg.anomalies.random_enabled = get_or(anomalies, "random", cfg.anomalies.random_enabled);
        cfg.anomalies.mean_interval_h = get_or(anomalies, "mean_interval_h", cfg.anomalies.mean_interval_h);

        const auto occ = root["occupant"];

        cfg.house.occupant.pir_hold_s = get_or(occ, "pir_hold_s", cfg.house.occupant.pir_hold_s);
        cfg.house.occupant.trips_per_hour = get_or(occ, "trips_per_hour", cfg.house.occupant.trips_per_hour);

        const std::set<std::string> room_sensors = {"temperature", "humidity", "motion", "heater", "door", "alarm"};
        std::set<std::string> ids = {"outdoor", "meter"};

        for (const auto& node : root["rooms"]) {
            auto room = parse_room(node);

            if (!ids.insert(room.id).second) {
                throw std::runtime_error("duplicate or reserved room id '" + room.id + "'");
            }

            cfg.devices.push_back(parse_device(node, room.id, room_sensors));
            cfg.rooms.push_back(std::move(room));
        }

        if (root["outdoor"]) {
            cfg.devices.push_back(parse_device(root["outdoor"], "outdoor", {"temperature", "humidity"}));
        }

        if (root["meter"]) {
            cfg.devices.push_back(parse_device(root["meter"], "meter", {"power"}));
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

    if (const char* v = std::getenv("SIM_START"); v && *v) {
        config.simulation.start = v;
    }

    if (const char* v = std::getenv("SIM_RANDOM_ANOMALIES"); v && *v) {
        config.anomalies.random_enabled = std::string(v) != "false" && std::string(v) != "0";
    }
}

}
