#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::protocol {

struct OcrPoint {
    std::int32_t x{0};
    std::int32_t y{0};
};

struct OcrText {
    std::string text;
    std::int32_t confidence{0};
    std::vector<OcrPoint> points;
};

struct OcrResult {
    std::string language;
    std::vector<OcrText> texts;
};

struct RecallNudgeRequest {
    bool group{false};
    std::uint64_t peerUin{0};
    std::uint64_t sequence{0};
    std::uint64_t time{0};
    std::uint64_t messageUid{0};
    std::uint64_t tipsSeqId{0};
};

// OidbSvcTrpcTcp.0x1096_1 — GroupMemberSetAdminWorker (group code, uid, admin bit).
[[nodiscard]] std::vector<std::uint8_t> buildSetGroupAdminOidb(
    std::uint64_t groupUin,
    std::string_view targetUid,
    bool isAdmin);
[[nodiscard]] std::expected<void, std::string> parseSetGroupAdminOidb(
    std::span<const std::uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x126b_0 — DelBuddy (uid, temp block, both-delete bit).
[[nodiscard]] std::vector<std::uint8_t> buildDeleteFriendOidb(
    std::string_view targetUid,
    bool block);
[[nodiscard]] std::expected<void, std::string> parseDeleteFriendOidb(
    std::span<const std::uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0xb5d_44 — approvalFriendRequest (accept 3 / reject 5, friend uid).
[[nodiscard]] std::vector<std::uint8_t> buildSetFriendRequestOidb(
    std::string_view targetUid,
    bool accept);
[[nodiscard]] std::expected<void, std::string> parseSetFriendRequestOidb(
    std::span<const std::uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x7e5_104 — ProfileDoLikeWorker.
[[nodiscard]] std::vector<std::uint8_t> buildFriendLikeOidb(
    std::string_view targetUid,
    std::uint32_t count);
[[nodiscard]] std::expected<void, std::string> parseFriendLikeOidb(
    std::span<const std::uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0xf51_1 — EncodeRecallNudgeRequest. messageUid must already be known.
[[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string> buildRecallNudgeOidb(
    const RecallNudgeRequest& request);
[[nodiscard]] std::expected<void, std::string> parseRecallNudgeOidb(
    std::span<const std::uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0xe07_0 — image OCR. The image URL is not copied into errors.
[[nodiscard]] std::vector<std::uint8_t> buildImageOcrOidb(std::string_view imageUrl);
[[nodiscard]] std::expected<OcrResult, std::string> parseImageOcrOidb(
    std::span<const std::uint8_t> oidbPayload);

}  // namespace deepsuki::qqnt::protocol
