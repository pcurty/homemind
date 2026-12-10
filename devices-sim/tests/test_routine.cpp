#include <gtest/gtest.h>

#include "homemind/sim/routine.hpp"

using namespace homemind::sim;

namespace {
void expect_valid(const DayPlan& plan) {
    ASSERT_FALSE(plan.empty());
    EXPECT_DOUBLE_EQ(plan.front().start_min, 0.0);
    EXPECT_DOUBLE_EQ(plan.back().end_min, 1440.0);
    for (std::size_t i = 0; i < plan.size(); ++i) {
        EXPECT_LT(plan[i].start_min, plan[i].end_min);
        if (i > 0) {
            EXPECT_DOUBLE_EQ(plan[i].start_min, plan[i - 1].end_min);
        }
    }

    EXPECT_EQ(plan.front().activity, Activity::Sleeping);
    EXPECT_EQ(plan.back().activity, Activity::Sleeping);
}
}

TEST(Routine, PlansAreContiguousForEveryDayAndSeed) {
    for (std::uint32_t seed = 0; seed < 200; ++seed) {
        std::mt19937 rng(seed);

        for (int weekday = 0; weekday < 7; ++weekday) {
            expect_valid(make_day_plan(weekday, rng, RoutineConfig{}));
        }
    }
}

TEST(Routine, WeekdaysAreSpentAtWork) {
    std::mt19937 rng(1);
    RoutineConfig cfg;

    cfg.unexpected_outing_prob = 0.0;

    const DayPlan plan = make_day_plan(2, rng, cfg);

    EXPECT_EQ(block_at(plan, 12 * 60).activity, Activity::Away);
    EXPECT_EQ(block_at(plan, 3 * 60).activity, Activity::Sleeping);
    EXPECT_EQ(block_at(plan, 21.5 * 60).activity, Activity::Evening);
}

TEST(Routine, WeekendsStartLaterThanWeekdays) {
    RoutineConfig cfg;

    cfg.daily_shift_min = 0;

    std::mt19937 rng(3);
    const DayPlan weekday = make_day_plan(1, rng, cfg);
    const DayPlan sunday = make_day_plan(6, rng, cfg);

    EXPECT_GT(sunday.front().end_min, weekday.front().end_min + 60);
}

TEST(Routine, DailyShiftStaysWithinBounds) {
    RoutineConfig cfg;

    cfg.unexpected_outing_prob = 0.0;
    for (std::uint32_t seed = 0; seed < 300; ++seed) {
        std::mt19937 rng(seed);
        const double wake = make_day_plan(0, rng, cfg).front().end_min;

        EXPECT_GE(wake, 7 * 60 - 30 - 15);
        EXPECT_LE(wake, 7 * 60 + 30 + 15);
    }
}

TEST(Routine, UnexpectedOutingsHappen) {
    RoutineConfig cfg;

    cfg.unexpected_outing_prob = 1.0;

    std::mt19937 rng(5);
    const DayPlan plan = make_day_plan(1, rng, cfg);
    int away_blocks = 0;

    for (const auto& b : plan) {
        away_blocks += b.activity == Activity::Away ? 1 : 0;
    }

    EXPECT_EQ(away_blocks, 2);  // Work + the unplanned errand.
}
