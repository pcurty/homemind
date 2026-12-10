#include <algorithm>
#include <cmath>
#include <numbers>

#include "homemind/sim/outdoor.hpp"

namespace homemind::sim {

OutdoorConditions SyntheticOutdoor::at(std::int64_t ts_ms) const {
    const double hour = to_local(ts_ms, tz_).hour;
    const double c = std::cos(2.0 * std::numbers::pi * (hour - p_.peak_hour) / 24.0);

    return {p_.mean_c + p_.amplitude_c * c, std::clamp(p_.mean_rh - p_.amplitude_rh * c, 5.0, 100.0)};
}

void RealWeatherOutdoor::set_series(std::vector<WeatherSample> samples) {
    if (samples.empty()) {
        return;
    }

    // Re-centre the fallback curve on the last 3 fetched days so that leaving the forecast is seamless.
    const std::int64_t from = samples.back().ts_ms - 3 * kMsPerDay;

    double sum_t = 0, sum_rh = 0, min_t = 1e9, max_t = -1e9;

    int n = 0;

    for (const auto& s : samples) {
        if (s.ts_ms >= from) {
            sum_t += s.temperature_c;
            sum_rh += s.humidity_pct;
            min_t = std::min(min_t, s.temperature_c);
            max_t = std::max(max_t, s.temperature_c);
            ++n;
        }
    }

    std::lock_guard lock(mutex_);

    if (n > 0) {
        fallback_.mean_c = sum_t / n;
        fallback_.mean_rh = sum_rh / n;
        fallback_.amplitude_c = std::max(1.0, (max_t - min_t) / 2.0);
    }

    samples_ = std::move(samples);
}

bool RealWeatherOutdoor::has_data() const {
    std::lock_guard lock(mutex_);

    return !samples_.empty();
}

OutdoorConditions RealWeatherOutdoor::interpolate(std::int64_t ts_ms) const {
    auto it = std::lower_bound(samples_.begin(), samples_.end(), ts_ms,
                               [](const WeatherSample& s, std::int64_t t) { return s.ts_ms < t; });

    if (it == samples_.begin()) {
        return {it->temperature_c, it->humidity_pct};
    }

    if (it == samples_.end()) {
        return {samples_.back().temperature_c, samples_.back().humidity_pct};
    }

    const auto& b = *it;
    const auto& a = *(it - 1);
    const double w = static_cast<double>(ts_ms - a.ts_ms) / static_cast<double>(b.ts_ms - a.ts_ms);

    return {a.temperature_c + w * (b.temperature_c - a.temperature_c),
            a.humidity_pct + w * (b.humidity_pct - a.humidity_pct)};
}

OutdoorConditions RealWeatherOutdoor::at(std::int64_t ts_ms) const {
    std::lock_guard lock(mutex_);
    const SyntheticOutdoor synthetic(fallback_, tz_);

    if (samples_.empty()) {
        return synthetic.at(ts_ms);
    }

    const std::int64_t first = samples_.front().ts_ms;
    const std::int64_t last = samples_.back().ts_ms;

    if (ts_ms >= first && ts_ms <= last) {
        return interpolate(ts_ms);
    }

    const std::int64_t distance = ts_ms > last ? ts_ms - last : first - ts_ms;
    const double w = std::min(1.0, static_cast<double>(distance) / static_cast<double>(kBlendMs));
    const OutdoorConditions edge = interpolate(ts_ms);
    const OutdoorConditions synth = synthetic.at(ts_ms);

    return {edge.temperature_c + w * (synth.temperature_c - edge.temperature_c),
            edge.humidity_pct + w * (synth.humidity_pct - edge.humidity_pct)};
}

std::string_view RealWeatherOutdoor::source(std::int64_t ts_ms) const {
    std::lock_guard lock(mutex_);

    if (!samples_.empty() && ts_ms >= samples_.front().ts_ms && ts_ms <= samples_.back().ts_ms) {
        return "open-meteo";
    }

    return "synthetic";
}

}
