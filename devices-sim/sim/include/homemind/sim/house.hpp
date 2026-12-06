#pragma once
// The simulated house: rooms (thermal state, heater, PIR), the outdoor model and a virtual occupant.
//
// Phase 1: a simple occupant wandering between rooms by day and sleeping in the bedroom at night.
// Phase 2 replaces it with a full daily routine (weekday/weekend, random shifts, outings).

#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "homemind/sim/outdoor.hpp"
#include "homemind/sim/thermal.hpp"

namespace homemind::sim {

struct RoomConfig {
    std::string id;    ///< snake_case id used in MQTT topics, e.g. "living_room".
    std::string name;  ///< Human readable name.
    double initial_temp_c{19.0};
    ThermalParams thermal{};
    double setpoint_c{20.0};
    double hysteresis_c{0.6};
    double presence_weight{1.0};  ///< Relative attractiveness of the room for the occupant by day.
    bool is_bedroom{false};       ///< Where the occupant sleeps.
};

struct OccupantConfig {
    double night_start_h{23.0};
    double night_end_h{7.0};
    double mean_dwell_min{25.0};          ///< Mean time spent in a room before moving (daytime).
    double motion_rate_awake_per_min{0.8};  ///< PIR trigger rate when the occupant is in the room.
    double motion_rate_asleep_per_min{0.03};
    double pir_hold_s{60.0};  ///< PIR output stays high this long after the last trigger (HC-SR501-like).
    double utc_offset_h{1.0};
};

struct RoomState {
    RoomConfig config;
    double temperature_c;
    Thermostat thermostat;
    bool motion{false};
    std::int64_t last_trigger_ms{-1};
};

class House {
public:
    House(std::vector<RoomConfig> rooms, std::unique_ptr<IOutdoorModel> outdoor, OccupantConfig occupant,
          std::uint32_t seed);

    /// Advances the whole house by `dt_s` seconds, ending at simulated time `now_ms`.
    void step(std::int64_t now_ms, double dt_s);

    [[nodiscard]] const std::vector<RoomState>& rooms() const { return rooms_; }
    [[nodiscard]] const RoomState& room(std::size_t index) const { return rooms_.at(index); }
    [[nodiscard]] std::size_t occupant_room() const { return occupant_room_; }
    [[nodiscard]] bool occupant_asleep() const { return asleep_; }
    [[nodiscard]] double outdoor_c() const { return outdoor_c_; }

private:
    void move_occupant(std::int64_t now_ms);
    std::size_t bedroom_index() const;
    double draw_dwell_ms();

    std::vector<RoomState> rooms_;
    std::unique_ptr<IOutdoorModel> outdoor_;
    OccupantConfig occ_;
    std::mt19937 rng_;

    double outdoor_c_{0.0};
    std::size_t occupant_room_{0};
    bool asleep_{false};
    std::int64_t next_move_ms_{-1};
};

}  // namespace homemind::sim
