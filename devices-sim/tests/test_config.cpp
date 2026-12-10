#include <gtest/gtest.h>

#include "config.hpp"
#include "homemind/sim/time_utils.hpp"

using namespace homemind::app;

TEST(Config, ShippedConfigIsValid) {
    const AppConfig cfg = load_config(std::string(HOMEMIND_CONFIG_DIR) + "/config.yaml");

    EXPECT_EQ(cfg.rooms.size(), 4u);
    EXPECT_EQ(cfg.devices.size(), 6u);
    EXPECT_EQ(cfg.devices.back().location, "meter");
    EXPECT_EQ(cfg.devices.back().sensors.at(0).type, "power");
    EXPECT_DOUBLE_EQ(cfg.devices.back().sensors.at(0).period_s, 30.0);
}

TEST(Config, MissingFileIsAReadableError) {
    EXPECT_THROW((void)load_config("/nonexistent/config.yaml"), std::runtime_error);
}

TEST(Config, StartTime) {
    EXPECT_EQ(parse_start_time("now", 123), 123);
    EXPECT_EQ(parse_start_time("2026-12-07T05:30:00Z", 0),
              homemind::sim::days_from_civil(2026, 12, 7) * homemind::sim::kMsPerDay + 5 * homemind::sim::kMsPerHour +
                  30 * homemind::sim::kMsPerMinute);
    EXPECT_THROW((void)parse_start_time("tomorrow", 0), std::runtime_error);
}
