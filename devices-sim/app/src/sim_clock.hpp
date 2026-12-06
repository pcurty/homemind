#pragma once
// Simulated clock: real elapsed time multiplied by an acceleration factor.

#include <cstdint>

namespace homemind::app {

class SimClock {
public:
    SimClock(std::int64_t start_ms, double speed) : now_ms_(static_cast<double>(start_ms)), speed_(speed) {}

    /// Advances by `wall_dt_s` real seconds and returns the simulated seconds that elapsed.
    double advance(double wall_dt_s) {
        if (paused_ || wall_dt_s <= 0) {
            return 0.0;
        }
        const double sim_dt_s = wall_dt_s * speed_;
        now_ms_ += sim_dt_s * 1000.0;
        return sim_dt_s;
    }

    [[nodiscard]] std::int64_t now_ms() const { return static_cast<std::int64_t>(now_ms_); }
    [[nodiscard]] double speed() const { return speed_; }
    void set_speed(double speed) { speed_ = speed > 0 ? speed : speed_; }
    void set_paused(bool paused) { paused_ = paused; }
    [[nodiscard]] bool paused() const { return paused_; }

private:
    double now_ms_;  // double: keeps sub-millisecond accumulation exact enough at x1.
    double speed_;
    bool paused_{false};
};

}  // namespace homemind::app
