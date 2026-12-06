#pragma once

#include <cmath>
#include <cstdint>

namespace homemind::sim {

constexpr std::int64_t kMsPerSecond = 1'000;
constexpr std::int64_t kMsPerHour = 3'600'000;
constexpr std::int64_t kMsPerDay = 86'400'000;

inline double local_hour(std::int64_t ts_ms, double utc_offset_h) {
    const double hours = static_cast<double>(ts_ms) / static_cast<double>(kMsPerHour) + utc_offset_h;
    double h = std::fmod(hours, 24.0);
    if (h < 0) {
        h += 24.0;
    }
    return h;
}

inline bool hour_in_range(double hour, double start, double end) {
    return start <= end ? (hour >= start && hour < end) : (hour >= start || hour < end);
}

}
