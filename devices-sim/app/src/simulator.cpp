#include "simulator.hpp"

#include <spdlog/spdlog.h>

#include <nlohmann/json.hpp>
#include <stdexcept>

#include "homemind/core/reading.hpp"
#include "homemind/sim/sim_sensors.hpp"

namespace homemind::app {

namespace {

// The house owns its outdoor model, but the real-weather series must survive a world reset (new seed),
// so the house only gets a forwarding view of the Simulator-owned model.
class OutdoorView final : public sim::IOutdoorModel {
public:
    explicit OutdoorView(const sim::IOutdoorModel& model) : model_(model) {}
    [[nodiscard]] sim::OutdoorConditions at(std::int64_t ts_ms) const override { return model_.at(ts_ms); }
    [[nodiscard]] std::string_view source(std::int64_t ts_ms) const override { return model_.source(ts_ms); }

private:
    const sim::IOutdoorModel& model_;
};

std::string_view phase_name(sim::OccupantPhase phase) {
    switch (phase) {
        case sim::OccupantPhase::Home: return "home";
        case sim::OccupantPhase::Leaving: return "leaving";
        case sim::OccupantPhase::Away: return "away";
        case sim::OccupantPhase::Arriving: return "arriving";
    }
    return "unknown";
}

nlohmann::json anomaly_json(const sim::Anomaly& a) {
    nlohmann::json j = {{"id", a.id},
                        {"type", sim::to_string(a.type)},
                        {"room", a.room.empty() ? nlohmann::json(nullptr) : nlohmann::json(a.room)},
                        {"sensor", a.sensor.empty() ? nlohmann::json(nullptr) : nlohmann::json(a.sensor)},
                        {"start", a.start_ms >= 0 ? nlohmann::json(core::format_iso8601_utc(a.start_ms)) : nullptr},
                        {"end", a.end_ms >= 0 ? nlohmann::json(core::format_iso8601_utc(a.end_ms)) : nullptr}};
    j["details"] = {{"planned_duration_min", static_cast<double>(a.duration_ms) / 60'000.0},
                    {"requested", core::format_iso8601_utc(a.requested_ms)}};
    if (!a.sensor_topic.empty()) {
        j["details"]["topic"] = a.sensor_topic;
    }
    return j;
}

}

Simulator::Simulator(AppConfig config, core::ITransport& transport, std::int64_t start_ms)
    : config_(std::move(config)),
      transport_(transport),
      weather_(std::make_unique<sim::RealWeatherOutdoor>(config_.fallback_weather, config_.house.tz)),
      clock_(start_ms, config_.simulation.speed),
      physics_ms_(start_ms),
      seed_(config_.simulation.seed) {
    build_world(seed_);
}

Simulator::~Simulator() = default;

void Simulator::build_world(std::uint32_t seed) {
    const bool random = engine_ ? engine_->random_enabled() : config_.anomalies.random_enabled;
    engine_.reset();
    faultable_.clear();
    for (const auto& node : nodes_) {
        retired_stats_.published += node->stats().published;
        retired_stats_.dropped += node->stats().dropped;
    }
    nodes_.clear();
    house_ = std::make_unique<sim::House>(config_.house, config_.rooms, std::make_unique<OutdoorView>(*weather_), seed,
                                          physics_ms_);
    seed_ = seed;
    build_nodes();
    engine_ = std::make_unique<sim::AnomalyEngine>(*house_, *this, config_.anomalies, seed);
    engine_->set_random(random);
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

void Simulator::build_nodes() {
    const sim::House* h = house_.get();
    std::uint32_t index = 0;
    for (const auto& device : config_.devices) {
        auto node = std::make_unique<core::SensorNode>(transport_);
        const int room = h->index_of(device.location);
        if (room < 0 && device.location != "outdoor" && device.location != "meter") {
            throw std::runtime_error("unknown location '" + device.location + "'");
        }
        const auto r = static_cast<std::size_t>(room < 0 ? 0 : room);
        const bool outdoor = device.location == "outdoor";
        for (const auto& s : device.sensors) {
            const std::string topic = config_.mqtt.topic_prefix + "/" + device.location + "/" + s.type;
            const auto period_ms = static_cast<std::int64_t>(s.period_s * 1000.0);
            // Independent noise stream per sensor, all derived from the seed.
            const std::uint32_t seed = seed_ * 7919u + ++index;
            const sim::SimAnalogSensor::Params analog{s.noise_std, s.resolution, {period_ms, false}};
            const core::PublishPolicy binary{period_ms, true};

            std::unique_ptr<core::ISensor> sensor;
            const auto& id = device.device_id;
            if (s.type == "temperature") {
                auto src = outdoor ? std::function<double()>([h] { return h->outdoor().temperature_c; })
                                   : std::function<double()>([h, r] { return h->room(r).temperature_c; });
                sensor = std::make_unique<sim::SimAnalogSensor>(id, topic, "°C", src, analog, seed);
            } else if (s.type == "humidity") {
                auto src = outdoor ? std::function<double()>([h] { return h->outdoor().humidity_pct; })
                                   : std::function<double()>([h, r] { return h->room(r).humidity_pct; });
                sensor = std::make_unique<sim::SimAnalogSensor>(id, topic, "%", src, analog, seed);
            } else if (s.type == "power") {
                sensor = std::make_unique<sim::SimAnalogSensor>(id, topic, "W", [h] { return h->power_w(); }, analog,
                                                                seed);
            } else if (s.type == "motion") {
                sensor = std::make_unique<sim::SimBinarySensor>(id, topic, [h, r] { return h->room(r).motion; }, binary);
            } else if (s.type == "heater") {
                sensor = std::make_unique<sim::SimBinarySensor>(id, topic, [h, r] { return h->room(r).heater_on; },
                                                                binary);
            } else if (s.type == "door") {
                sensor = std::make_unique<sim::SimBinarySensor>(id, topic, [h] { return h->door_open(); }, binary);
            } else if (s.type == "alarm") {
                sensor = std::make_unique<sim::SimBinarySensor>(id, topic, [h] { return h->alarm_armed(); }, binary);
            } else {
                throw std::runtime_error("unsupported sensor type '" + s.type + "'");
            }
            auto faultable = std::make_unique<sim::FaultableSensor>(std::move(sensor));
            faultable_[topic] = faultable.get();
            node->add_sensor(std::move(faultable));
        }
        nodes_.push_back(std::move(node));
    }
}

bool Simulator::set_fault(const std::string& topic, sim::SensorFault fault) {
    const auto it = faultable_.find(topic);
    if (it == faultable_.end()) {
        return false;
    }
    it->second->set_fault(fault);
    return true;
}

std::vector<std::string> Simulator::fault_targets() const {
    std::vector<std::string> out;
    for (const auto& [topic, sensor] : faultable_) {
        out.push_back(topic);
    }
    return out;
}

void Simulator::poll_nodes() {
    for (auto& node : nodes_) {
        node->poll(physics_ms_);
    }
}

void Simulator::publish_truth(const std::vector<sim::TruthEvent>& events) {
    const std::string topic = config_.mqtt.topic_prefix + "/_truth/events";
    for (const auto& e : events) {
        auto j = anomaly_json(e.anomaly);
        j["status"] = e.ended ? "ended" : "started";
        // QoS 1: the evaluation of the AI depends on every ground-truth event reaching the database.
        transport_.publish(topic, j.dump(), 1, false);
        spdlog::info("truth: {} {} ({}{})", sim::to_string(e.anomaly.type), e.ended ? "ended" : "started",
                     e.anomaly.room, e.anomaly.sensor.empty() ? "" : "/" + e.anomaly.sensor);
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
        publish_truth(engine_->step(physics_ms_));
        poll_nodes();
    }
}

CommandResult Simulator::handle_command(const std::string& payload) {
    const auto j = nlohmann::json::parse(payload, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("cmd") || !j["cmd"].is_string()) {
        return {false, "", "invalid command: expected {\"cmd\": ...}"};
    }
    const std::string cmd = j["cmd"].get<std::string>();
    try {
        if (cmd == "speed") {
            const double v = j.at("value").get<double>();
            if (v <= 0 || v > 3600) {
                return {false, cmd, "speed must be in (0, 3600]"};
            }
            clock_.set_speed(v);
            return {true, cmd, fmt::format("speed set to x{}", v)};
        }
        if (cmd == "pause" || cmd == "resume") {
            clock_.set_paused(cmd == "pause");
            return {true, cmd, cmd == "pause" ? "simulation paused" : "simulation resumed"};
        }
        if (cmd == "seed") {
            const auto seed = j.at("value").get<std::uint32_t>();
            engine_->clear_all(physics_ms_);
            publish_truth(engine_->step(physics_ms_));
            build_world(seed);
            house_->step(physics_ms_, 0.0);
            return {true, cmd, fmt::format("world restarted with seed {}", seed)};
        }
        if (cmd == "random_anomalies") {
            engine_->set_random(j.at("value").get<bool>());
            return {true, cmd, engine_->random_enabled() ? "random anomalies on" : "random anomalies off"};
        }
        if (cmd == "clear") {
            engine_->clear_all(physics_ms_);
            publish_truth(engine_->step(physics_ms_));
            return {true, cmd, "all anomalies ended"};
        }
        if (cmd == "inject") {
            const auto type = sim::anomaly_from_string(j.at("type").get<std::string>());
            if (!type) {
                return {false, cmd, "unknown anomaly type"};
            }
            sim::AnomalyRequest req{*type, j.value("room", ""), "", j.value("duration_min", 0.0)};
            std::string sensor = j.value("sensor", "");
            const std::string& prefix = config_.mqtt.topic_prefix;
            if (!sensor.empty() && sensor.find('/') == std::string::npos) {
                sensor = req.room + "/" + sensor;  // {"room": "kitchen", "sensor": "temperature"}
            }
            if (!sensor.empty() && sensor.rfind(prefix + "/", 0) != 0) {
                sensor = prefix + "/" + sensor;
            }
            req.sensor_topic = sensor;
            const std::string id = engine_->inject(req, physics_ms_);
            publish_truth(engine_->step(physics_ms_));
            return {true, cmd, fmt::format("{} injected ({})", sim::to_string(*type), id)};
        }
    } catch (const nlohmann::json::exception& e) {
        return {false, cmd, std::string("bad arguments: ") + e.what()};
    } catch (const std::invalid_argument& e) {
        return {false, cmd, e.what()};
    }
    return {false, cmd, "unknown command '" + cmd + "'"};
}

std::string Simulator::state_json(std::int64_t wall_ms) const {
    const auto& h = *house_;
    const auto& occ = h.occupant();
    nlohmann::json rooms = nlohmann::json::array();
    nlohmann::json heated = nlohmann::json::array();
    for (const auto& r : h.rooms()) {
        rooms.push_back({{"id", r.config.id},
                         {"name", r.config.name},
                         {"temperature_c", r.temperature_c},
                         {"humidity_pct", r.humidity_pct},
                         {"setpoint_c", r.thermostat.setpoint()},
                         {"heater_on", r.heater_on},
                         {"motion", r.motion},
                         {"window_open", r.window_open},
                         {"heater_forced", r.heater_forced}});
        if (r.config.heater_kw > 0 && r.config.role != sim::RoomRole::Entrance) {
            heated.push_back(r.config.id);
        }
    }
    nlohmann::json anomalies = nlohmann::json::array();
    for (const auto& a : engine_->active()) {
        anomalies.push_back(anomaly_json(a));
    }
    nlohmann::json types = nlohmann::json::array();
    for (const auto t : sim::all_anomaly_types()) {
        types.push_back(sim::to_string(t));
    }
    const auto& in = h.intruder();
    const auto st = stats();
    nlohmann::json j = {
        {"wall_ts", wall_ms},
        {"sim_ts", core::format_iso8601_utc(physics_ms_)},
        {"sim_ms", physics_ms_},
        {"speed", clock_.speed()},
        {"paused", clock_.paused()},
        {"seed", seed_},
        {"weather_source", h.outdoor_source()},
        {"outdoor", {{"temperature_c", h.outdoor().temperature_c}, {"humidity_pct", h.outdoor().humidity_pct}}},
        {"occupant",
         {{"phase", phase_name(occ.phase)},
          {"activity", sim::to_string(occ.activity)},
          {"room", occ.room >= 0 ? nlohmann::json(h.room(static_cast<std::size_t>(occ.room)).config.id) : nullptr},
          {"asleep", occ.asleep}}},
        {"alarm_armed", h.alarm_armed()},
        {"door_open", h.door_open()},
        {"power_w", h.power_w()},
        {"appliances",
         {{"fridge", h.fridge().running()},
          {"fridge_failed", h.fridge().failed()},
          {"oven", h.oven().on()},
          {"hob", h.hob().on()},
          {"kettle", h.kettle().on()},
          {"tv", h.tv_on()},
          {"lights", h.lights_on()}}},
        {"intruder",
         {{"active", in.active},
          {"pending", in.pending},
          {"room", in.active && in.room >= 0 ? nlohmann::json(h.room(static_cast<std::size_t>(in.room)).config.id)
                                             : nullptr}}},
        {"rooms", rooms},
        {"anomalies", anomalies},
        {"random_anomalies", engine_->random_enabled()},
        {"stats", {{"published", st.published}, {"dropped", st.dropped}}},
        {"catalog", {{"heated_rooms", heated}, {"fault_sensors", fault_targets()}, {"anomaly_types", types}}},
    };
    return j.dump();
}

void Simulator::publish_state(std::int64_t wall_ms) {
    // Retained: a UI opened later, or the simulator itself after a restart, immediately gets the last state.
    transport_.publish(config_.mqtt.topic_prefix + "/_sim/state", state_json(wall_ms), 0, true);
}

core::NodeStats Simulator::stats() const {
    core::NodeStats total = retired_stats_;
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
    return fmt::format("{:02d}/{:02d} {:05.2f}h x{} | out={:.1f}°C ({}) |{} | {} @ {} | {:.0f} W | anomalies={} | pub={}",
                       local.date.day, local.date.month, local.hour, clock_.speed(), h.outdoor().temperature_c,
                       h.outdoor_source(), temps, sim::to_string(occ.activity),
                       occ.room >= 0 ? h.room(static_cast<std::size_t>(occ.room)).config.id : "-", h.power_w(),
                       engine_->active().size(), st.published);
}

}
