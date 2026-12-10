#include "homemind/sim/house.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace homemind::sim {

namespace {

constexpr std::int64_t kDoorOpenMs = 15 * kMsPerSecond;
constexpr std::int64_t kDisarmDelayMs = 10 * kMsPerSecond;

// PIR trigger rate (per minute) of a person depending on what they do: cooking moves a lot, TV little.
double motion_rate_per_min(Activity activity, bool asleep) {
    if (asleep) {
        return 0.03;
    }

    switch (activity) {
        case Activity::Cooking: return 1.5;
        case Activity::Relaxing:
        case Activity::Eating:
        case Activity::Evening: return 0.5;
        default: return 1.0;
    }
}

}

House::House(HouseConfig config, std::vector<RoomConfig> rooms, std::unique_ptr<IOutdoorModel> outdoor,
             std::uint32_t seed, std::int64_t start_ms)
    : config_(std::move(config)), outdoor_model_(std::move(outdoor)), rng_(seed), now_ms_(start_ms) {
    if (rooms.empty()) {
        throw std::invalid_argument("House needs at least one room");
    }

    if (!outdoor_model_) {
        throw std::invalid_argument("House needs an outdoor model");
    }

    rooms_.reserve(rooms.size());
    for (auto& cfg : rooms) {
        const double t0 = cfg.initial_temp_c;
        const double w0 = vapour_density(cfg.initial_rh, t0);
        Thermostat thermostat(cfg.comfort_c, cfg.hysteresis_c);

        rooms_.push_back(RoomState{std::move(cfg), t0, w0, relative_humidity(w0, t0), thermostat});
    }

    // Start in a consistent state (no door event, no leaving sequence) whatever the start time.
    const LocalTime local = to_local(start_ms, config_.tz);

    ensure_plan(local);
    planned_activity_ = block_at(plan_, local.minute_of_day()).activity;
    last_activity_ = planned_activity_;
    occ_.activity = planned_activity_;
    if (planned_activity_ == Activity::Away) {
        occ_.phase = OccupantPhase::Away;
        alarm_armed_ = true;
    } else {
        occ_.phase = OccupantPhase::Home;
        occ_.room = home_room_for(planned_activity_);
    }

    outdoor_ = outdoor_model_->at(start_ms);
}

int House::index_of(const std::string& id) const {
    for (std::size_t i = 0; i < rooms_.size(); ++i) {
        if (rooms_[i].config.id == id) {
            return static_cast<int>(i);
        }
    }

    return -1;
}

int House::index_of_role(RoomRole role) const {
    for (std::size_t i = 0; i < rooms_.size(); ++i) {
        if (rooms_[i].config.role == role) {
            return static_cast<int>(i);
        }
    }

    return -1;
}

bool House::occupant_home() const {
    return occ_.phase == OccupantPhase::Home || occ_.phase == OccupantPhase::Arriving ||
           occ_.phase == OccupantPhase::Leaving;
}

int House::home_room_for(Activity activity) const {
    const int idx = index_of_role(home_role(activity));

    return idx >= 0 ? idx : 0;
}

int House::random_room_except(int excluded) {
    std::vector<int> candidates;

    for (std::size_t i = 0; i < rooms_.size(); ++i) {
        const int idx = static_cast<int>(i);

        if (idx != excluded) {
            candidates.push_back(idx);
        }
    }

    if (candidates.empty()) {
        return excluded;
    }

    return candidates[std::uniform_int_distribution<std::size_t>(0, candidates.size() - 1)(rng_)];
}

double House::draw_minutes(double lo, double hi) {
    return std::uniform_real_distribution<double>(lo, hi)(rng_);
}

void House::ensure_plan(const LocalTime& local) {
    if (local.day_index != plan_day_) {
        plan_ = make_day_plan(local.weekday, rng_, config_.routine);
        plan_day_ = local.day_index;
    }
}

void House::open_door(std::int64_t now_ms) {
    door_open_until_ms_ = now_ms + kDoorOpenMs;
}

void House::set_window(std::size_t room, bool open, bool heater_forced) {
    auto& r = rooms_.at(room);

    r.window_open = open;
    r.heater_forced = open && heater_forced;
}

void House::force_outing(std::int64_t now_ms, std::int64_t duration_ms) {
    forced_outing_until_ms_ = std::max(forced_outing_until_ms_, now_ms + duration_ms);
}

void House::start_intrusion(std::int64_t now_ms, std::int64_t duration_ms) {
    if (intruder_.pending || intruder_.active) {
        return;
    }

    intruder_.pending = true;
    intruder_.duration_ms = duration_ms;
    if (occupant_home()) {
        force_outing(now_ms, duration_ms + 60 * kMsPerMinute);
    }
}

void House::stop_intrusion(std::int64_t now_ms) {
    intruder_.pending = false;
    if (intruder_.active && !intruder_.leaving) {
        intruder_.until_ms = now_ms;
    }

    forced_outing_until_ms_ = std::min(forced_outing_until_ms_, now_ms);
}

