#include "message.hpp"

#include <cstdio>
#include <nlohmann/json.hpp>

namespace homemind::gateway {

namespace {

void set_error(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
}

std::int64_t days_from_civil(int y, int m, int d) {
    y -= m <= 2 ? 1 : 0;

    const int era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<unsigned>(y - era * 400);
    const auto mu = static_cast<unsigned>(m);
    const unsigned doy = (153 * (mu > 2 ? mu - 3 : mu + 9) + 2) / 5 + static_cast<unsigned>(d) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;

    return static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

std::optional<std::string> optional_string(const nlohmann::json& j, const char* key) {
    if (!j.contains(key) || j.at(key).is_null()) {
        return std::nullopt;
    }

    return j.at(key).get<std::string>();
}

}

std::optional<std::int64_t> parse_iso8601_ms(std::string_view text) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0, consumed = 0;
    const std::string str(text);

    if (std::sscanf(str.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d%n", &y, &mo, &d, &h, &mi, &s, &consumed) != 6) {
        return std::nullopt;
    }

    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 60) {
        return std::nullopt;
    }

    int ms = 0;
    std::size_t i = static_cast<std::size_t>(consumed);

    if (i < str.size() && str[i] == '.') {
        int digits = 0;

        for (++i; i < str.size() && str[i] >= '0' && str[i] <= '9'; ++i, ++digits) {
            if (digits < 3) {
                ms = ms * 10 + (str[i] - '0');
            }
        }

        for (; digits < 3; ++digits) {
            ms *= 10;
        }
    }

    if (i >= str.size() || str[i] != 'Z') {
        return std::nullopt;  // Devices must send UTC.
    }

    return days_from_civil(y, mo, d) * 86'400'000 + h * 3'600'000LL + mi * 60'000LL + s * 1'000LL + ms;
}

std::optional<SensorTopic> parse_sensor_topic(std::string_view topic, std::string_view prefix) {
    if (topic.size() <= prefix.size() + 1 || topic.substr(0, prefix.size()) != prefix || topic[prefix.size()] != '/') {
        return std::nullopt;
    }

    const std::string_view rest = topic.substr(prefix.size() + 1);
    const auto slash = rest.find('/');

    if (slash == std::string_view::npos || slash == 0 || rest.find('/', slash + 1) != std::string_view::npos) {
        return std::nullopt;
    }

    const std::string_view room = rest.substr(0, slash);
    const std::string_view sensor = rest.substr(slash + 1);

    if (sensor.empty() || room.front() == '_') {
        return std::nullopt;
    }

    return SensorTopic{std::string(room), std::string(sensor)};
}

std::optional<ReadingRow> parse_reading(const SensorTopic& topic, std::string_view payload, std::int64_t received_ms,
                                        std::string* error) {
    const auto json = nlohmann::json::parse(payload, nullptr, false);
    if (json.is_discarded() || !json.is_object()) {
        set_error(error, "payload is not a JSON object");

        return std::nullopt;
    }

    if (!json.contains("device_id") || !json["device_id"].is_string() || !json.contains("ts") ||
        !json["ts"].is_string() || !json.contains("value") || !json.contains("unit") || !json["unit"].is_string()) {
        set_error(error, "missing or mistyped field (device_id, ts, value, unit)");

        return std::nullopt;
    }

    const auto ts = parse_iso8601_ms(json["ts"].get<std::string>());
    if (!ts) {
        set_error(error, "invalid ts");

        return std::nullopt;
    }

    double value = 0.0;
    const auto& v = json["value"];
    if (v.is_boolean()) {
        value = v.get<bool>() ? 1.0 : 0.0;
    } else if (v.is_number()) {
        value = v.get<double>();
    } else {
        set_error(error, "value must be a number or a boolean");

        return std::nullopt;
    }

    return ReadingRow{*ts,          topic.room,
                      topic.sensor, json["device_id"].get<std::string>(),
                      value,        json["unit"].get<std::string>(),
                      received_ms};
}

std::optional<TruthEventRow> parse_truth_event(std::string_view payload, std::string* error) {
    const auto json = nlohmann::json::parse(payload, nullptr, false);

    if (json.is_discarded() || !json.is_object()) {
        set_error(error, "payload is not a JSON object");

        return std::nullopt;
    }

    try {
        TruthEventRow row;

        row.id = json.at("id").get<std::string>();
        row.type = json.at("type").get<std::string>();
        row.room = optional_string(json, "room").value_or("");
        row.sensor = optional_string(json, "sensor").value_or("");

        const auto start = parse_iso8601_ms(json.at("start").get<std::string>());

        if (!start) {
            set_error(error, "invalid start");

            return std::nullopt;
        }

        row.start_ms = *start;
        if (const auto end = optional_string(json, "end")) {
            row.end_ms = parse_iso8601_ms(*end);
        }

        row.details_json = json.contains("details") ? json["details"].dump() : "{}";

        return row;
    } catch (const nlohmann::json::exception& e) {
        set_error(error, e.what());

        return std::nullopt;
    }
}

}
