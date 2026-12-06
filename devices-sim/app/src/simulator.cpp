#include "simulator.hpp"

#include <spdlog/spdlog.h>

#include <stdexcept>

#include "homemind/core/reading.hpp"
#include "homemind/sim/sim_sensors.hpp"

namespace homemind::app {

Simulator::Simulator(AppConfig config, core::ITransport& transport, std::int64_t start_ms)
    : config_(std::move(config)), clock_(start_ms, config_.simulation.speed), physics_ms_(start_ms) {
    auto weather = std::make_unique<sim::RealWeatherOutdoor>(config_.fallback_weather, config_.house.tz);
    weather_ = weather.get();
    house_ = std::make_unique<sim::House>(config_.house, config_.rooms, std::move(weather), config_.simulation.seed,
                                          start_ms);
    build_nodes(transport);
}

void Simulator::start_weather() {
    if (config_.weather.enabled) {
        weather_updater_ = std::make_unique<WeatherUpdater>(config_.weather, *weather_);
    } else {
        spdlog::info("real weather disabled, using the synthetic outdoor curve");
    }
    house_->step(physics_ms_, 0.0);
    poll_nodes();
}

void Simulator::build_nodes(core::ITransport& transport) {
    const sim::House* h = house_.get();
    std::uint32_t index = 0;
    for (const auto& device : config_.devices) {
        auto node = std::make_unique<core::SensorNode>(transport);
        const int room = h->index_of(device.location);
        if (room < 0 && device.location != "outdoor" && device.location != "meter") {
            throw std::runtime_error("unknown location '" + device.location + "'");
        }
        const auto r = static_cast<std::size_t>(room < 0 ? 0 : room);
        for (const auto& s : device.sensors) {
            const std::string topic = config_.mqtt.topic_prefix + "/" + device.location + "/" + s.type;
            const auto period_ms = static_cast<std::int64_t>(s.period_s * 1000.0);
            // Independent noise stream per sensor, all derived from the global seed.
            const std::uint32_t seed = config_.simulation.seed * 7919u + ++index;
            const sim::SimAnalogSensor::Params analog{s.noise_std, s.resolution, {period_ms, false}};
            const core::PublishPolicy binary{period_ms, true};

            std::unique_ptr<core::ISensor> sensor;
            if (s.type == "temperature") {
                auto src = device.location == "outdoor" ? std::function<double()>([h] { return h->outdoor().temperature_c; })
                                                        : std::function<double()>([h, r] { return h->room(r).temperature_c; });
                sensor = std::make_unique<sim::SimAnalogSensor>(device.device_id, topic, "°C", src, analog, seed);
            } else if (s.type == "humidity") {
                auto src = device.location == "outdoor" ? std::function<double()>([h] { return h->outdoor().humidity_pct; })
                                                        : std::function<double()>([h, r] { return h->room(r).humidity_pct; });
                sensor = std::make_unique<sim::SimAnalogSensor>(device.device_id, topic, "%", src, analog, seed);
            } else if (s.type == "power") {
                sensor = std::make_unique<sim::SimAnalogSensor>(device.device_id, topic, "W",
                                                                [h] { return h->power_w(); }, analog, seed);
            } else if (s.type == "motion") {
                sensor = std::make_unique<sim::SimBinarySensor>(device.device_id, topic,
                                                                [h, r] { return h->room(r).motion; }, binary);
            } else if (s.type == "heater") {
                sensor = std::make_unique<sim::SimBinarySensor>(device.device_id, topic,
                                                                [h, r] { return h->room(r).heater_on; }, binary);
            } else if (s.type == "door") {
                sensor = std::make_unique<sim::SimBinarySensor>(device.device_id, topic,
                                                                [h] { return h->door_open(); }, binary);
            } else if (s.type == "alarm") {
                sensor = std::make_unique<sim::SimBinarySensor>(device.device_id, topic,
                                                                [h] { return h->alarm_armed(); }, binary);
            } else {
                throw std::runtime_error("unsupported sensor type '" + s.type + "'");
            }
            spdlog::info("  {:<28} {:<22} every {:>4.0f}s", topic, device.device_id, s.period_s);
            node->add_sensor(std::move(sensor));
        }
        nodes_.push_back(std::move(node));
    }
}

void Simulator::poll_nodes() {
    for (auto& node : nodes_) {
        node->poll(physics_ms_);
    }
}

void Simulator::advance(double wall_dt_s) {
    clock_.advance(wall_dt_s);
    const double step_s = config_.simulation.physics_step_s;
    const auto step_ms = static_cast<std::int64_t>(step_s * 1000.0);
    // Fixed-step integration: same results whatever the real-time tick jitter.
    while (physics_ms_ + step_ms <= clock_.now_ms()) {
        physics_ms_ += step_ms;
        house_->step(physics_ms_, step_s);
        poll_nodes();
    }
}

core::NodeStats Simulator::stats() const {
    core::NodeStats total;
    for (const auto& node : nodes_) {
        total.published += node->stats().published;
        total.dropped += node->stats().dropped;
    }
    return total;
}

std::string Simulator::status_line() const {
    const auto& h = *house_;
    std::string temps;
    for (const auto& r : h.rooms()) {
        temps += fmt::format(" {}={:.1f}°C{}", r.config.id, r.temperature_c, r.heater_on ? "*" : "");
    }
    const auto& occ = h.occupant();
    const auto local = sim::to_local(physics_ms_, h.time_zone());
    const auto st = stats();
    return fmt::format("{:02d}/{:02d} {:05.2f}h | out={:.1f}°C ({}) |{} | {} @ {} | {:.0f} W | pub={} drop={}",
                       local.date.day, local.date.month, local.hour, h.outdoor().temperature_c, h.outdoor_source(),
                       temps, sim::to_string(occ.activity), occ.room >= 0 ? h.room(static_cast<std::size_t>(occ.room)).config.id : "-",
                       h.power_w(), st.published, st.dropped);
}

}
