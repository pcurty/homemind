#include "weather_client.hpp"

#include <curl/curl.h>
#include <spdlog/spdlog.h>

#include <chrono>
#include <cstdio>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace homemind::app {

namespace {

std::size_t append_body(char* data, std::size_t size, std::size_t count, void* user) {
    static_cast<std::string*>(user)->append(data, size * count);

    return size * count;
}

}

std::string open_meteo_url(const WeatherConfig& config) {
    char buf[320];

    // past_days covers a simulation started a little in the past; 16 days is the API forecast maximum.
    std::snprintf(buf, sizeof(buf),
                  "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
                  "&hourly=temperature_2m,relative_humidity_2m&past_days=2&forecast_days=16"
                  "&timezone=GMT&timeformat=unixtime",
                  config.latitude, config.longitude);

    return buf;
}

std::vector<sim::WeatherSample> parse_open_meteo(const std::string& body) {
    try {
        const auto json = nlohmann::json::parse(body);
        const auto& hourly = json.at("hourly");
        const auto& times = hourly.at("time");
        const auto& temps = hourly.at("temperature_2m");
        const auto& rh = hourly.at("relative_humidity_2m");

        if (times.size() != temps.size() || times.size() != rh.size()) {
            throw std::runtime_error("hourly arrays have different lengths");
        }

        std::vector<sim::WeatherSample> out;

        out.reserve(times.size());
        for (std::size_t i = 0; i < times.size(); ++i) {
            if (temps[i].is_null() || rh[i].is_null()) {
                continue;
            }

            out.push_back({times[i].get<std::int64_t>() * 1000, temps[i].get<double>(), rh[i].get<double>()});
        }

        return out;
    } catch (const nlohmann::json::exception& e) {
        throw std::runtime_error(std::string("invalid Open-Meteo response: ") + e.what());
    }
}

std::optional<std::string> http_get(const std::string& url, long timeout_s) {
    CURL* curl = curl_easy_init();

    if (curl == nullptr) {
        return std::nullopt;
    }

    std::string body;

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, append_body);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "homemind-devices-sim/1.0");
    // Required when other threads exist: libcurl must not use signals for its timeouts.
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode rc = curl_easy_perform(curl);
    long status = 0;

    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    if (rc != CURLE_OK) {
        spdlog::warn("weather request failed: {}", curl_easy_strerror(rc));

        return std::nullopt;
    }

    if (status != 200) {
        spdlog::warn("weather request returned HTTP {}", status);

        return std::nullopt;
    }

    return body;
}

WeatherUpdater::WeatherUpdater(WeatherConfig config, sim::RealWeatherOutdoor& target)
    : config_(config), target_(target) {
    fetch_once();
    thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
}

WeatherUpdater::~WeatherUpdater() {
    thread_.request_stop();
    cv_.notify_all();
}

bool WeatherUpdater::fetch_once() {
    const auto body = http_get(open_meteo_url(config_), 10);

    if (!body) {
        spdlog::warn("real weather unavailable, using the synthetic outdoor curve");

        return false;
    }

    try {
        auto samples = parse_open_meteo(*body);

        spdlog::info("Open-Meteo: {} hourly samples for ({:.2f}, {:.2f})", samples.size(), config_.latitude,
                     config_.longitude);
        target_.set_series(std::move(samples));

        return true;
    } catch (const std::exception& e) {
        spdlog::warn("{}", e.what());

        return false;
    }
}

void WeatherUpdater::run(std::stop_token stop) {
    const auto period = std::chrono::duration<double, std::ratio<60>>(config_.refresh_min);

    while (!stop.stop_requested()) {
        std::unique_lock lock(mutex_);

        if (cv_.wait_for(lock, stop, period, [] { return false; })) {
            break;
        }

        lock.unlock();
        if (!stop.stop_requested()) {
            fetch_once();
        }
    }
}

}
