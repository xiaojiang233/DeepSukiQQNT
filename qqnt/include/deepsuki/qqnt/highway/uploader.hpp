#pragma once

#include "deepsuki/qqnt/net/http_ws_util.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <vector>

namespace trantor {
class EventLoop;
}

namespace deepsuki::qqnt::highway {

// Posts prebuilt Highway frames to one HTTP endpoint, in order, without
// blocking the EventLoop. Frame bytes may contain a login signature; they are
// not written to logs and are released after each response.
void uploadHighwayFrames(
    trantor::EventLoop* loop,
    const net::ParsedEndpointUrl& endpoint,
    std::vector<std::vector<std::uint8_t>> frames,
    std::function<void(std::expected<void, std::string>)> callback);

} // namespace deepsuki::qqnt::highway
