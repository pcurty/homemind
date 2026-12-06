#pragma once
// A single sensor measurement and its wire format.
//
// PORTABLE: standard library only. This header is meant to compile unchanged on an ESP32
// (ESP-IDF / Arduino toolchains are GCC-based and support C++17/20).

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

namespace homemind::core {

/// Numeric measurements (temperature, power...) or binary states (motion, door, heater).
using Value = std::variant<double, bool>;

/// One measurement, exactly what a device publishes.
struct Reading {
    std::string device_id;  ///< Stable hardware-like id, e.g. "esp32-kitchen-01".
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

/// Escapes a string for inclusion inside JSON double quotes.
[[nodiscard]] std::string json_escape(std::string_view text);

}  // namespace homemind::core
