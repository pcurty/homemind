#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace homemind::gateway {

struct SensorTopic {
    std::string room;
    std::string sensor;
};

/// `home/{room}/{sensor}` -> {room, sensor}. Internal topics (`home/_sim/...`) and other shapes are rejected.
[[nodiscard]] std::optional<SensorTopic> parse_sensor_topic(std::string_view topic, std::string_view prefix);

struct ReadingRow {
    std::int64_t ts_ms;  ///< Simulated (device) time.
    std::string room;
    std::string sensor;
    std::string device_id;
    double value;  ///< Booleans are stored as 0 / 1.
    std::string unit;
    std::int64_t received_ms;  ///< Real time at which the gateway got the message.
};

/// Validates a sensor payload `{device_id, ts, value, unit}`. On failure returns std::nullopt and fills `error`.
[[nodiscard]] std::optional<ReadingRow> parse_reading(const SensorTopic& topic, std::string_view payload,
                                                      std::int64_t received_ms, std::string* error = nullptr);

/// Ground-truth anomaly published by the simulator on `home/_truth/events` (start, then end).
struct TruthEventRow {
    std::string id;
    std::string type;
    std::string room;
    std::string sensor;
    std::int64_t start_ms;
    std::optional<std::int64_t> end_ms;
    std::string details_json;
};

[[nodiscard]] std::optional<TruthEventRow> parse_truth_event(std::string_view payload, std::string* error = nullptr);

/// "YYYY-MM-DDTHH:MM:SS[.fff]Z" -> Unix epoch in ms.
[[nodiscard]] std::optional<std::int64_t> parse_iso8601_ms(std::string_view text);

}
