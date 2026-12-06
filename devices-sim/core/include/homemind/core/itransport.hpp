#pragma once

#include <string_view>

namespace homemind::core {

class ITransport {
public:
    virtual ~ITransport() = default;

    virtual bool publish(std::string_view topic, std::string_view payload, int qos = 0,
                         bool retain = false) = 0;

    [[nodiscard]] virtual bool is_connected() const = 0;
};

}
