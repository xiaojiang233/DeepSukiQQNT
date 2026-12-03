#pragma once

#include "deepsuki/qqnt/protocol/entities.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::protocol {

struct OutboundMessageTarget {
    ChatType chatType{ChatType::Group};
    uint64_t groupUin{0};
    uint64_t peerUin{0};
    std::string peerUid;
};

// MessageSvc.PbSendMsg
[[nodiscard]] std::vector<uint8_t> buildSendMsgRequest(
    const OutboundMessageTarget& target,
    std::span<const MessageSegment> segments,
    uint64_t clientSequence,
    uint32_t random);

[[nodiscard]] std::expected<SendMessageResult, std::string> parseSendMsgResponse(
    std::span<const uint8_t> payload);

// CommonMessage & OlPushService.MsgPush
[[nodiscard]] std::expected<BotMessage, std::string> parseCommonMessage(
    std::span<const uint8_t> commonMessagePayload,
    uint64_t selfUin = 0);

[[nodiscard]] std::expected<PushEvent, std::string> parseMsgPush(
    std::span<const uint8_t> msgPushPayload,
    uint64_t selfUin = 0);

struct ParsedMsgPushPacket {
    std::expected<PushEvent, std::string> event{
        std::unexpected(std::string("MsgPush not parsed"))};
    uint32_t pushFlag{0};
    std::vector<uint8_t> pushToken;
};

[[nodiscard]] ParsedMsgPushPacket parseMsgPushPacket(
    std::span<const uint8_t> msgPushPayload,
    uint64_t selfUin = 0);

// trpc.msg.olpush.OlPushService.SsoPushAck
[[nodiscard]] std::vector<uint8_t> buildSsoPushAckRequest(
    std::span<const uint8_t> pushToken);

// Single Elem encode helper
[[nodiscard]] std::vector<std::vector<uint8_t>> encodeSegmentElems(
    const MessageSegment& segment,
    bool isGroup);

// History fetching
[[nodiscard]] std::vector<uint8_t> buildGetGroupMsgRequest(
    uint64_t groupUin,
    uint64_t startSequence,
    uint64_t endSequence,
    uint32_t filter = 1);
[[nodiscard]] std::expected<std::vector<BotMessage>, std::string> parseGetGroupMsgResponse(
    std::span<const uint8_t> payload,
    uint64_t selfUin = 0);

[[nodiscard]] std::vector<uint8_t> buildGetC2CMsgRequest(
    std::string_view peerUid,
    uint64_t startSequence,
    uint64_t endSequence,
    std::optional<uint64_t> peerUin = std::nullopt);
[[nodiscard]] std::expected<std::vector<BotMessage>, std::string> parseGetC2CMsgResponse(
    std::span<const uint8_t> payload,
    uint64_t selfUin = 0);

[[nodiscard]] std::vector<uint8_t> buildGetRoamMsgRequest(
    std::string_view peerUid,
    uint32_t time,
    uint32_t count = 20,
    uint32_t direction = 2);
[[nodiscard]] std::expected<std::vector<BotMessage>, std::string> parseGetRoamMsgResponse(
    std::span<const uint8_t> payload,
    uint64_t selfUin = 0);

// Recall (trpc.msg.msg_svc.MsgService.SsoGroupRecallMsg / SsoC2CRecallMsg)
[[nodiscard]] std::vector<uint8_t> buildGroupRecallMsgRequest(
    uint64_t groupUin,
    uint64_t sequence,
    uint32_t random = 0);
[[nodiscard]] std::vector<uint8_t> buildC2CRecallMsgRequest(
    std::string_view targetUid,
    uint64_t sequence,
    uint32_t random,
    uint32_t timestamp,
    uint64_t clientSequence);

// Essence messages (OidbSvcTrpcTcp.0xeac_1 / 0xeac_2)
[[nodiscard]] std::vector<uint8_t> buildSetEssenceOidb(
    uint64_t groupUin,
    uint64_t sequence,
    uint32_t random,
    bool enable);
[[nodiscard]] std::expected<void, std::string> parseSetEssenceOidb(
    std::span<const uint8_t> oidbPayload);

}  // namespace deepsuki::qqnt::protocol
