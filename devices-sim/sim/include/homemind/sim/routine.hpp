#pragma once

#include <cstdint>
#include <random>
#include <string_view>
#include <vector>

namespace homemind::sim {

enum class Activity : std::uint8_t {
    Sleeping,
    WakingUp,
    Breakfast,
    GettingReady,
    Away,
    Relaxing,
    Cooking,
    Eating,
    Evening,
};

enum class RoomRole : std::uint8_t { Other, Living, Kitchen, Bedroom, Entrance };

[[nodiscard]] std::string_view to_string(Activity activity);
[[nodiscard]] RoomRole role_from_string(std::string_view text);
/// Room where an activity takes place (Other for Away).
[[nodiscard]] RoomRole home_role(Activity activity);

struct RoutineBlock {
    double start_min;  ///< Local minute of day, inclusive.
    double end_min;    ///< Exclusive.
    Activity activity;
};

struct RoutineConfig {
    double daily_shift_min{30.0};      ///< The whole day moves by U(-x, +x): nobody wakes up at 07:00:00 sharp.
    double boundary_jitter_min{6.0};   ///< Extra per-transition noise (std dev).
    double unexpected_outing_prob{0.25};
    double weekend_outing_prob{0.6};
};

using DayPlan = std::vector<RoutineBlock>;

/// Builds the plan of one local day. `weekday` uses 0 = Monday.
[[nodiscard]] DayPlan make_day_plan(int weekday, std::mt19937& rng, const RoutineConfig& config);

[[nodiscard]] const RoutineBlock& block_at(const DayPlan& plan, double minute_of_day);

}
