#include "homemind/sim/anomalies.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace homemind::sim {

namespace {

constexpr std::array<AnomalyType, 6> kTypes = {AnomalyType::WindowOpen,   AnomalyType::HeatingWindowOpen,
                                               AnomalyType::Intrusion,    AnomalyType::StuckSensor,
                                               AnomalyType::SilentSensor, AnomalyType::FridgeFailure};

bool is_window(AnomalyType t) {
    return t == AnomalyType::WindowOpen || t == AnomalyType::HeatingWindowOpen;
}

bool is_sensor_fault(AnomalyType t) {
    return t == AnomalyType::StuckSensor || t == AnomalyType::SilentSensor;
}

// A stuck digital input looks like a quiet room, which is not a fault anyone could detect: only analog
// sensors can be stuck in a detectable way.
bool is_analog_topic(const std::string& topic) {
    for (const char* suffix : {"/temperature", "/humidity", "/power"}) {
        const std::string s(suffix);
        if (topic.size() > s.size() && topic.compare(topic.size() - s.size(), s.size(), s) == 0) {
            return true;
        }
    }

    return false;
}

// "home/kitchen/temperature" -> {"kitchen", "temperature"}.
std::pair<std::string, std::string> split_topic(const std::string& topic) {
    const auto a = topic.find('/');
    const auto b = topic.find('/', a + 1);

    if (a == std::string::npos || b == std::string::npos) {
        return {"", ""};
    }

    return {topic.substr(a + 1, b - a - 1), topic.substr(b + 1)};
}

}

std::string_view to_string(AnomalyType type) {
    switch (type) {
        case AnomalyType::WindowOpen: return "window_open";
        case AnomalyType::HeatingWindowOpen: return "heating_window_open";
        case AnomalyType::Intrusion: return "intrusion";
        case AnomalyType::StuckSensor: return "stuck_sensor";
        case AnomalyType::SilentSensor: return "silent_sensor";
        case AnomalyType::FridgeFailure: return "fridge_failure";
    }

    return "unknown";
}

std::optional<AnomalyType> anomaly_from_string(std::string_view text) {
    for (const auto t : kTypes) {
        if (to_string(t) == text) {
            return t;
        }
    }

    return std::nullopt;
}

const std::array<AnomalyType, 6>& all_anomaly_types() {
    return kTypes;
}

AnomalyEngine::AnomalyEngine(House& house, ISensorFaults& sensors, AnomalyConfig config, std::uint32_t seed)
    : house_(house), sensors_(sensors), config_(config), rng_(seed ^ 0x5eedu) {}

std::vector<std::string> AnomalyEngine::heated_rooms() const {
    std::vector<std::string> out;

    for (const auto& r : house_.rooms()) {
        if (r.config.heater_kw > 0 && r.config.role != RoomRole::Entrance) {
            out.push_back(r.config.id);
        }
    }

    return out;
}

std::int64_t AnomalyEngine::default_duration_ms(AnomalyType type) {
    auto minutes = [this](double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng_); };

    double m = 30;
    switch (type) {
        case AnomalyType::WindowOpen: m = minutes(20, 45); break;
        case AnomalyType::HeatingWindowOpen: m = minutes(30, 60); break;
        case AnomalyType::Intrusion: m = minutes(15, 30); break;
        case AnomalyType::StuckSensor: m = minutes(120, 360); break;
        case AnomalyType::SilentSensor: m = minutes(60, 180); break;
        case AnomalyType::FridgeFailure: m = minutes(240, 480); break;
    }

    return static_cast<std::int64_t>(m * kMsPerMinute);
}

bool AnomalyEngine::conflicts(const AnomalyRequest& r) const {
    return std::any_of(active_.begin(), active_.end(), [&](const Anomaly& a) {
        if (is_window(r.type) && is_window(a.type)) {
            return a.room == r.room;
        }

        if (is_sensor_fault(r.type) && is_sensor_fault(a.type)) {
            return a.sensor_topic == r.sensor_topic;
        }

        return a.type == r.type;
    });
}

std::string AnomalyEngine::inject(const AnomalyRequest& request, std::int64_t now_ms) {
    Anomaly a;

    a.type = request.type;
    a.requested_ms = now_ms;
    if (is_window(request.type)) {
        const auto rooms = heated_rooms();

        if (std::find(rooms.begin(), rooms.end(), request.room) == rooms.end()) {
            throw std::invalid_argument("unknown or unheated room '" + request.room + "'");
        }

        a.room = request.room;
    } else if (is_sensor_fault(request.type)) {
        const auto targets = sensors_.fault_targets();

        if (std::find(targets.begin(), targets.end(), request.sensor_topic) == targets.end()) {
            throw std::invalid_argument("unknown sensor '" + request.sensor_topic + "'");
        }

        if (request.type == AnomalyType::StuckSensor && !is_analog_topic(request.sensor_topic)) {
            throw std::invalid_argument("only analog sensors (temperature, humidity, power) can be stuck");
        }

        a.sensor_topic = request.sensor_topic;
        std::tie(a.room, a.sensor) = split_topic(request.sensor_topic);
    } else if (request.type == AnomalyType::Intrusion) {
        const int entrance = house_.index_of_role(RoomRole::Entrance);

        a.room = entrance >= 0 ? house_.room(static_cast<std::size_t>(entrance)).config.id : "";
    } else {
        const int kitchen = house_.index_of_role(RoomRole::Kitchen);

        a.room = kitchen >= 0 ? house_.room(static_cast<std::size_t>(kitchen)).config.id : "";
    }

    if (conflicts(request)) {
        throw std::invalid_argument(std::string(to_string(request.type)) + " already active on this target");
    }

    a.duration_ms = request.duration_min > 0 ? static_cast<std::int64_t>(request.duration_min * kMsPerMinute)
                                             : default_duration_ms(request.type);
    a.id = "evt-" + std::to_string(now_ms / 1000) + "-" + std::to_string(++counter_);

    if (a.type == AnomalyType::Intrusion) {
        house_.start_intrusion(now_ms, a.duration_ms);
    } else {
        start(a, now_ms);
    }

    active_.push_back(a);

    return a.id;
}

