#include "db_writer.hpp"

#include <spdlog/spdlog.h>

#include <map>
#include <pqxx/pqxx>
#include <utility>

#include "homemind/core/reading.hpp"

namespace homemind::gateway {

DbWriter::DbWriter(std::string url) : url_(std::move(url)) {}

DbWriter::~DbWriter() = default;

bool DbWriter::connected() const {
    return conn_ && conn_->is_open();
}

bool DbWriter::ensure_connected() {
    if (connected()) {
        return true;
    }

    try {
        conn_ = std::make_unique<pqxx::connection>(url_);
        spdlog::info("connected to PostgreSQL {} (server {})", conn_->dbname(), conn_->server_version());

        return true;
    } catch (const std::exception& e) {
        conn_.reset();
        spdlog::warn("database unavailable: {}", e.what());

        return false;
    }
}

void DbWriter::write(const std::vector<Item>& batch) {
    if (!ensure_connected()) {
        throw std::runtime_error("database unavailable");
    }

    try {
        pqxx::work tx(*conn_);
        // Latest metadata per series for the `sensors` catalogue (one upsert per series, not per row).
        std::map<std::pair<std::string, std::string>, const ReadingRow*> latest;

        {
            // COPY is the fastest ingestion path PostgreSQL offers.
            auto stream = pqxx::stream_to::table(tx, {"readings"},
                                                 {"ts", "room", "sensor", "device_id", "value", "unit", "received_at"});
            for (const auto& item : batch) {
                if (const auto* r = std::get_if<ReadingRow>(&item)) {
                    stream.write_values(core::format_iso8601_utc(r->ts_ms), r->room, r->sensor, r->device_id, r->value,
                                        r->unit, core::format_iso8601_utc(r->received_ms));

                    auto& slot = latest[{r->room, r->sensor}];

                    if (slot == nullptr || slot->ts_ms < r->ts_ms) {
                        slot = r;
                    }
                }
            }

            stream.complete();
        }

        for (const auto& [key, r] : latest) {
            tx.exec(
                "INSERT INTO sensors (room, sensor, device_id, unit, last_seen) VALUES ($1, $2, $3, $4, $5) "
                "ON CONFLICT (room, sensor) DO UPDATE SET device_id = EXCLUDED.device_id, unit = EXCLUDED.unit, "
                "last_seen = GREATEST(sensors.last_seen, EXCLUDED.last_seen)",
                pqxx::params{r->room, r->sensor, r->device_id, r->unit, core::format_iso8601_utc(r->ts_ms)});
        }

        for (const auto& item : batch) {
            if (const auto* t = std::get_if<TruthEventRow>(&item)) {
                std::optional<std::string> end;

                if (t->end_ms) {
                    end = core::format_iso8601_utc(*t->end_ms);
                }

                const auto opt = [](const std::string& s) { return s.empty() ? std::nullopt : std::optional(s); };

                // The end of an event arrives as a second message with the same id.
                tx.exec(
                    "INSERT INTO truth_events (id, type, room, sensor, start_ts, end_ts, details) "
                    "VALUES ($1, $2, $3, $4, $5, $6, $7::jsonb) "
                    "ON CONFLICT (id) DO UPDATE SET end_ts = COALESCE(EXCLUDED.end_ts, truth_events.end_ts), "
                    "details = truth_events.details || EXCLUDED.details",
                    pqxx::params{t->id, t->type, opt(t->room), opt(t->sensor), core::format_iso8601_utc(t->start_ms),
                                 end, t->details_json});
            }
        }

        tx.commit();
    } catch (const pqxx::broken_connection&) {
        conn_.reset();
        throw;
    } catch (const std::exception&) {
        if (conn_ && !conn_->is_open()) {
            conn_.reset();
        }

        throw;
    }
}

}
