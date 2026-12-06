#pragma once

#include <cstdint>
#include <random>

namespace homemind::sim {

/// Compressor duty cycle: ~100 W for 10-18 min, then off for 25-45 min. A failed fridge draws nothing,
/// which is how a dead compressor shows up on a whole-house meter.
class Fridge {
public:
    void step(std::int64_t now_ms, std::mt19937& rng);
    void set_failed(bool failed) { failed_ = failed; }
    [[nodiscard]] bool failed() const { return failed_; }
    [[nodiscard]] bool running() const { return running_ && !failed_; }
    [[nodiscard]] double power_w() const { return running() ? compressor_w_ : 0.0; }

private:
    bool failed_{false};
    bool running_{false};
    double compressor_w_{105.0};
    std::int64_t next_toggle_ms_{-1};
};

/// Load that draws a constant power until a deadline (kettle, hob).
class TimedLoad {
public:
    explicit TimedLoad(double power_w) : power_w_(power_w) {}
    void start(std::int64_t now_ms, std::int64_t duration_ms) { until_ms_ = now_ms + duration_ms; }
    void step(std::int64_t now_ms) { now_ms_ = now_ms; }
    [[nodiscard]] bool on() const { return now_ms_ < until_ms_; }
    [[nodiscard]] double power_w() const { return on() ? power_w_ : 0.0; }

private:
    double power_w_;
    std::int64_t until_ms_{-1};
    std::int64_t now_ms_{0};
};

/// Oven: full power while preheating, then its own thermostat cycles the element (2 min on / 2 min off).
class Oven {
public:
    static constexpr double kPowerW = 2000.0;

    void start(std::int64_t now_ms, std::int64_t duration_ms);
    void step(std::int64_t now_ms) { now_ms_ = now_ms; }
    [[nodiscard]] bool on() const { return now_ms_ >= start_ms_ && now_ms_ < until_ms_; }
    [[nodiscard]] double power_w() const;

private:
    std::int64_t start_ms_{-1};
    std::int64_t until_ms_{-1};
    std::int64_t now_ms_{0};
};

}
