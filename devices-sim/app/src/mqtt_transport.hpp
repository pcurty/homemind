#pragma once

#include <mqtt/async_client.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "homemind/core/itransport.hpp"

namespace homemind::app {

class MqttTransport final : public core::ITransport {
public:
    /// `status_topic` receives a retained "online" on every (re)connection and "offline" as Last Will,
    /// so subscribers know whether the devices are alive.
    MqttTransport(const std::string& server_uri, const std::string& client_id, std::string status_topic);
    ~MqttTransport() override;

    MqttTransport(const MqttTransport&) = delete;
    MqttTransport& operator=(const MqttTransport&) = delete;

    /// Blocks until connected, retrying every `retry` while `keep_trying()` returns true.
    /// After the first success, paho reconnects automatically.
    bool connect(const std::function<bool()>& keep_trying,
                 std::chrono::seconds retry = std::chrono::seconds(2));
    void disconnect();

    bool publish(std::string_view topic, std::string_view payload, int qos = 0, bool retain = false) override;
    [[nodiscard]] bool is_connected() const override;

    using MessageHandler = std::function<void(const std::string& topic, const std::string& payload)>;
    /// Exact-topic subscription, restored automatically after a reconnection. Handlers run on paho's thread.
    void subscribe(const std::string& topic, MessageHandler handler);
    void unsubscribe(const std::string& topic);

private:
    mqtt::async_client client_;
    mqtt::connect_options options_;
    std::string status_topic_;
    std::mutex subscriptions_mutex_;
    std::vector<std::pair<std::string, MessageHandler>> subscriptions_;
};

}
