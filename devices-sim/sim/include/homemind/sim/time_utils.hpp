#pragma once
// Small helpers to reason about simulated wall-clock time.

#include <cmath>
#include <cstdint>

namespace homemind::sim {

constexpr std::int64_t kMsPerSecond = 1'000;
constexpr std::int64_t kMsPerHour = 3'600'000;
constexpr std::int64_t kMsPerDay = 86'400'000;

/// Local fractional hour of day in [0, 24) for a UTC epoch in ms and a fixed UTC offset in hours.
/// Phase 1 uses a fixed offset (Lyon in winter = +1); DST handling arrives with the real routine.
inline double local_hour(std::int64_t ts_ms, double utc_offset_h) {
    const double hours = static_cast<double>(ts_ms) / static_cast<double>(kMsPerHour) + utc_offset_h;
    double h = std::fmod(hours, 24.0);
    if (h < 0) {
        h += 24.0;
    }
    return h;
}

/// True if `hour` lies in the circular interval [start, end) — handles intervals crossing midnight.
inline bool hour_in_range(double hour, double start, double end) {
    return start <= end ? (hour >= start && hour < end) : (hour >= start || hour < end);
}

}  // namespace homemind::sim
