#pragma once

#include <cstdint>

namespace homemind::sim {

/// Interface so that phase 2 can plug real weather (Open-Meteo) with the synthetic curve as fallback.
class IOutdoorModel {
public:
    virtual ~IOutdoorModel() = default;
    [[nodiscard]] virtual double temperature_c(std::int64_t ts_ms) const = 0;
};

/// Synthetic daily curve: sinusoid with its minimum just before sunrise and its maximum mid-afternoon.
class SyntheticOutdoor final : public IOutdoorModel {
public:
    struct Params {
        double mean_c{6.0};        ///< Daily mean (Lyon, December: ~5-6 °C).
        double amplitude_c{4.0};   ///< Half of the daily min-max swing.
        double peak_hour{15.0};    ///< Local hour of the daily maximum.
        double utc_offset_h{1.0};
    };

    explicit SyntheticOutdoor(Params params) : p_(params) {}

    [[nodiscard]] double temperature_c(std::int64_t ts_ms) const override;

private:
    Params p_;
};

}
