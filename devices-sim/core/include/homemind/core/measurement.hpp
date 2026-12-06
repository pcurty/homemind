#pragma once

#include <cmath>
#include <cstdint>
#include <random>

namespace homemind::core {

class GaussianNoise {
public:
    GaussianNoise(double stddev, std::uint32_t seed) : rng_(seed), dist_(0.0, stddev > 0 ? stddev : 0.0) {}

    double operator()() { return dist_.stddev() > 0 ? dist_(rng_) : 0.0; }

private:
    std::mt19937 rng_;
    std::normal_distribution<double> dist_;
};

inline double quantize(double value, double resolution) {
    if (resolution <= 0.0) {
        return value;
    }
    return std::round(value / resolution) * resolution;
}

}
