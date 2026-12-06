#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "config.hpp"
#include "homemind/core/itransport.hpp"
#include "homemind/core/sensor_node.hpp"
#include "homemind/sim/anomalies.hpp"
#include "homemind/sim/faults.hpp"
#include "homemind/sim/house.hpp"
#include "sim_clock.hpp"
#include "weather_client.hpp"

namespace homemind::app {

struct CommandResult {
    bool ok;
    std::string cmd;
    std::string message;
};

/// Owns the simulated world (house, one SensorNode per ESP32, anomaly engine) and drives it from real time.
/// Topics it publishes besides the sensors: `<prefix>/_sim/state` (retained), `<prefix>/_truth/events`.
class Simulator final : public sim::ISensorFaults {
public:
    Simulator(AppConfig config, core::ITransport& transport, std::int64_t start_ms);
    ~Simulator() override;

    /// First weather fetch is blocking (10 s timeout at most).
    void start_weather();

    /// Advances the simulated clock by `wall_dt_s` real seconds, integrates the models in fixed sub-steps and
    /// lets every node publish what is due. Polling after each sub-step keeps timestamps on the simulated
    /// timeline at x600, where one real tick covers several sensor periods.
    void advance(double wall_dt_s);

    /// JSON command from `<prefix>/_sim/cmd`: speed, pause, resume, seed, inject, clear, random_anomalies.
    CommandResult handle_command(const std::string& payload);

    [[nodiscard]] std::string state_json(std::int64_t wall_ms) const;
    void publish_state(std::int64_t wall_ms);

    bool set_fault(const std::string& topic, sim::SensorFault fault) override;
    [[nodiscard]] std::vector<std::string> fault_targets() const override;

    [[nodiscard]] const sim::House& house() const { return *house_; }
    [[nodiscard]] const sim::AnomalyEngine& anomalies() const { return *engine_; }
    [[nodiscard]] SimClock& clock() { return clock_; }
    [[nodiscard]] std::int64_t physics_ms() const { return physics_ms_; }
    [[nodiscard]] std::uint32_t seed() const { return seed_; }
    [[nodiscard]] core::NodeStats stats() const;
    [[nodiscard]] std::string status_line() const;

private:
    void build_world(std::uint32_t seed);
    void build_nodes();
    void poll_nodes();
    void publish_truth(const std::vector<sim::TruthEvent>& events);

    AppConfig config_;
    core::ITransport& transport_;
    std::unique_ptr<sim::RealWeatherOutdoor> weather_;
    std::unique_ptr<sim::House> house_;
    std::vector<std::unique_ptr<core::SensorNode>> nodes_;
    std::map<std::string, sim::FaultableSensor*> faultable_;
    std::unique_ptr<sim::AnomalyEngine> engine_;
    SimClock clock_;
    std::int64_t physics_ms_;
    std::uint32_t seed_;
    core::NodeStats retired_stats_{};  ///< Counters of nodes discarded by a reset.
    std::unique_ptr<WeatherUpdater> weather_updater_;
};

}
