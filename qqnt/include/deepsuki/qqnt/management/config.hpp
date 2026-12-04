#pragma once

#include <expected>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

namespace deepsuki::qqnt::management {

// Only OneBot endpoint configuration is editable. All other config is preserved.
std::expected<nlohmann::json, std::string> readConfig(const std::string& path);
std::pair<std::string, bool> redactSignUrlForDisplay(std::string url);
std::expected<nlohmann::json, std::string> updateEndpoints(
    const std::string& path, const nlohmann::json& request, bool save);
std::expected<nlohmann::json, std::string> readSukiSetting(const std::string& path);
std::expected<nlohmann::json, std::string> saveSukiSetting(const std::string& path, const nlohmann::json& request);

} // namespace deepsuki::qqnt::management
