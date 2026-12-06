#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "homemind/sim/faults.hpp"
#include "homemind/sim/house.hpp"

namespace homemind::sim {

enum class AnomalyType : std::uint8_t {
    WindowOpen,         ///< Window left open; the thermostatic valve cuts the radiator.
    HeatingWindowOpen,  ///< Window open while the radiator keeps heating (faulty valve): energy waste.
    Intrusion,          ///< Door + motion while nobody is home and the alarm is armed.
    StuckSensor,        ///< An analog sensor repeats the same value.
    SilentSensor,       ///< A sensor stops publishing.
    FridgeFailure,      ///< Compressor dead: its cycles disappear from the whole-house power.
};

[[nodiscard]] std::string_view to_string(AnomalyType type);
[[nodiscard]] std::optional<AnomalyType> anomaly_from_string(std::string_view text);
[[nodiscard]] const std::array<AnomalyType, 6>& all_anomaly_types();

/// Implemented by whoever owns the sensors (the Simulator).
class ISensorFaults {
public:
    virtual ~ISensorFaults() = default;
    virtual bool set_fault(const std::string& topic, SensorFault fault) = 0;
    [[nodiscard]] virtual std::vector<std::string> fault_targets() const = 0;
};

struct AnomalyRequest {
    AnomalyType type;
    std::string room;          ///< Window types. Ignored for intrusion and fridge failure.
    std::string sensor_topic;  ///< Stuck / silent sensors, e.g. "home/kitchen/temperature".
    double duration_min{0.0};  ///< 0 = random duration typical of the anomaly type.
};

struct Anomaly {
    std::string id;
    AnomalyType type;
    std::string room;
    std::string sensor;  ///< Sensor type ("temperature"), empty when not sensor-specific.
    std::string sensor_topic;
    std::int64_t requested_ms{0};
    std::int64_t start_ms{-1};  ///< -1 while pending (an intrusion waits for the house to be empty).
    std::int64_t end_ms{-1};
    std::int64_t duration_ms{0};
};

/// Ground-truth record: emitted once when an anomaly starts and once when it ends.
struct TruthEvent {
    Anomaly anomaly;
    bool ended;
};

struct AnomalyConfig {
    bool random_enabled{true};
    double mean_interval_h{6.0};  ///< Mean simulated time between two random anomalies (Poisson process).
};

class AnomalyEngine {
public:
    AnomalyEngine(House& house, ISensorFaults& sensors, AnomalyConfig config, std::uint32_t seed);

    /// Returns the anomaly id. Throws std::invalid_argument for an unknown target or a duplicate.
    std::string inject(const AnomalyRequest& request, std::int64_t now_ms);
    /// Ends every anomaly now (pending intrusions are cancelled).
    void clear_all(std::int64_t now_ms);
    /// Starts/ends anomalies due at `now_ms` and returns every truth event produced since the last call.
    std::vector<TruthEvent> step(std::int64_t now_ms);

    [[nodiscard]] const std::vector<Anomaly>& active() const { return active_; }
    void set_random(bool enabled) { config_.random_enabled = enabled; }
    [[nodiscard]] bool random_enabled() const { return config_.random_enabled; }
    void reseed(std::uint32_t seed) { rng_.seed(seed); }

private:
    void start(Anomaly& a, std::int64_t now_ms);
    void finish(Anomaly& a, std::int64_t now_ms);
    void maybe_inject_random(std::int64_t now_ms);
    [[nodiscard]] bool conflicts(const AnomalyRequest& r) const;
    [[nodiscard]] std::vector<std::string> heated_rooms() const;
    [[nodiscard]] std::int64_t default_duration_ms(AnomalyType type);

    House& house_;
    ISensorFaults& sensors_;
    AnomalyConfig config_;
    std::mt19937 rng_;
    std::vector<Anomaly> active_;
    std::vector<TruthEvent> pending_events_;
    std::int64_t next_random_ms_{-1};
    std::int64_t last_step_ms_{-1};
    std::uint64_t counter_{0};
};

}
