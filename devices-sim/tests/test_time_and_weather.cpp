#include <gtest/gtest.h>

#include "homemind/sim/outdoor.hpp"
#include "homemind/sim/time_utils.hpp"
#include "weather_client.hpp"

using namespace homemind::sim;

namespace {
std::int64_t utc(int y, int mo, int d, int h, int mi = 0) {
    return days_from_civil(y, mo, d) * kMsPerDay + h * kMsPerHour + mi * kMsPerMinute;
}
}

TEST(TimeZone, EuDaylightSavingBoundaries2026) {
    const TimeZone paris{};

    EXPECT_DOUBLE_EQ(paris.offset_h(utc(2026, 3, 29, 0, 59)), 1.0);
    EXPECT_DOUBLE_EQ(paris.offset_h(utc(2026, 3, 29, 1, 0)), 2.0);
    EXPECT_DOUBLE_EQ(paris.offset_h(utc(2026, 10, 25, 0, 59)), 2.0);
    EXPECT_DOUBLE_EQ(paris.offset_h(utc(2026, 10, 25, 1, 0)), 1.0);
    EXPECT_DOUBLE_EQ((TimeZone{1.0, false}.offset_h(utc(2026, 7, 1, 12))), 1.0);
}

TEST(TimeZone, LocalTimeAndWeekday) {
    const LocalTime t = to_local(utc(2026, 12, 6, 23, 30), TimeZone{});

    EXPECT_EQ(t.date.day, 7);  // 00:30 local the next day
    EXPECT_EQ(t.weekday, 0);   // Monday
    EXPECT_NEAR(t.hour, 0.5, 1e-9);
    EXPECT_FALSE(t.is_weekend());
    EXPECT_TRUE(to_local(utc(2026, 12, 6, 12), TimeZone{}).is_weekend());
}

TEST(TimeZone, CivilRoundTrip) {
    for (std::int64_t d = -1000; d < 30000; d += 37) {
        const CivilDate c = civil_from_days(d);

        EXPECT_EQ(days_from_civil(c.year, c.month, c.day), d);
    }
}

TEST(TimeUtils, HourRangeAcrossMidnight) {
    EXPECT_TRUE(hour_in_range(23.5, 23.0, 7.0));
    EXPECT_TRUE(hour_in_range(2.0, 23.0, 7.0));
    EXPECT_FALSE(hour_in_range(12.0, 23.0, 7.0));
}

TEST(SyntheticOutdoor, PeaksAtPeakHourAndHumidityOpposes) {
    SyntheticOutdoor out({6.0, 4.0, 15.0, 80.0, 10.0}, TimeZone{0.0, false});

    EXPECT_NEAR(out.at(15 * kMsPerHour).temperature_c, 10.0, 1e-9);
    EXPECT_NEAR(out.at(15 * kMsPerHour).humidity_pct, 70.0, 1e-9);
    EXPECT_NEAR(out.at(3 * kMsPerHour).temperature_c, 2.0, 1e-9);
}

TEST(RealWeather, InterpolatesInsideAndFallsBackOutside) {
    RealWeatherOutdoor w({6.0, 4.0, 15.0, 80.0, 10.0}, TimeZone{0.0, false});

    EXPECT_FALSE(w.has_data());
    EXPECT_EQ(w.source(0), "synthetic");
    w.set_series({{0, 2.0, 90.0}, {kMsPerHour, 4.0, 80.0}});
    EXPECT_NEAR(w.at(kMsPerHour / 2).temperature_c, 3.0, 1e-9);
    EXPECT_NEAR(w.at(kMsPerHour / 2).humidity_pct, 85.0, 1e-9);
    EXPECT_EQ(w.source(kMsPerHour / 2), "open-meteo");
    EXPECT_EQ(w.source(2 * kMsPerHour), "synthetic");
}

TEST(RealWeather, NoJumpWhenLeavingTheForecast) {
    RealWeatherOutdoor w({6.0, 4.0, 15.0, 80.0, 10.0}, TimeZone{0.0, false});

    w.set_series({{0, -3.0, 90.0}, {kMsPerHour, -3.0, 90.0}});

    const double at_edge = w.at(kMsPerHour).temperature_c;
    const double just_after = w.at(kMsPerHour + kMsPerMinute).temperature_c;

    EXPECT_NEAR(at_edge, just_after, 0.2);
}

TEST(OpenMeteo, ParsesHourlyUnixtimeAndSkipsNulls) {
    const std::string body = R"({"hourly":{"time":[1796342400,1796346000,1796349600],
        "temperature_2m":[5.3,null,5.7],"relative_humidity_2m":[93,92,91]}})";
    const auto samples = homemind::app::parse_open_meteo(body);

    ASSERT_EQ(samples.size(), 2u);
    EXPECT_EQ(samples[0].ts_ms, 1796342400000);
    EXPECT_DOUBLE_EQ(samples[1].temperature_c, 5.7);
    EXPECT_DOUBLE_EQ(samples[1].humidity_pct, 91.0);
}

TEST(OpenMeteo, RejectsMalformedResponses) {
    EXPECT_THROW((void)homemind::app::parse_open_meteo("{}"), std::runtime_error);
    EXPECT_THROW((void)homemind::app::parse_open_meteo("not json"), std::runtime_error);
}

TEST(OpenMeteo, UrlTargetsLyon) {
    const auto url = homemind::app::open_meteo_url({});

    EXPECT_NE(url.find("latitude=45.7600"), std::string::npos);
    EXPECT_NE(url.find("timeformat=unixtime"), std::string::npos);
}
