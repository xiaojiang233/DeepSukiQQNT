#pragma once

#include "deepsuki/qqnt/protocol/entities.hpp"
#include "deepsuki/qqnt/protocol/group_fs.hpp"
#include "deepsuki/qqnt/session/bot_session.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace deepsuki::qqnt::runtime {

struct CachedOutboundMessage {
    std::uint64_t senderUin{0};
    std::string senderUid;
    std::string senderName;
    std::uint64_t time{0};
    std::vector<protocol::MessageSegment> segments;
};

struct PreparedOutbound {
    std::vector<protocol::MessageSegment> segments;
    std::optional<protocol::SendMessageResult> alreadySent;
};

void prepareOutboundSegments(
    const std::shared_ptr<session::BotSession>& session,
    protocol::ChatType chatType,
    std::uint64_t peerUin,
    std::string peerUid,
    std::vector<protocol::MessageSegment> segments,
    std::function<std::optional<CachedOutboundMessage>(std::int64_t)> lookup,
    std::function<void(std::expected<PreparedOutbound, std::string>)> callback);

void uploadGroupFileBytes(
    const std::shared_ptr<session::BotSession>& session,
    std::uint64_t groupUin,
    std::string folderId,
    std::string fileName,
    std::vector<std::uint8_t> bytes,
    std::function<void(std::expected<std::string, std::string>)> callback);

void uploadPrivateFileBytes(
    const std::shared_ptr<session::BotSession>& session,
    std::uint64_t peerUin,
    std::string peerUid,
    std::string fileName,
    std::vector<std::uint8_t> bytes,
    std::function<void(std::expected<protocol::SendMessageResult, std::string>)> callback);

} // namespace deepsuki::qqnt::runtime
