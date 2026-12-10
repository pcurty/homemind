#include <gtest/gtest.h>

#include "message.hpp"

using namespace homemind::gateway;

TEST(Topic, AcceptsSensorTopicsOnly) {
    const auto t = parse_sensor_topic("home/kitchen/temperature", "home");

    ASSERT_TRUE(t);
    EXPECT_EQ(t->room, "kitchen");
    EXPECT_EQ(t->sensor, "temperature");
    EXPECT_FALSE(parse_sensor_topic("home/_sim/state", "home"));
    EXPECT_FALSE(parse_sensor_topic("home/kitchen", "home"));
    EXPECT_FALSE(parse_sensor_topic("home/kitchen/temperature/raw", "home"));
    EXPECT_FALSE(parse_sensor_topic("other/kitchen/temperature", "home"));
    EXPECT_FALSE(parse_sensor_topic("homekitchen/temperature", "home"));
}

TEST(Iso8601, ParsesUtcWithAndWithoutMilliseconds) {
    EXPECT_EQ(parse_iso8601_ms("1970-01-01T00:00:00Z"), 0);
    EXPECT_EQ(parse_iso8601_ms("2026-12-06T08:15:30.123Z"), 1796544930123);
    EXPECT_EQ(parse_iso8601_ms("2026-12-06T08:15:30.1Z"), 1796544930100);
    EXPECT_FALSE(parse_iso8601_ms("2026-12-06T08:15:30+01:00"));
    EXPECT_FALSE(parse_iso8601_ms("2026-13-06T08:15:30Z"));
    EXPECT_FALSE(parse_iso8601_ms("yesterday"));
}

TEST(Reading, NumericAndBooleanValues) {
    const SensorTopic topic{"kitchen", "temperature"};
    const auto r = parse_reading(
        topic, R"({"device_id":"esp32-kitchen-01","ts":"2026-12-06T08:15:30.123Z","value":19.4,"unit":"°C"})", 42);

    ASSERT_TRUE(r);
    EXPECT_EQ(r->device_id, "esp32-kitchen-01");
    EXPECT_DOUBLE_EQ(r->value, 19.4);
    EXPECT_EQ(r->ts_ms, 1796544930123);
    EXPECT_EQ(r->received_ms, 42);

    const auto b = parse_reading({"kitchen", "motion"},
                                 R"({"device_id":"d","ts":"2026-12-06T08:15:30Z","value":true,"unit":"bool"})", 0);

    ASSERT_TRUE(b);
    EXPECT_DOUBLE_EQ(b->value, 1.0);
}

TEST(Reading, RejectsInvalidPayloadsWithAReason) {
    std::string error;

    EXPECT_FALSE(parse_reading({"k", "t"}, "not json", 0, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(parse_reading({"k", "t"}, R"({"device_id":"d","ts":"bad","value":1,"unit":"W"})", 0, &error));
    EXPECT_EQ(error, "invalid ts");
    EXPECT_FALSE(parse_reading({"k", "t"}, R"({"device_id":"d","ts":"2026-12-06T08:15:30Z","value":"hot","unit":"W"})",
                               0, &error));
    EXPECT_FALSE(parse_reading({"k", "t"}, R"({"ts":"2026-12-06T08:15:30Z","value":1,"unit":"W"})", 0, &error));
}

TEST(TruthEvent, StartThenEnd) {
    const auto start = parse_truth_event(
        R"({"id":"evt-1","type":"window_open","room":"kitchen","sensor":null,"start":"2026-12-06T08:00:00.000Z","end":null,"details":{"heater_forced":false}})");

    ASSERT_TRUE(start);
    EXPECT_EQ(start->type, "window_open");
    EXPECT_EQ(start->sensor, "");
    EXPECT_FALSE(start->end_ms);
    EXPECT_NE(start->details_json.find("heater_forced"), std::string::npos);

    const auto end = parse_truth_event(
        R"({"id":"evt-1","type":"window_open","room":"kitchen","start":"2026-12-06T08:00:00.000Z","end":"2026-12-06T08:30:00.000Z"})");

    ASSERT_TRUE(end && end->end_ms);
    EXPECT_EQ(*end->end_ms - end->start_ms, 30 * 60'000);
    EXPECT_FALSE(parse_truth_event(R"({"type":"x"})"));
}
