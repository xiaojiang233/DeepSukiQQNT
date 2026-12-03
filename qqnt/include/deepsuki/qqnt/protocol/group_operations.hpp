#pragma once

#include <cstdint>
#include <expected>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::protocol {

struct BotGroupClockInResult {
    bool isSuccess{false};
    std::string title;
    std::string keepDayText;
    std::string groupRankText;
    int64_t clockInTime{0};
    std::string detailUrl;
};

struct HighwaySessionResult {
    std::vector<uint8_t> sigSession;
    std::vector<uint8_t> sessionKey;
    std::map<uint32_t, std::vector<std::string>> serversByServiceType;
};

// OidbSvcTrpcTcp.0x89a_0
[[nodiscard]] std::vector<uint8_t> buildGroupMuteGlobalOidb(uint64_t groupUin, bool isMute);
[[nodiscard]] std::expected<void, std::string> parseGroupMuteGlobalOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x1253_1
[[nodiscard]] std::vector<uint8_t> buildGroupMuteMemberOidb(
    uint64_t groupUin,
    std::string_view targetUid,
    uint32_t durationSeconds);
[[nodiscard]] std::expected<void, std::string> parseGroupMuteMemberOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x8a0_1
[[nodiscard]] std::vector<uint8_t> buildGroupKickMemberOidb(
    uint64_t groupUin,
    std::string_view targetUid,
    bool rejectAddRequest,
    std::string_view reason = {});
[[nodiscard]] std::expected<void, std::string> parseGroupKickMemberOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x89a_15
[[nodiscard]] std::vector<uint8_t> buildGroupRenameOidb(
    uint64_t groupUin,
    std::string_view groupName);
[[nodiscard]] std::expected<void, std::string> parseGroupRenameOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x8fc_3
[[nodiscard]] std::vector<uint8_t> buildGroupMemberCardOidb(
    uint64_t groupUin,
    std::string_view targetUid,
    std::string_view card);
[[nodiscard]] std::expected<void, std::string> parseGroupMemberCardOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x8fc_2
[[nodiscard]] std::vector<uint8_t> buildGroupSpecialTitleOidb(
    uint64_t groupUin,
    std::string_view targetUid,
    std::string_view title);
[[nodiscard]] std::expected<void, std::string> parseGroupSpecialTitleOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x1097_1
[[nodiscard]] std::vector<uint8_t> buildGroupQuitOidb(uint64_t groupUin);
[[nodiscard]] std::expected<void, std::string> parseGroupQuitOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x89e_0
[[nodiscard]] std::vector<uint8_t> buildGroupTransferOidb(
    uint64_t groupUin,
    uint64_t oldOwnerUin,
    uint64_t newOwnerUin);
[[nodiscard]] std::expected<void, std::string> parseGroupTransferOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0xf16_1
[[nodiscard]] std::vector<uint8_t> buildGroupRemarkOidb(
    uint64_t groupUin,
    std::string_view remark);
[[nodiscard]] std::expected<void, std::string> parseGroupRemarkOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0xeb7_1
[[nodiscard]] std::vector<uint8_t> buildGroupClockInOidb(
    uint64_t botUin,
    uint64_t groupUin,
    std::string_view clientVersion);
[[nodiscard]] std::expected<BotGroupClockInResult, std::string> parseGroupClockInOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0xed3_1
[[nodiscard]] std::vector<uint8_t> buildNudgeOidb(
    uint64_t peerUin,
    uint64_t targetUin,
    bool isGroup);
[[nodiscard]] std::expected<void, std::string> parseNudgeOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x9082_1 (add) / 0x9082_2 (reduce)
[[nodiscard]] std::vector<uint8_t> buildGroupReactionOidb(
    uint64_t groupUin,
    uint64_t sequence,
    std::string_view code,
    bool isAdd);
[[nodiscard]] std::expected<void, std::string> parseGroupReactionOidb(
    std::span<const uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x5d6_1 (group) / 0x5d6_18 (friend)
[[nodiscard]] std::vector<uint8_t> buildPinGroupOidb(
    uint64_t groupUin,
    bool isPin,
    int32_t timestampSec = 0);
[[nodiscard]] std::vector<uint8_t> buildPinFriendOidb(
    std::string_view friendUid,
    bool isPin,
    int32_t timestampSec = 0);
[[nodiscard]] std::expected<void, std::string> parsePinOidb(
    std::span<const uint8_t> oidbPayload);

// HttpConn.0x6ff_501
[[nodiscard]] std::vector<uint8_t> buildHighwaySessionReq(std::span<const uint8_t> a2Ticket);
[[nodiscard]] std::expected<HighwaySessionResult, std::string> parseHighwaySessionResp(
    std::span<const uint8_t> payload,
    uint64_t botUin);

}  // namespace deepsuki::qqnt::protocol