void House::step(std::int64_t now_ms, double dt_s) {
    now_ms_ = now_ms;

    const LocalTime local = to_local(now_ms, config_.tz);

    ensure_plan(local);
    planned_activity_ = block_at(plan_, local.minute_of_day()).activity;
    outdoor_ = outdoor_model_->at(now_ms);

    update_occupant(now_ms, dt_s);
    update_intruder(now_ms);
    update_appliances(local, now_ms);
    if (disarm_at_ms_ >= 0 && now_ms >= disarm_at_ms_) {
        alarm_armed_ = false;
        disarm_at_ms_ = -1;
    }

    update_rooms(now_ms, dt_s);

    power_w_ = config_.standby_w + fridge_.power_w() + oven_.power_w() + hob_.power_w() + kettle_.power_w() +
               (tv_on_ ? config_.tv_w : 0.0) + (lights_on_ ? config_.lights_w : 0.0);
    for (const auto& r : rooms_) {
        power_w_ += r.heater_on ? r.config.heater_kw * 1000.0 : 0.0;
    }
}

void House::update_occupant(std::int64_t now_ms, double dt_s) {
    const bool forced_out = now_ms < forced_outing_until_ms_;
    const Activity target = forced_out ? Activity::Away : planned_activity_;
    const bool want_home = target != Activity::Away;
    const int entrance = index_of_role(RoomRole::Entrance);

    switch (occ_.phase) {
        case OccupantPhase::Home:
            if (!want_home) {
                occ_.phase = OccupantPhase::Leaving;
                occ_.room = entrance >= 0 ? entrance : occ_.room;
                occ_.phase_until_ms = now_ms + static_cast<std::int64_t>(draw_minutes(1, 3) * kMsPerMinute);
                occ_.trip_until_ms = -1;
            }

            break;
        case OccupantPhase::Leaving:
            if (want_home) {
                occ_.phase = OccupantPhase::Home;
            } else if (now_ms >= occ_.phase_until_ms) {
                open_door(now_ms);
                alarm_armed_ = true;
                disarm_at_ms_ = -1;
                occ_.phase = OccupantPhase::Away;
                occ_.room = -1;
            }

            break;
        case OccupantPhase::Away:
            if (want_home && !intruder_.active) {
                open_door(now_ms);
                disarm_at_ms_ = now_ms + kDisarmDelayMs;
                occ_.phase = OccupantPhase::Arriving;
                occ_.room = entrance >= 0 ? entrance : home_room_for(target);
                occ_.phase_until_ms = now_ms + static_cast<std::int64_t>(draw_minutes(1, 2) * kMsPerMinute);
            }

            break;
        case OccupantPhase::Arriving:
            if (now_ms >= occ_.phase_until_ms) {
                occ_.phase = OccupantPhase::Home;
            }

            break;
    }

    occ_.activity = occ_.phase == OccupantPhase::Away ? Activity::Away : target;
    if (occ_.phase != OccupantPhase::Home || !want_home) {
        occ_.asleep = false;

        return;
    }

    const int base = home_room_for(target);

    occ_.asleep = target == Activity::Sleeping;
    if (occ_.trip_until_ms >= 0 && now_ms >= occ_.trip_until_ms) {
        occ_.trip_until_ms = -1;
    }

    const double p_trip = 1.0 - std::exp(-config_.occupant.trips_per_hour * dt_s / 3600.0);

    if (!occ_.asleep && occ_.trip_until_ms < 0 && std::uniform_real_distribution<double>(0, 1)(rng_) < p_trip) {
        occ_.trip_room = random_room_except(base);
        occ_.trip_until_ms = now_ms + static_cast<std::int64_t>(draw_minutes(2, 6) * kMsPerMinute);
    }

    occ_.room = occ_.trip_until_ms >= 0 ? occ_.trip_room : base;
}

void House::update_intruder(std::int64_t now_ms) {
    auto& in = intruder_;
    const int entrance = index_of_role(RoomRole::Entrance);

    if (in.pending && occ_.phase == OccupantPhase::Away) {
        in.pending = false;
        in.active = true;
        in.leaving = false;
        in.started_ms = now_ms;
        in.until_ms = now_ms + in.duration_ms;
        in.room = entrance >= 0 ? entrance : 0;
        in.next_move_ms = now_ms + static_cast<std::int64_t>(draw_minutes(1, 2) * kMsPerMinute);
        open_door(now_ms);

        return;
    }

    if (!in.active) {
        return;
    }

    if (!in.leaving && now_ms >= in.until_ms) {
        in.leaving = true;
        in.room = entrance >= 0 ? entrance : in.room;
        in.next_move_ms = now_ms + kMsPerMinute;
    } else if (in.leaving && now_ms >= in.next_move_ms) {
        open_door(now_ms);
        in.active = false;
        in.room = -1;
    } else if (!in.leaving && now_ms >= in.next_move_ms) {
        in.room = random_room_except(in.room);
        in.next_move_ms = now_ms + static_cast<std::int64_t>(draw_minutes(2, 5) * kMsPerMinute);
    }
}

