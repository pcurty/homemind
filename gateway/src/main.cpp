// gateway — subscribes to every HomeMind sensor topic and stores the readings in TimescaleDB.
// Configuration (environment): MQTT_HOST, MQTT_PORT, DATABASE_URL, BATCH_MAX, FLUSH_MS.

#include <mqtt/async_client.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <nlohmann/json.hpp>
#include <thread>

#include "bounded_queue.hpp"
#include "db_writer.hpp"
#include "message.hpp"

namespace {

using namespace homemind::gateway;
using namespace std::chrono_literals;

std::atomic<bool> g_stop{false};
void on_signal(int) {
    g_stop.store(true);
}

std::string env_or(const char* name, const std::string& fallback) {
    const char* v = std::getenv(name);

    return v && *v ? v : fallback;
}

std::int64_t now_ms() {
    using namespace std::chrono;

    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

struct Stats {
    std::atomic<std::uint64_t> received{0};
    std::atomic<std::uint64_t> rejected{0};
    std::atomic<std::uint64_t> dropped{0};
    std::atomic<std::uint64_t> inserted{0};
    std::atomic<std::uint64_t> truth_events{0};
    std::atomic<std::uint64_t> db_errors{0};
    std::atomic<bool> db_connected{false};
    std::mutex batch_mutex;
    std::size_t last_batch_rows{0};
    double last_batch_ms{0};
    double latency_ms{0};  ///< Mean MQTT reception -> database commit delay of the last batch.
};

void writer_loop(DbWriter& db, BoundedQueue<Item>& queue, Stats& stats, std::size_t batch_max,
                 std::chrono::milliseconds flush) {
    std::vector<Item> batch;
    while (!g_stop.load()) {
        batch.clear();
        if (queue.drain(batch, batch_max, flush) == 0) {
            stats.db_connected = db.ensure_connected();
            continue;
        }

        const auto t0 = std::chrono::steady_clock::now();

        try {
            db.write(batch);
        } catch (const std::exception& e) {
            ++stats.db_errors;
            stats.db_connected = db.connected();
            spdlog::warn("batch of {} rows not written ({}), retrying", batch.size(), e.what());
            queue.requeue_front(batch);
            std::this_thread::sleep_for(2s);
            continue;
        }

        stats.db_connected = true;

        const double write_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        const std::int64_t committed = now_ms();

        double latency_sum = 0;

        std::size_t readings = 0;

        for (const auto& item : batch) {
            if (const auto* r = std::get_if<ReadingRow>(&item)) {
                latency_sum += static_cast<double>(committed - r->received_ms);
                ++readings;
            } else {
                ++stats.truth_events;
            }
        }

        stats.inserted += readings;

        std::lock_guard lock(stats.batch_mutex);

        stats.last_batch_rows = batch.size();
        stats.last_batch_ms = write_ms;
        stats.latency_ms = readings ? latency_sum / static_cast<double>(readings) : 0.0;
    }

    // Flush what is still queued so that a clean shutdown loses nothing.
    batch.clear();
    queue.drain(batch, std::numeric_limits<std::size_t>::max(), std::chrono::milliseconds(0));
    if (!batch.empty()) {
        try {
            db.write(batch);
            spdlog::info("flushed {} queued rows before exiting", batch.size());
        } catch (const std::exception& e) {
            spdlog::warn("final flush failed: {}", e.what());
        }
    }
}

}

int main() {
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    spdlog::set_pattern("%Y-%m-%d %H:%M:%S.%e [%^%l%$] %v");

    const std::string prefix = env_or("MQTT_TOPIC_PREFIX", "home");
    const std::string uri = "tcp://" + env_or("MQTT_HOST", "localhost") + ":" + env_or("MQTT_PORT", "1883");
    const std::string db_url = env_or("DATABASE_URL", "postgresql://homemind:homemind@localhost:5432/homemind");
    const auto batch_max = static_cast<std::size_t>(std::stoul(env_or("BATCH_MAX", "2000")));
    const auto flush = std::chrono::milliseconds(std::stoi(env_or("FLUSH_MS", "500")));
    const std::string truth_topic = prefix + "/_truth/events";
    const std::string status_topic = prefix + "/_gateway/status";

    Stats stats;
    BoundedQueue<Item> queue(200'000);
    DbWriter db(db_url);

    mqtt::async_client client(uri, "homemind-gateway");
    const auto options = mqtt::connect_options_builder::v3()
                             .clean_session(true)
                             .keep_alive_interval(20s)
                             .automatic_reconnect(1s, 30s)
                             .will(mqtt::message(status_topic, "offline", 1, true))
                             .finalize();

    client.set_connected_handler([&](const std::string&) {
        spdlog::info("MQTT connected to {}, subscribing to {}/#", uri, prefix);
        client.subscribe(prefix + "/#", 0);
        client.publish(status_topic, "online", 1, true);
    });
    client.set_message_callback([&](mqtt::const_message_ptr msg) {
        const std::string& topic = msg->get_topic();
        const std::int64_t received = now_ms();
        std::string error;

        if (topic == truth_topic) {
            if (auto row = parse_truth_event(msg->get_payload_str(), &error)) {
                ++stats.received;
                if (!queue.push(std::move(*row))) {
                    ++stats.dropped;
                }
            } else {
                ++stats.rejected;
                spdlog::warn("rejected truth event: {}", error);
            }

            return;
        }

        const auto sensor_topic = parse_sensor_topic(topic, prefix);

        if (!sensor_topic) {
            return;  // Internal topics (simulator state, AI output...) are not sensor data.
        }

        ++stats.received;
        if (auto row = parse_reading(*sensor_topic, msg->get_payload_str(), received, &error)) {
            if (!queue.push(std::move(*row))) {
                ++stats.dropped;
            }
        } else {
            ++stats.rejected;
            spdlog::debug("rejected {}: {}", topic, error);
        }
    });

    while (!g_stop.load()) {
        try {
            client.connect(options)->wait();
            break;
        } catch (const mqtt::exception& e) {
            spdlog::warn("MQTT connect to {} failed: {} — retrying", uri, e.what());
            for (int i = 0; i < 20 && !g_stop.load(); ++i) {
                std::this_thread::sleep_for(100ms);
            }
        }
    }

    std::thread writer(writer_loop, std::ref(db), std::ref(queue), std::ref(stats), batch_max, flush);

    std::uint64_t prev_received = 0, prev_inserted = 0;
    auto prev = std::chrono::steady_clock::now();
    auto next_log = prev + 10s;

    while (!g_stop.load()) {
        std::this_thread::sleep_for(1s);

        const auto now = std::chrono::steady_clock::now();
        const double dt = std::chrono::duration<double>(now - prev).count();

        prev = now;

        const std::uint64_t received = stats.received, inserted = stats.inserted;
        nlohmann::json j = {
            {"wall_ts", now_ms()},
            {"received", received},
            {"inserted", inserted},
            {"rejected", stats.rejected.load()},
            {"dropped", stats.dropped.load()},
            {"db_errors", stats.db_errors.load()},
            {"truth_events", stats.truth_events.load()},
            {"queue", queue.size()},
            {"db_connected", stats.db_connected.load()},
            {"rate_in", static_cast<double>(received - prev_received) / dt},
            {"rate_db", static_cast<double>(inserted - prev_inserted) / dt},
        };

        {
            std::lock_guard lock(stats.batch_mutex);
            j["last_batch_rows"] = stats.last_batch_rows;
            j["last_batch_ms"] = stats.last_batch_ms;
            j["latency_ms"] = stats.latency_ms;
        }

        prev_received = received;
        prev_inserted = inserted;
        if (client.is_connected()) {
            try {
                client.publish(prefix + "/_gateway/stats", j.dump(), 0, false);
            } catch (const mqtt::exception&) {
            }
        }

        if (now >= next_log) {
            next_log = now + 10s;
            spdlog::info("received={} inserted={} rejected={} queue={} db={} latency={:.0f}ms", received, inserted,
                         stats.rejected.load(), queue.size(), stats.db_connected.load() ? "up" : "down",
                         j["latency_ms"].get<double>());
        }
    }

    writer.join();
    try {
        client.publish(status_topic, "offline", 1, true)->wait_for(2s);
        client.disconnect()->wait_for(2s);
    } catch (const mqtt::exception&) {
    }

    spdlog::info("gateway stopped ({} rows inserted)", stats.inserted.load());

    return EXIT_SUCCESS;
}
