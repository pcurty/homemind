#include "homemind/sim/house.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

#include "homemind/sim/time_utils.hpp"

namespace homemind::sim {

House::House(std::vector<RoomConfig> rooms, std::unique_ptr<IOutdoorModel> outdoor, OccupantConfig occupant,
             std::uint32_t seed)
    : outdoor_(std::move(outdoor)), occ_(occupant), rng_(seed) {
    if (rooms.empty()) {
        throw std::invalid_argument("House needs at least one room");
    }
    if (!outdoor_) {
        throw std::invalid_argument("House needs an outdoor model");
    }
    rooms_.reserve(rooms.size());
    for (auto& cfg : rooms) {
        const double t0 = cfg.initial_temp_c;
        Thermostat thermostat(cfg.setpoint_c, cfg.hysteresis_c);
        thermostat.update(t0);
        rooms_.push_back(RoomState{std::move(cfg), t0, thermostat});
    }
}

std::size_t House::bedroom_index() const {
    for (std::size_t i = 0; i < rooms_.size(); ++i) {
        if (rooms_[i].config.is_bedroom) {
            return i;
        }
    }
    return 0;
}

double House::draw_dwell_ms() {
    std::exponential_distribution<double> dwell(1.0 / std::max(occ_.mean_dwell_min, 1.0));
    // Clamp to a plausible range: nobody leaves a room after 5 seconds or stays 4 hours by day.
    const double minutes = std::clamp(dwell(rng_), 2.0, 240.0);
    return minutes * 60'000.0;
}

void House::move_occupant(std::int64_t now_ms) {
    const double hour = local_hour(now_ms, occ_.utc_offset_h);
    const bool night = hour_in_range(hour, occ_.night_start_h, occ_.night_end_h);

    if (night) {
        occupant_room_ = bedroom_index();
        asleep_ = true;
        next_move_ms_ = now_ms + 10 * 60'000;  // Re-evaluate every 10 simulated minutes.
        return;
    }
    asleep_ = false;

    if (next_move_ms_ >= 0 && now_ms < next_move_ms_) {
        return;
    }
    // Pick another room proportionally to its presence weight.
    std::vector<double> weights;
    weights.reserve(rooms_.size());
    for (std::size_t i = 0; i < rooms_.size(); ++i) {
        weights.push_back(i == occupant_room_ && rooms_.size() > 1 ? 0.0 : rooms_[i].config.presence_weight);
    }
    std::discrete_distribution<std::size_t> pick(weights.begin(), weights.end());
    occupant_room_ = pick(rng_);
    next_move_ms_ = now_ms + static_cast<std::int64_t>(draw_dwell_ms());
}

void House::step(std::int64_t now_ms, double dt_s) {
    outdoor_c_ = outdoor_->temperature_c(now_ms);
    move_occupant(now_ms);

    std::uniform_real_distribution<double> uniform(0.0, 1.0);
    const double rate_per_min = asleep_ ? occ_.motion_rate_asleep_per_min : occ_.motion_rate_awake_per_min;
    // Probability of at least one PIR trigger during the step (Poisson process).
    const double p_trigger = 1.0 - std::exp(-rate_per_min * dt_s / 60.0);
    const auto hold_ms = static_cast<std::int64_t>(occ_.pir_hold_s * 1000.0);

    for (std::size_t i = 0; i < rooms_.size(); ++i) {
        RoomState& room = rooms_[i];

        // Thermal: the thermostat acts on the true temperature (its own sensor is not modelled).
        const bool heating = room.thermostat.update(room.temperature_c);
        room.temperature_c =
            thermal_step(room.temperature_c, outdoor_c_, heating, 0.0, room.config.thermal, dt_s);

        // Presence detection.
        if (i == occupant_room_ && uniform(rng_) < p_trigger) {
            room.last_trigger_ms = now_ms;
        }
        room.motion = room.last_trigger_ms >= 0 && (now_ms - room.last_trigger_ms) < hold_ms;
    }
}

}  // namespace homemind::sim
