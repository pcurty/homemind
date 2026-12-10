#include "homemind/sim/routine.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace homemind::sim {

namespace {

constexpr double kMinBlockMin = 5.0;

// (activity, nominal end in local minutes). The last block always ends at midnight.
using Template = std::vector<std::pair<Activity, double>>;

double hm(int h, int m) {
    return h * 60.0 + m;
}

Template weekday_template() {
    return {{Activity::Sleeping, hm(7, 0)},      {Activity::WakingUp, hm(7, 20)}, {Activity::Breakfast, hm(7, 45)},
            {Activity::GettingReady, hm(8, 15)}, {Activity::Away, hm(18, 0)},     {Activity::Relaxing, hm(19, 15)},
            {Activity::Cooking, hm(20, 0)},      {Activity::Eating, hm(20, 40)},  {Activity::Evening, hm(23, 0)},
            {Activity::Sleeping, 1440.0}};
}

Template weekend_template(bool saturday, bool outing) {
    Template t = {{Activity::Sleeping, hm(9, 0)},  {Activity::WakingUp, hm(9, 20)}, {Activity::Breakfast, hm(10, 0)},
                  {Activity::Relaxing, hm(12, 0)}, {Activity::Cooking, hm(12, 45)}, {Activity::Eating, hm(13, 30)},
                  {Activity::Relaxing, hm(14, 0)}};

    if (outing) {
        t.emplace_back(Activity::Away, hm(17, 30));
    }

    t.insert(t.end(), {{Activity::Relaxing, hm(19, 30)},
                       {Activity::Cooking, hm(20, 15)},
                       {Activity::Eating, hm(21, 0)},
                       {Activity::Evening, saturday ? hm(23, 45) : hm(23, 0)},
                       {Activity::Sleeping, 1440.0}});

    return t;
}

void insert_unexpected_outing(DayPlan& plan, std::mt19937& rng) {
    std::vector<std::size_t> candidates;

    for (std::size_t i = 0; i < plan.size(); ++i) {
        const auto& b = plan[i];

        if ((b.activity == Activity::Relaxing || b.activity == Activity::Evening) && b.end_min - b.start_min >= 60) {
            candidates.push_back(i);
        }
    }

    if (candidates.empty()) {
        return;
    }

    const std::size_t i = candidates[std::uniform_int_distribution<std::size_t>(0, candidates.size() - 1)(rng)];
    const RoutineBlock host = plan[i];
    const double length = std::uniform_real_distribution<double>(20.0, 90.0)(rng);
    const double room = host.end_min - host.start_min - 2 * kMinBlockMin;
    const double duration = std::min(length, room);
    const double start = host.start_min + kMinBlockMin +
                         std::uniform_real_distribution<double>(0.0, std::max(0.0, room - duration))(rng);

    plan[i] = {host.start_min, start, host.activity};
    plan.insert(plan.begin() + static_cast<std::ptrdiff_t>(i) + 1,
                {{start, start + duration, Activity::Away}, {start + duration, host.end_min, host.activity}});
}

}

std::string_view to_string(Activity activity) {
    switch (activity) {
        case Activity::Sleeping: return "sleeping";
        case Activity::WakingUp: return "waking_up";
        case Activity::Breakfast: return "breakfast";
        case Activity::GettingReady: return "getting_ready";
        case Activity::Away: return "away";
        case Activity::Relaxing: return "relaxing";
        case Activity::Cooking: return "cooking";
        case Activity::Eating: return "eating";
        case Activity::Evening: return "evening";
    }

    return "unknown";
}

RoomRole role_from_string(std::string_view text) {
    if (text == "living")
        return RoomRole::Living;
    if (text == "kitchen")
        return RoomRole::Kitchen;
    if (text == "bedroom")
        return RoomRole::Bedroom;
    if (text == "entrance")
        return RoomRole::Entrance;

    return RoomRole::Other;
}

RoomRole home_role(Activity activity) {
    switch (activity) {
        case Activity::Sleeping:
        case Activity::WakingUp:
        case Activity::GettingReady: return RoomRole::Bedroom;
        case Activity::Breakfast:
        case Activity::Cooking: return RoomRole::Kitchen;
        case Activity::Relaxing:
        case Activity::Eating:
        case Activity::Evening: return RoomRole::Living;
        case Activity::Away: return RoomRole::Other;
    }

    return RoomRole::Other;
}

DayPlan make_day_plan(int weekday, std::mt19937& rng, const RoutineConfig& config) {
    const bool weekend = weekday >= 5;
    std::bernoulli_distribution weekend_outing(config.weekend_outing_prob);
    const Template tpl = weekend ? weekend_template(weekday == 5, weekend_outing(rng)) : weekday_template();

    const double shift = std::uniform_real_distribution<double>(-config.daily_shift_min, config.daily_shift_min)(rng);
    std::normal_distribution<double> jitter(0.0, std::max(config.boundary_jitter_min, 1e-9));

    DayPlan plan;

    double start = 0.0;
    for (std::size_t i = 0; i < tpl.size(); ++i) {
        const auto [activity, nominal_end] = tpl[i];

        double end = 1440.0;
        if (i + 1 < tpl.size()) {
            const double remaining = static_cast<double>(tpl.size() - 1 - i) * kMinBlockMin;

            end = std::clamp(nominal_end + shift + std::clamp(jitter(rng), -15.0, 15.0), start + kMinBlockMin,
                             1440.0 - remaining);
        }

        plan.push_back({start, end, activity});
        start = end;
    }

    if (std::bernoulli_distribution(config.unexpected_outing_prob)(rng)) {
        insert_unexpected_outing(plan, rng);
    }

    return plan;
}

const RoutineBlock& block_at(const DayPlan& plan, double minute_of_day) {
    if (plan.empty()) {
        throw std::logic_error("empty day plan");
    }

    for (const auto& b : plan) {
        if (minute_of_day < b.end_min) {
            return b;
        }
    }

    return plan.back();
}

}