void House::update_appliances(const LocalTime& local, std::int64_t now_ms) {
    const bool home = occ_.phase == OccupantPhase::Home;

    if (home && occ_.activity != last_activity_) {
        if (occ_.activity == Activity::Breakfast) {
            kettle_.start(now_ms, static_cast<std::int64_t>(draw_minutes(2, 4) * kMsPerMinute));
        } else if (occ_.activity == Activity::Cooking) {
            if (std::bernoulli_distribution(config_.oven_probability)(rng_)) {
                oven_.start(now_ms, static_cast<std::int64_t>(draw_minutes(35, 55) * kMsPerMinute));
            } else {
                hob_.start(now_ms, static_cast<std::int64_t>(draw_minutes(20, 35) * kMsPerMinute));
            }
        }
    }

    last_activity_ = occ_.activity;

    fridge_.step(now_ms, rng_);
    oven_.step(now_ms);
    hob_.step(now_ms);
    kettle_.step(now_ms);

    const bool awake_home = home && !occ_.asleep;

    tv_on_ =
        awake_home && (occ_.activity == Activity::Evening || (occ_.activity == Activity::Relaxing && local.hour >= 18));
    lights_on_ = awake_home && (local.hour < 8.5 || local.hour >= 17.25);
}

void House::update_rooms(std::int64_t now_ms, double dt_s) {
    const bool home = occupant_home();
    const double outdoor_vapour = vapour_density(outdoor_.humidity_pct, outdoor_.temperature_c);
    const auto hold_ms = static_cast<std::int64_t>(config_.occupant.pir_hold_s * 1000.0);
    std::uniform_real_distribution<double> uniform(0.0, 1.0);

    for (std::size_t i = 0; i < rooms_.size(); ++i) {
        RoomState& r = rooms_[i];
        const RoomConfig& c = r.config;
        const int idx = static_cast<int>(i);
        const bool occupant_here = occ_.phase != OccupantPhase::Away && occ_.room == idx;
        const bool intruder_here = intruder_.active && intruder_.room == idx;

        // Presence-aware thermostat: the setpoint follows the occupant (comfort / night / away).
        r.thermostat.set_setpoint(!home ? c.away_c : (occ_.asleep ? c.night_c : c.comfort_c));

        bool heat = c.heater_kw > 0 && r.thermostat.update(r.temperature_c);

        // Thermostatic valves cut the radiator when they detect an open window, unless the valve is faulty.
        if (r.window_open) {
            heat = r.heater_forced && c.heater_kw > 0;
        }

        r.heater_on = heat;

        double heat_kw = (heat ? c.heater_kw : 0.0) + (occupant_here ? (occ_.asleep ? 0.08 : 0.1) : 0.0) +
                         (intruder_here ? 0.1 : 0.0);
        double vapour_g_h = occupant_here ? (occ_.asleep ? 35.0 : 50.0) : 0.0;
        if (c.role == RoomRole::Kitchen) {
            // Only part of the appliance power ends up as room heat (hood, oven insulation).
            heat_kw += (0.3 * oven_.power_w() + 0.5 * hob_.power_w() + 0.2 * kettle_.power_w()) / 1000.0;
            vapour_g_h += (hob_.on() ? 600.0 : 0.0) + (oven_.on() ? 250.0 : 0.0) + (kettle_.on() ? 400.0 : 0.0);
        }

        r.temperature_c = thermal_step(r.temperature_c, outdoor_.temperature_c, heat_kw,
                                       r.window_open ? c.tau_window_h : c.tau_h, c.c_per_kwh, dt_s);
        r.vapour_g_m3 = humidity_step(r.vapour_g_m3, outdoor_vapour, vapour_g_h, c.volume_m3,
                                      r.window_open ? c.tau_vent_window_h : c.tau_vent_h, dt_s);
        r.vapour_g_m3 = std::min(r.vapour_g_m3, saturation_vapour_density(r.temperature_c));
        r.humidity_pct = relative_humidity(r.vapour_g_m3, r.temperature_c);

        double rate = 0.0;
        if (occupant_here) {
            const bool in_transit = occ_.phase == OccupantPhase::Leaving || occ_.phase == OccupantPhase::Arriving;

            rate += in_transit ? 2.0 : motion_rate_per_min(occ_.activity, occ_.asleep);
        }

        if (intruder_here) {
            rate += 2.0;
        }

        // Probability of at least one PIR trigger during the step (Poisson process).
        if (rate > 0 && uniform(rng_) < 1.0 - std::exp(-rate * dt_s / 60.0)) {
            r.last_trigger_ms = now_ms;
        }

        r.motion = r.last_trigger_ms >= 0 && (now_ms - r.last_trigger_ms) < hold_ms;
    }
}

}