void AnomalyEngine::start(Anomaly& a, std::int64_t now_ms) {
    a.start_ms = now_ms;
    switch (a.type) {
        case AnomalyType::WindowOpen:
        case AnomalyType::HeatingWindowOpen:
            house_.set_window(static_cast<std::size_t>(house_.index_of(a.room)), true,
                              a.type == AnomalyType::HeatingWindowOpen);
            break;
        case AnomalyType::StuckSensor: sensors_.set_fault(a.sensor_topic, SensorFault::Stuck); break;
        case AnomalyType::SilentSensor: sensors_.set_fault(a.sensor_topic, SensorFault::Silent); break;
        case AnomalyType::FridgeFailure: house_.set_fridge_failed(true); break;
        case AnomalyType::Intrusion: break;
    }

    pending_events_.push_back({a, false});
}

void AnomalyEngine::finish(Anomaly& a, std::int64_t now_ms) {
    switch (a.type) {
        case AnomalyType::WindowOpen:
        case AnomalyType::HeatingWindowOpen:
            house_.set_window(static_cast<std::size_t>(house_.index_of(a.room)), false);
            break;
        case AnomalyType::StuckSensor:
        case AnomalyType::SilentSensor: sensors_.set_fault(a.sensor_topic, SensorFault::None); break;
        case AnomalyType::FridgeFailure: house_.set_fridge_failed(false); break;
        case AnomalyType::Intrusion: break;
    }

    if (a.start_ms >= 0) {
        a.end_ms = now_ms;
        pending_events_.push_back({a, true});
    }
}

void AnomalyEngine::clear_all(std::int64_t now_ms) {
    for (auto& a : active_) {
        if (a.type == AnomalyType::Intrusion) {
            house_.stop_intrusion(now_ms);
        }

        finish(a, now_ms);
    }

    active_.clear();
}

void AnomalyEngine::maybe_inject_random(std::int64_t now_ms) {
    std::exponential_distribution<double> gap(1.0 / std::max(config_.mean_interval_h, 0.1));

    if (next_random_ms_ < 0) {
        next_random_ms_ = now_ms + static_cast<std::int64_t>(gap(rng_) * kMsPerHour);

        return;
    }

    if (!config_.random_enabled || now_ms < next_random_ms_) {
        return;
    }

    next_random_ms_ = now_ms + static_cast<std::int64_t>(gap(rng_) * kMsPerHour);

    AnomalyRequest r{kTypes[std::uniform_int_distribution<std::size_t>(0, kTypes.size() - 1)(rng_)], "", "", 0.0};
    auto pick = [this](const std::vector<std::string>& v) {
        return v.empty() ? std::string() : v[std::uniform_int_distribution<std::size_t>(0, v.size() - 1)(rng_)];
    };

    if (is_window(r.type)) {
        r.room = pick(heated_rooms());
    } else if (is_sensor_fault(r.type)) {
        auto targets = sensors_.fault_targets();

        if (r.type == AnomalyType::StuckSensor) {
            std::erase_if(targets, [](const std::string& t) { return !is_analog_topic(t); });
        }

        r.sensor_topic = pick(targets);
    }

    try {
        inject(r, now_ms);
    } catch (const std::invalid_argument&) {
        // Target busy: skip this draw, the next one is already scheduled.
    }
}

std::vector<TruthEvent> AnomalyEngine::step(std::int64_t now_ms) {
    maybe_inject_random(now_ms);

    const auto& intruder = house_.intruder();

    for (auto& a : active_) {
        if (a.type == AnomalyType::Intrusion) {
            if (a.start_ms < 0 && intruder.active) {
                start(a, intruder.started_ms);
            } else if (a.start_ms >= 0 && !intruder.active) {
                finish(a, now_ms);
            } else if (a.start_ms < 0 && !intruder.pending && !intruder.active) {
                a.end_ms = now_ms;  // Cancelled before it started: no truth event.
            }
        } else if (now_ms >= a.start_ms + a.duration_ms) {
            finish(a, now_ms);
        }
    }

    std::erase_if(active_, [](const Anomaly& a) { return a.end_ms >= 0; });
    last_step_ms_ = now_ms;

    return std::exchange(pending_events_, {});
}

}
