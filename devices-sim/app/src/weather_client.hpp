#pragma once

#include <condition_variable>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include "config.hpp"
#include "homemind/sim/outdoor.hpp"

namespace homemind::app {

[[nodiscard]] std::string open_meteo_url(const WeatherConfig& config);

/// Parses an Open-Meteo `hourly` response requested with `timeformat=unixtime`.
/// Throws std::runtime_error on malformed input; null values (missing hours) are skipped.
[[nodiscard]] std::vector<sim::WeatherSample> parse_open_meteo(const std::string& body);

/// Blocking HTTPS GET with a timeout. Returns std::nullopt on any network or HTTP error.
[[nodiscard]] std::optional<std::string> http_get(const std::string& url, long timeout_s);

/// Refreshes the real-weather series in the background. The first fetch is synchronous so that the
/// simulation starts with real data when Internet is available.
class WeatherUpdater {
public:
    WeatherUpdater(WeatherConfig config, sim::RealWeatherOutdoor& target);
    ~WeatherUpdater();
    WeatherUpdater(const WeatherUpdater&) = delete;
    WeatherUpdater& operator=(const WeatherUpdater&) = delete;

    bool fetch_once();

private:
    void run(std::stop_token stop);

    WeatherConfig config_;
    sim::RealWeatherOutdoor& target_;
    std::mutex mutex_;
    std::condition_variable_any cv_;
    std::jthread thread_;
};

}
