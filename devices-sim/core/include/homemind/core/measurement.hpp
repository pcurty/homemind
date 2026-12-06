#pragma once
// Measurement imperfections shared by simulated sensors: Gaussian noise and ADC/resolution quantization.
//
// PORTABLE: standard library only (std::mt19937 is available on ESP32 toolchains).

#include <cmath>
#include <cstdint>
#include <random>

namespace homemind::core {

/// Zero-mean Gaussian measurement noise with a reproducible seed.
class GaussianNoise {
public:
    GaussianNoise(double stddev, std::uint32_t seed) : rng_(seed), dist_(0.0, stddev > 0 ? stddev : 0.0) {}

    double operator()() { return dist_.stddev() > 0 ? dist_(rng_) : 0.0; }

private:
    std::mt19937 rng_;
    std::normal_distribution<double> dist_;
};

/// Rounds `value` to the sensor resolution (e.g. 0.1 °C for a DHT22, 1 % RH, 1 W).
inline double quantize(double value, double resolution) {
    if (resolution <= 0.0) {
        return value;
    }
    return std::round(value / resolution) * resolution;
}

}  // namespace homemind::core
