#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

namespace homemind::core {

using Value = std::variant<double, bool>;

struct Reading {
    std::string device_id;
    std::int64_t ts_ms{0};
    Value value{0.0};
    std::string unit;
};

[[nodiscard]] std::string to_json(const Reading& reading);

[[nodiscard]] std::string format_iso8601_utc(std::int64_t ts_ms);

[[nodiscard]] std::string json_escape(std::string_view text);

}
