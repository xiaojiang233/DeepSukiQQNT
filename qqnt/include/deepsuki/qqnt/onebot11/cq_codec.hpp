#pragma once

#include "deepsuki/qqnt/protocol/entities.hpp"

#include <nlohmann/json.hpp>

#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::onebot11 {

[[nodiscard]] std::string escapeCqText(std::string_view text);
[[nodiscard]] std::string escapeCqParam(std::string_view value);
[[nodiscard]] std::string unescapeCq(std::string_view text);

[[nodiscard]] std::vector<protocol::MessageSegment> parseCqString(
    std::string_view input,
    bool autoEscape = false);

[[nodiscard]] std::expected<std::vector<protocol::MessageSegment>, std::string> parseMessageJson(
    const nlohmann::json& messageValue,
    bool autoEscape = false);

[[nodiscard]] nlohmann::json segmentsToJsonArray(
    const std::vector<protocol::MessageSegment>& segments);

[[nodiscard]] std::string segmentsToCqString(
    const std::vector<protocol::MessageSegment>& segments);

}  // namespace deepsuki::qqnt::onebot11
