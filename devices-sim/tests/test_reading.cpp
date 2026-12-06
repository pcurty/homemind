#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "homemind/core/reading.hpp"

using namespace homemind::core;

TEST(Iso8601, Epoch) { EXPECT_EQ(format_iso8601_utc(0), "1970-01-01T00:00:00.000Z"); }

TEST(Iso8601, KnownInstantWithMilliseconds) {
    // 2026-12-06T08:15:30.123Z
    EXPECT_EQ(format_iso8601_utc(1796544930123), "2026-12-06T08:15:30.123Z");
}

TEST(Iso8601, LeapDay) { EXPECT_EQ(format_iso8601_utc(1709164800000), "2024-02-29T00:00:00.000Z"); }

TEST(Iso8601, BeforeEpoch) { EXPECT_EQ(format_iso8601_utc(-1), "1969-12-31T23:59:59.999Z"); }

TEST(ReadingJson, NumericValue) {
    const Reading r{"esp32-kitchen-01", 0, 21.37, "°C"};
    EXPECT_EQ(to_json(r),
              R"({"device_id":"esp32-kitchen-01","ts":"1970-01-01T00:00:00.000Z","value":21.37,"unit":"°C"})");
}

TEST(ReadingJson, BooleanValue) {
    const Reading r{"esp32-bedroom-01", 0, true, "bool"};
    EXPECT_NE(to_json(r).find(R"("value":true)"), std::string::npos);
}

TEST(ReadingJson, NonFiniteBecomesNull) {
    const Reading r{"x", 0, std::numeric_limits<double>::quiet_NaN(), "W"};
    EXPECT_NE(to_json(r).find(R"("value":null)"), std::string::npos);
}

TEST(ReadingJson, EscapesStrings) {
    EXPECT_EQ(json_escape("a\"b\\c\n"), R"(a\"b\\c\n)");
    EXPECT_EQ(json_escape(std::string("\x01", 1)), "\\u0001");
}
