#pragma once

#include <cstdint>

namespace homemind::sim {

constexpr std::int64_t kMsPerSecond = 1'000;
constexpr std::int64_t kMsPerMinute = 60'000;
constexpr std::int64_t kMsPerHour = 3'600'000;
constexpr std::int64_t kMsPerDay = 86'400'000;

struct CivilDate {
    int year;
    int month;
    int day;
};

/// Proleptic Gregorian conversions (Howard Hinnant's public-domain algorithms).
[[nodiscard]] std::int64_t days_from_civil(int year, int month, int day);
[[nodiscard]] CivilDate civil_from_days(std::int64_t days);

/// Fixed base offset plus the EU daylight-saving rule (last Sunday of March / October, 01:00 UTC).
/// Enough for Lyon without shipping a time zone database, which an embedded target would not have.
struct TimeZone {
    double base_offset_h{1.0};
    bool eu_dst{true};

    [[nodiscard]] double offset_h(std::int64_t utc_ms) const;
};

struct LocalTime {
    std::int64_t day_index;  ///< Local days since 1970-01-01: changes exactly at local midnight.
    CivilDate date;
    int weekday;  ///< 0 = Monday ... 6 = Sunday.
    double hour;  ///< Fractional local hour in [0, 24).

    [[nodiscard]] bool is_weekend() const { return weekday >= 5; }
    [[nodiscard]] double minute_of_day() const { return hour * 60.0; }
};

[[nodiscard]] LocalTime to_local(std::int64_t utc_ms, const TimeZone& tz);

/// True if `hour` lies in the circular interval [start, end) — handles intervals crossing midnight.
inline bool hour_in_range(double hour, double start, double end) {
    return start <= end ? (hour >= start && hour < end) : (hour >= start || hour < end);
}

}
