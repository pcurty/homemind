#pragma once
// Portable (std only): meant to compile unchanged with ESP-IDF / Arduino GCC toolchains.

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

namespace homemind::core {

using Value = std::variant<double, bool>;

struct Reading {
    std::string device_id;
    std::int64_t ts_ms{0};  ///< Unix epoch, milliseconds (simulated time for simulated devices).
    Value value{0.0};
    std::string unit;  ///< "°C", "%", "W", or "bool" for binary sensors.
};

/// Serializes a reading to the HomeMind MQTT payload:
/// `{"device_id":"...","ts":"2026-12-06T08:15:00.000Z","value":21.37,"unit":"°C"}`.
/// Non-finite numbers are encoded as `null` (valid JSON, explicit "no value").
[[nodiscard]] std::string to_json(const Reading& reading);

/// Formats a Unix epoch in milliseconds as ISO-8601 UTC with millisecond precision.
/// Implemented with pure integer arithmetic (no gmtime / time zone database needed).
[[nodiscard]] std::string format_iso8601_utc(std::int64_t ts_ms);

[[nodiscard]] std::string json_escape(std::string_view text);

}
