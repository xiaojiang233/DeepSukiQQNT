#pragma once

#include "deepsuki/qqnt/protocol/long_msg.hpp"

#include <cstddef>
#include <expected>
#include <functional>
#include <string>
#include <vector>

namespace deepsuki::qqnt::runtime::detail {

using ForwardImageResult = std::expected<void, std::string>;
using ForwardImageUploader = std::function<void(
    protocol::MessageSegment&, std::function<void(ForwardImageResult)>)>;

// Only inline nodes are eligible for fresh uploads; cached references retain
// their original elements. The uploader must fill preparedElems on success.
void prepareForwardImages(
    std::vector<protocol::ForwardNode> nodes,
    std::vector<std::size_t> inlineNodes,
    ForwardImageUploader upload,
    std::function<void(std::expected<std::vector<protocol::ForwardNode>, std::string>)> callback);

} // namespace deepsuki::qqnt::runtime::detail
