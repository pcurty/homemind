#pragma once

#include <cstdint>
#include <mutex>
#include <string_view>
#include <vector>

#include "homemind/sim/time_utils.hpp"

namespace homemind::sim {

struct OutdoorConditions {
    double temperature_c;
    double humidity_pct;
};

class IOutdoorModel {
public:
    virtual ~IOutdoorModel() = default;
    [[nodiscard]] virtual OutdoorConditions at(std::int64_t ts_ms) const = 0;
    /// "open-meteo" or "synthetic": shown in the UI so that the origin of the data is never ambiguous.
    [[nodiscard]] virtual std::string_view source(std::int64_t ts_ms) const = 0;
};

/// Daily sinusoid: coldest just before sunrise, warmest mid-afternoon; humidity moves the opposite way.
class SyntheticOutdoor final : public IOutdoorModel {
public:
    struct Params {
        double mean_c{6.0};       ///< Lyon, December.
        double amplitude_c{4.0};  ///< Half of the daily min-max swing.
        double peak_hour{15.0};   ///< Local hour.
        double mean_rh{80.0};
        double amplitude_rh{12.0};
    };

    SyntheticOutdoor(Params params, TimeZone tz) : p_(params), tz_(tz) {}

    [[nodiscard]] OutdoorConditions at(std::int64_t ts_ms) const override;
    [[nodiscard]] std::string_view source(std::int64_t) const override { return "synthetic"; }
    [[nodiscard]] const Params& params() const { return p_; }

private:
    Params p_;
    TimeZone tz_;
};

struct WeatherSample {
    std::int64_t ts_ms;
    double temperature_c;
    double humidity_pct;
};

/// Hourly real weather, linearly interpolated, with the synthetic curve outside the fetched range.
/// The series is replaced from the weather thread while the simulation reads it, hence the mutex.
/// At x600 the simulation leaves the 16-day forecast after ~40 real minutes: the fallback curve is then
/// re-centred on the last fetched days and cross-faded over `kBlendMs` to avoid a temperature jump.
class RealWeatherOutdoor final : public IOutdoorModel {
public:
    static constexpr std::int64_t kBlendMs = 6 * kMsPerHour;

    RealWeatherOutdoor(SyntheticOutdoor::Params fallback, TimeZone tz) : fallback_(fallback), tz_(tz) {}

    /// Samples must be sorted by time. An empty vector is ignored.
    void set_series(std::vector<WeatherSample> samples);
    [[nodiscard]] bool has_data() const;

    [[nodiscard]] OutdoorConditions at(std::int64_t ts_ms) const override;
    [[nodiscard]] std::string_view source(std::int64_t ts_ms) const override;

private:
    [[nodiscard]] OutdoorConditions interpolate(std::int64_t ts_ms) const;

    mutable std::mutex mutex_;
    std::vector<WeatherSample> samples_;
    SyntheticOutdoor::Params fallback_;
    TimeZone tz_;
};

}
