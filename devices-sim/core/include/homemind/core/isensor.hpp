#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "homemind/core/reading.hpp"

namespace homemind::core {

class ISensor {
public:
    virtual ~ISensor() = default;

    [[nodiscard]] virtual std::string_view device_id() const = 0;

    [[nodiscard]] virtual std::string_view topic() const = 0;

    virtual std::optional<Reading> poll(std::int64_t now_ms) = 0;
};

struct PublishPolicy {
    std::int64_t period_ms{60'000};
    bool on_change{false};
};

class SensorBase : public ISensor {
public:
    SensorBase(std::string device_id, std::string topic, std::string unit, PublishPolicy policy);

    [[nodiscard]] std::string_view device_id() const override { return device_id_; }
    [[nodiscard]] std::string_view topic() const override { return topic_; }
    [[nodiscard]] std::string_view unit() const { return unit_; }

    std::optional<Reading> poll(std::int64_t now_ms) final;

protected:
    virtual Value measure(std::int64_t now_ms) = 0;

private:
    std::string device_id_;
    std::string topic_;
    std::string unit_;
    PublishPolicy policy_;
    std::optional<std::int64_t> last_publish_ms_;
    std::optional<Value> last_value_;
};

}
