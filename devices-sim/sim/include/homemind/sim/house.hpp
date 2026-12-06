#pragma once

#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "homemind/sim/appliances.hpp"
#include "homemind/sim/outdoor.hpp"
#include "homemind/sim/physics.hpp"
#include "homemind/sim/routine.hpp"
#include "homemind/sim/time_utils.hpp"

namespace homemind::sim {

struct RoomConfig {
    std::string id;  ///< snake_case id used in MQTT topics, e.g. "living_room".
    std::string name;
    RoomRole role{RoomRole::Other};
    double volume_m3{40.0};
    double initial_temp_c{19.0};
    double initial_rh{45.0};
    double tau_h{10.0};          ///< Thermal time constant, windows closed.
    double tau_window_h{0.5};    ///< Same with a window wide open.
    double c_per_kwh{1.6};       ///< °C/h gained per kW of heat input.
    double heater_kw{1.5};       ///< Electric radiator; 0 = unheated room.
    double comfort_c{20.0};
    double night_c{17.5};
    double away_c{16.0};
    double hysteresis_c{0.6};
    double tau_vent_h{2.0};      ///< Air renewal time constant (VMC), windows closed.
    double tau_vent_window_h{0.15};
};

struct OccupantConfig {
    double pir_hold_s{60.0};        ///< PIR output stays high this long after the last trigger (HC-SR501-like).
    double trips_per_hour{1.2};     ///< Short visits to another room while awake at home.
};

struct HouseConfig {
    TimeZone tz{};
    RoutineConfig routine{};
    OccupantConfig occupant{};
    double standby_w{75.0};  ///< Box, fridge electronics, chargers...
    double lights_w{60.0};
    double tv_w{90.0};
    double oven_probability{0.5};  ///< Dinner uses the oven, otherwise the hob.
};

struct RoomState {
    RoomConfig config;
    double temperature_c;
    double vapour_g_m3;
    double humidity_pct;
    Thermostat thermostat;
    bool heater_on{false};
    bool motion{false};
    std::int64_t last_trigger_ms{-1};
    bool window_open{false};
    bool heater_forced{false};  ///< Radiator keeps heating although the window is open (faulty valve).
};

enum class OccupantPhase : std::uint8_t { Home, Leaving, Away, Arriving };

struct OccupantState {
    OccupantPhase phase{OccupantPhase::Home};
    int room{-1};  ///< Index in rooms(), -1 when away.
    Activity activity{Activity::Sleeping};
    bool asleep{false};
    std::int64_t phase_until_ms{0};
    int trip_room{-1};
    std::int64_t trip_until_ms{-1};
};

struct IntruderState {
    bool pending{false};
    bool active{false};
    bool leaving{false};
    int room{-1};
    std::int64_t duration_ms{0};
    std::int64_t started_ms{-1};
    std::int64_t until_ms{-1};
    std::int64_t next_move_ms{-1};
};

/// The simulated house. Sensors keep references to its rooms: it must not be moved after construction.
class House {
public:
    House(HouseConfig config, std::vector<RoomConfig> rooms, std::unique_ptr<IOutdoorModel> outdoor,
          std::uint32_t seed, std::int64_t start_ms);
    House(const House&) = delete;
    House& operator=(const House&) = delete;

    /// Advances the whole house by `dt_s` seconds, ending at simulated time `now_ms`.
    void step(std::int64_t now_ms, double dt_s);
    void reseed(std::uint32_t seed) { rng_.seed(seed); }

    void set_window(std::size_t room, bool open, bool heater_forced = false);
    void set_fridge_failed(bool failed) { fridge_.set_failed(failed); }
    /// Burglary during an absence. If somebody is home, they first go out for an unplanned errand.
    void start_intrusion(std::int64_t now_ms, std::int64_t duration_ms);
    void force_outing(std::int64_t now_ms, std::int64_t duration_ms);
    /// Cancels a pending burglary or makes the intruder leave now; the occupant comes back on schedule.
    void stop_intrusion(std::int64_t now_ms);

    [[nodiscard]] const std::vector<RoomState>& rooms() const { return rooms_; }
    [[nodiscard]] const RoomState& room(std::size_t index) const { return rooms_.at(index); }
    [[nodiscard]] int index_of(const std::string& id) const;
    [[nodiscard]] int index_of_role(RoomRole role) const;
    [[nodiscard]] const OccupantState& occupant() const { return occ_; }
    [[nodiscard]] bool occupant_home() const;
    [[nodiscard]] const IntruderState& intruder() const { return intruder_; }
    [[nodiscard]] const Fridge& fridge() const { return fridge_; }
    [[nodiscard]] const Oven& oven() const { return oven_; }
    [[nodiscard]] const TimedLoad& hob() const { return hob_; }
    [[nodiscard]] const TimedLoad& kettle() const { return kettle_; }
    [[nodiscard]] bool tv_on() const { return tv_on_; }
    [[nodiscard]] bool lights_on() const { return lights_on_; }
    [[nodiscard]] bool door_open() const { return now_ms_ < door_open_until_ms_; }
    [[nodiscard]] bool alarm_armed() const { return alarm_armed_; }
    [[nodiscard]] double power_w() const { return power_w_; }
    [[nodiscard]] const OutdoorConditions& outdoor() const { return outdoor_; }
    [[nodiscard]] std::string_view outdoor_source() const { return outdoor_model_->source(now_ms_); }
    [[nodiscard]] const TimeZone& time_zone() const { return config_.tz; }
    [[nodiscard]] std::int64_t now_ms() const { return now_ms_; }

private:
    void ensure_plan(const LocalTime& local);
    void update_occupant(std::int64_t now_ms, double dt_s);
    void update_intruder(std::int64_t now_ms);
    void update_appliances(const LocalTime& local, std::int64_t now_ms);
    void update_rooms(std::int64_t now_ms, double dt_s);
    void open_door(std::int64_t now_ms);
    int home_room_for(Activity activity) const;
    int random_room_except(int excluded);
    double draw_minutes(double lo, double hi);

    HouseConfig config_;
    std::vector<RoomState> rooms_;
    std::unique_ptr<IOutdoorModel> outdoor_model_;
    std::mt19937 rng_;

    std::int64_t now_ms_;
    OutdoorConditions outdoor_{};
    DayPlan plan_;
    std::int64_t plan_day_{-1};
    Activity planned_activity_{Activity::Sleeping};
    Activity last_activity_{Activity::Sleeping};
    std::int64_t forced_outing_until_ms_{-1};

    OccupantState occ_;
    IntruderState intruder_;
    Fridge fridge_;
    Oven oven_;
    TimedLoad hob_{1500.0};
    TimedLoad kettle_{2000.0};
    bool tv_on_{false};
    bool lights_on_{false};
    double power_w_{0.0};
    std::int64_t door_open_until_ms_{-1};
    bool alarm_armed_{false};
    std::int64_t disarm_at_ms_{-1};
};

}
