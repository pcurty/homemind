#include "homemind/sim/time_utils.hpp"

#include <cmath>

namespace homemind::sim {

namespace {

std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    std::int64_t q = a / b;

    if ((a % b != 0) && ((a < 0) != (b < 0))) {
        --q;
    }

    return q;
}

int weekday_from_days(std::int64_t days) {
    // 1970-01-01 was a Thursday (index 3 with Monday = 0).
    return static_cast<int>(((days % 7) + 7 + 3) % 7);
}

std::int64_t last_sunday_utc_ms(int year, int month, int hour_utc) {
    const int last_day = month == 3 || month == 10 ? 31 : 30;
    const std::int64_t days = days_from_civil(year, month, last_day);
    const std::int64_t sunday = days - (weekday_from_days(days) + 1) % 7;

    return sunday * kMsPerDay + hour_utc * kMsPerHour;
}

}

std::int64_t days_from_civil(int year, int month, int day) {
    const std::int64_t y = static_cast<std::int64_t>(year) - (month <= 2 ? 1 : 0);
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const auto yoe = static_cast<unsigned>(y - era * 400);
    const auto m = static_cast<unsigned>(month);
    const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + static_cast<unsigned>(day) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;

    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

CivilDate civil_from_days(std::int64_t days) {
    days += 719468;

    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const auto doe = static_cast<unsigned>(days - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;

    return {static_cast<int>(m <= 2 ? y + 1 : y), static_cast<int>(m), static_cast<int>(d)};
}

double TimeZone::offset_h(std::int64_t utc_ms) const {
    if (!eu_dst) {
        return base_offset_h;
    }

    const int year = civil_from_days(floor_div(utc_ms, kMsPerDay)).year;
    const bool summer = utc_ms >= last_sunday_utc_ms(year, 3, 1) && utc_ms < last_sunday_utc_ms(year, 10, 1);

    return base_offset_h + (summer ? 1.0 : 0.0);
}

LocalTime to_local(std::int64_t utc_ms, const TimeZone& tz) {
    const auto local_ms = utc_ms + static_cast<std::int64_t>(std::llround(tz.offset_h(utc_ms) * kMsPerHour));
    const std::int64_t days = floor_div(local_ms, kMsPerDay);
    const std::int64_t ms_of_day = local_ms - days * kMsPerDay;

    return {days, civil_from_days(days), weekday_from_days(days),
            static_cast<double>(ms_of_day) / static_cast<double>(kMsPerHour)};
}

}
