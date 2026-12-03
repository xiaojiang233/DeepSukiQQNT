#pragma once

#include "deepsuki/qqnt/onebot11/server.hpp"

#include <expected>
#include <string>
#include <vector>

namespace deepsuki::qqnt::onebot11 {

struct EndpointConfig {
    std::string name;
    std::string type;
    OneBot11Config server;
};

[[nodiscard]] std::expected<std::vector<EndpointConfig>, std::string>
parseEndpoints(const nlohmann::json& onebot);

} // namespace deepsuki::qqnt::onebot11
