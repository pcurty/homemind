#pragma once

#include <cstdint>

namespace homemind::sim {

class IOutdoorModel {
public:
    virtual ~IOutdoorModel() = default;
    [[nodiscard]] virtual double temperature_c(std::int64_t ts_ms) const = 0;
};

class SyntheticOutdoor final : public IOutdoorModel {
public:
    struct Params {
        double mean_c{6.0};
        double amplitude_c{4.0};
        double peak_hour{15.0};
        double utc_offset_h{1.0};
    };

    explicit SyntheticOutdoor(Params params) : p_(params) {}

    [[nodiscard]] double temperature_c(std::int64_t ts_ms) const override;

private:
    Params p_;
};

}
