// SensorBase publishing policy and SensorNode, tested against a fake transport:
// this is exactly the seam that lets a simulated sensor be swapped for a real one (and MQTT for anything).
#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "homemind/core/sensor_node.hpp"

using namespace homemind::core;

namespace {

struct FakeTransport final : ITransport {
    struct Msg {
        std::string topic;
        std::string payload;
    };
    std::vector<Msg> sent;
    bool online{true};

    bool publish(std::string_view topic, std::string_view payload, int, bool) override {
        if (!online) {
            return false;
        }
        sent.push_back({std::string(topic), std::string(payload)});
        return true;
    }
    bool is_connected() const override { return online; }
};

// A sensor whose value is controlled by the test.
class ScriptedSensor final : public SensorBase {
public:
    ScriptedSensor(PublishPolicy policy, Value* source) : SensorBase("dev-1", "home/test/x", "u", policy), src_(source) {}
    int measures{0};

protected:
    Value measure(std::int64_t) override {
        ++measures;
        return *src_;
    }

private:
    Value* src_;
};

}  // namespace

TEST(SensorBase, PeriodicPublishesFirstThenEveryPeriod) {
    Value v = 1.0;
    ScriptedSensor s({1000, false}, &v);
    EXPECT_TRUE(s.poll(0));
    EXPECT_FALSE(s.poll(500));
    EXPECT_FALSE(s.poll(999));
    EXPECT_TRUE(s.poll(1000));
    EXPECT_FALSE(s.poll(1500));
    // Periodic sensors are not sampled between publications (sleeping firmware).
    EXPECT_EQ(s.measures, 2);
}

TEST(SensorBase, OnChangePublishesImmediatelyAndHeartbeats) {
    Value v = false;
    ScriptedSensor s({10'000, true}, &v);
    EXPECT_TRUE(s.poll(0));
    EXPECT_FALSE(s.poll(100));
    v = true;
    auto r = s.poll(200);
    ASSERT_TRUE(r);
    EXPECT_EQ(std::get<bool>(r->value), true);
    EXPECT_EQ(r->ts_ms, 200);
    EXPECT_FALSE(s.poll(300));
    EXPECT_TRUE(s.poll(10'200));  // Heartbeat even without change.
}

TEST(SensorNode, PublishesJsonOnSensorTopic) {
    FakeTransport transport;
    Value v = 21.5;
    SensorNode node(transport);
    node.add_sensor(std::make_unique<ScriptedSensor>(PublishPolicy{1000, false}, &v));

    EXPECT_EQ(node.poll(0), 1u);
    ASSERT_EQ(transport.sent.size(), 1u);
    EXPECT_EQ(transport.sent[0].topic, "home/test/x");
    EXPECT_NE(transport.sent[0].payload.find(R"("value":21.5)"), std::string::npos);
    EXPECT_EQ(node.stats().published, 1u);
}

TEST(SensorNode, CountsDroppedReadingsWhenOffline) {
    FakeTransport transport;
    transport.online = false;
    Value v = 1.0;
    SensorNode node(transport);
    node.add_sensor(std::make_unique<ScriptedSensor>(PublishPolicy{1000, false}, &v));

    EXPECT_EQ(node.poll(0), 0u);
    EXPECT_EQ(node.stats().dropped, 1u);
    EXPECT_TRUE(transport.sent.empty());
}
