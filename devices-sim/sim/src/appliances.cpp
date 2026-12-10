#include "homemind/sim/appliances.hpp"

#include "homemind/sim/time_utils.hpp"

namespace homemind::sim {

void Fridge::step(std::int64_t now_ms, std::mt19937& rng) {
    if (next_toggle_ms_ < 0) {
        next_toggle_ms_ =
            now_ms + static_cast<std::int64_t>(std::uniform_real_distribution<double>(0, 30)(rng) * kMsPerMinute);

        return;
    }

    if (now_ms < next_toggle_ms_) {
        return;
    }

    running_ = !running_;

    const double minutes = running_ ? std::uniform_real_distribution<double>(10, 18)(rng)
                                    : std::uniform_real_distribution<double>(25, 45)(rng);

    compressor_w_ = std::uniform_real_distribution<double>(95, 120)(rng);
    next_toggle_ms_ = now_ms + static_cast<std::int64_t>(minutes * kMsPerMinute);
}

void Oven::start(std::int64_t now_ms, std::int64_t duration_ms) {
    start_ms_ = now_ms;
    until_ms_ = now_ms + duration_ms;
}

double Oven::power_w() const {
    if (!on()) {
        return 0.0;
    }

    const std::int64_t elapsed = now_ms_ - start_ms_;
    constexpr std::int64_t kPreheat = 10 * kMsPerMinute;

    if (elapsed < kPreheat) {
        return kPowerW;
    }

    return ((elapsed - kPreheat) / (2 * kMsPerMinute)) % 2 == 0 ? kPowerW : 0.0;
}

}
