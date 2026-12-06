#include "mqtt_transport.hpp"

#include <spdlog/spdlog.h>

#include <thread>

namespace homemind::app {

MqttTransport::MqttTransport(const std::string& server_uri, const std::string& client_id,
                             std::string status_topic)
    : client_(server_uri, client_id), status_topic_(std::move(status_topic)) {
    options_ = mqtt::connect_options_builder::v3()
                   .clean_session(true)
                   .keep_alive_interval(std::chrono::seconds(20))
                   .connect_timeout(std::chrono::seconds(5))
                   .automatic_reconnect(std::chrono::seconds(1), std::chrono::seconds(30))
                   .will(mqtt::message(status_topic_, "offline", 1, true))
                   .finalize();

    client_.set_connected_handler([this](const std::string&) {
        spdlog::info("MQTT connected to {}", client_.get_server_uri());
        try {
            client_.publish(status_topic_, "online", 1, true);
            std::lock_guard lock(subscriptions_mutex_);
            for (const auto& [topic, handler] : subscriptions_) {
                client_.subscribe(topic, 1);
            }
        } catch (const mqtt::exception& e) {
            spdlog::warn("cannot restore session: {}", e.what());
        }
    });
    client_.set_message_callback([this](mqtt::const_message_ptr msg) {
        MessageHandler handler;
        {
            std::lock_guard lock(subscriptions_mutex_);
            for (const auto& [topic, h] : subscriptions_) {
                if (topic == msg->get_topic()) {
                    handler = h;
                }
            }
        }
        if (handler) {
            handler(msg->get_topic(), msg->get_payload_str());
        }
    });
    client_.set_connection_lost_handler([](const std::string& cause) {
        spdlog::warn("MQTT connection lost ({}), reconnecting...", cause.empty() ? "no reason" : cause);
    });
}

MqttTransport::~MqttTransport() { disconnect(); }

bool MqttTransport::connect(const std::function<bool()>& keep_trying, std::chrono::seconds retry) {
    while (keep_trying()) {
        try {
            spdlog::info("connecting to MQTT broker {}...", client_.get_server_uri());
            client_.connect(options_)->wait();
            return true;
        } catch (const mqtt::exception& e) {
            spdlog::warn("MQTT connect failed: {} — retrying in {}s", e.what(), retry.count());
        }
        // Sleep in small slices so that a shutdown request is honoured quickly.
        const auto until = std::chrono::steady_clock::now() + retry;
        while (keep_trying() && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    return false;
}

void MqttTransport::disconnect() {
    if (!client_.is_connected()) {
        return;
    }
    try {
        // Graceful shutdown: the LWT is not sent on a clean disconnect, so announce it ourselves.
        client_.publish(status_topic_, "offline", 1, true)->wait_for(std::chrono::seconds(2));
        client_.disconnect()->wait_for(std::chrono::seconds(2));
    } catch (const mqtt::exception& e) {
        spdlog::warn("MQTT disconnect: {}", e.what());
    }
}

bool MqttTransport::publish(std::string_view topic, std::string_view payload, int qos, bool retain) {
    if (!client_.is_connected()) {
        return false;
    }
    try {
        client_.publish(std::string(topic), payload.data(), payload.size(), qos, retain);
        return true;
    } catch (const mqtt::exception& e) {
        spdlog::debug("publish to {} failed: {}", topic, e.what());
        return false;
    }
}

bool MqttTransport::is_connected() const { return client_.is_connected(); }

void MqttTransport::subscribe(const std::string& topic, MessageHandler handler) {
    {
        std::lock_guard lock(subscriptions_mutex_);
        subscriptions_.emplace_back(topic, std::move(handler));
    }
    if (client_.is_connected()) {
        try {
            client_.subscribe(topic, 1)->wait_for(std::chrono::seconds(5));
        } catch (const mqtt::exception& e) {
            spdlog::warn("subscribe to {} failed: {}", topic, e.what());
        }
    }
}

void MqttTransport::unsubscribe(const std::string& topic) {
    {
        std::lock_guard lock(subscriptions_mutex_);
        std::erase_if(subscriptions_, [&](const auto& s) { return s.first == topic; });
    }
    if (client_.is_connected()) {
        try {
            client_.unsubscribe(topic);
        } catch (const mqtt::exception&) {
        }
    }
}

}
