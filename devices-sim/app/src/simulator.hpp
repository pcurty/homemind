#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "config.hpp"
#include "homemind/core/sensor_node.hpp"
#include "homemind/sim/house.hpp"
#include "sim_clock.hpp"
#include "weather_client.hpp"

namespace homemind::app {

/// Owns the simulated house and one SensorNode per simulated ESP32, and drives them from real time.
class Simulator {
public:
    Simulator(AppConfig config, core::ITransport& transport, std::int64_t start_ms);

    /// First weather fetch is blocking (10 s timeout at most).
    void start_weather();

    /// Advances the simulated clock by `wall_dt_s` real seconds, integrates the models in fixed sub-steps and
    /// lets every node publish what is due. Polling after each sub-step keeps timestamps on the simulated
    /// timeline at x600, where one real tick covers several sensor periods.
    void advance(double wall_dt_s);

    [[nodiscard]] const sim::House& house() const { return *house_; }
    [[nodiscard]] SimClock& clock() { return clock_; }
    [[nodiscard]] std::int64_t physics_ms() const { return physics_ms_; }
    [[nodiscard]] core::NodeStats stats() const;
    [[nodiscard]] std::string status_line() const;

private:
    void build_nodes(core::ITransport& transport);
    void poll_nodes();

    AppConfig config_;
    sim::RealWeatherOutdoor* weather_{nullptr};  // Owned by house_.
    std::unique_ptr<sim::House> house_;
    std::vector<std::unique_ptr<core::SensorNode>> nodes_;
    SimClock clock_;
    std::int64_t physics_ms_;
    std::unique_ptr<WeatherUpdater> weather_updater_;
};

}
