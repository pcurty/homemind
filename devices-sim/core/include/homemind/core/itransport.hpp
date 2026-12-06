#pragma once
// On the host this is paho-mqtt-cpp; on an ESP32 it would wrap esp-mqtt or PubSubClient.
// Sensors and nodes never know which one they talk to.

#include <string_view>

namespace homemind::core {

class ITransport {
public:
    virtual ~ITransport() = default;

    /// Publishes `payload` on `topic`. Returns false if the message could not be handed to the
    /// network stack (e.g. disconnected). Must not throw.
    virtual bool publish(std::string_view topic, std::string_view payload, int qos = 0,
                         bool retain = false) = 0;

    [[nodiscard]] virtual bool is_connected() const = 0;
};

}
