#include "homemind/core/reading.hpp"

#include <cmath>
#include <cstdio>

namespace homemind::core {

namespace {

// Days since 1970-01-01 -> civil date (proleptic Gregorian).
// Algorithm from Howard Hinnant, "chrono-Compatible Low-Level Date Algorithms" (public domain).
struct CivilDate {
    std::int64_t year;
    unsigned month;
    unsigned day;
};

CivilDate civil_from_days(std::int64_t days) {
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const auto doe = static_cast<unsigned>(days - era * 146097);                // [0, 146096]
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;  // [0, 399]
    const std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);  // [0, 365]
    const unsigned mp = (5 * doy + 2) / 153;                       // [0, 11]
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;               // [1, 31]
    const unsigned m = mp < 10 ? mp + 3 : mp - 9;                  // [1, 12]
    return {m <= 2 ? y + 1 : y, m, d};
}

// Floor division for possibly negative timestamps.
std::int64_t floor_div(std::int64_t a, std::int64_t b) {
    std::int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) {
        --q;
    }
    return q;
}

std::string format_number(double value) {
    if (!std::isfinite(value)) {
        return "null";
    }
    // %.10g gives the shortest natural representation for already-quantized sensor values
    // (21.37 -> "21.37") without trailing zeros, and never uses locale-dependent separators
    // for the "C" locale used by embedded runtimes.
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.10g", value);
    return buf;
}

}  // namespace

std::string format_iso8601_utc(std::int64_t ts_ms) {
    constexpr std::int64_t kMsPerDay = 86'400'000;
    const std::int64_t days = floor_div(ts_ms, kMsPerDay);
    const std::int64_t ms_of_day = ts_ms - days * kMsPerDay;
    const CivilDate date = civil_from_days(days);

    const auto hh = static_cast<int>(ms_of_day / 3'600'000);
    const auto mm = static_cast<int>((ms_of_day / 60'000) % 60);
    const auto ss = static_cast<int>((ms_of_day / 1'000) % 60);
    const auto ms = static_cast<int>(ms_of_day % 1'000);

    char buf[40];
    std::snprintf(buf, sizeof(buf), "%04lld-%02u-%02uT%02d:%02d:%02d.%03dZ",
                  static_cast<long long>(date.year), date.month, date.day, hh, mm, ss, ms);
    return buf;
}

std::string json_escape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    for (const char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out += c;  // UTF-8 bytes (e.g. "°") pass through unchanged.
                }
        }
    }
    return out;
}

std::string to_json(const Reading& reading) {
    std::string value;
    if (const bool* b = std::get_if<bool>(&reading.value)) {
        value = *b ? "true" : "false";
    } else {
        value = format_number(std::get<double>(reading.value));
    }

    std::string out;
    out.reserve(96);
    out += R"({"device_id":")";
    out += json_escape(reading.device_id);
    out += R"(","ts":")";
    out += format_iso8601_utc(reading.ts_ms);
    out += R"(","value":)";
    out += value;
    out += R"(,"unit":")";
    out += json_escape(reading.unit);
    out += "\"}";
    return out;
}

}  // namespace homemind::core
