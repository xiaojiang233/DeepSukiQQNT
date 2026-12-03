#pragma once

#include "deepsuki/qqnt/protocol/entities.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::protocol {

struct FetchFriendsPage {
    uint32_t seq{0};
    std::vector<uint8_t> nextCookie;
    bool isEnd{true};
    std::vector<BotFriend> friends;
    std::vector<BotFriendCategory> categories;
};

struct FetchGroupMembersPage {
    uint64_t groupUin{0};
    uint32_t memberCount{0};
    std::vector<BotGroupMember> members;
    std::vector<uint8_t> nextCookie;
};

enum class GroupNotificationOperate : uint64_t {
    Accept = 1,
    Reject = 2,
    Ignore = 3,
};

// FetchFriends (OidbSvcTrpcTcp.0xfd4_1)
[[nodiscard]] std::vector<uint8_t> buildFetchFriendsOidb(
    uint32_t localSeq = 13,
    int64_t time = 0,
    std::span<const uint8_t> cookie = {});
[[nodiscard]] std::expected<FetchFriendsPage, std::string> parseFetchFriendsOidb(
    std::span<const uint8_t> oidbPayload);

// FetchGroups (OidbSvcTrpcTcp.0xfe5_2)
[[nodiscard]] std::vector<uint8_t> buildFetchGroupsOidb();
[[nodiscard]] std::expected<std::vector<BotGroup>, std::string> parseFetchGroupsOidb(
    std::span<const uint8_t> oidbPayload);

// FetchGroupMembers (OidbSvcTrpcTcp.0xfe7_3)
[[nodiscard]] std::vector<uint8_t> buildFetchGroupMembersOidb(
    uint64_t groupUin,
    std::span<const uint8_t> cookie = {});
[[nodiscard]] std::expected<FetchGroupMembersPage, std::string> parseFetchGroupMembersOidb(
    std::span<const uint8_t> oidbPayload);

// FetchStranger (OidbSvcTrpcTcp.0xfe1_2)
[[nodiscard]] std::vector<uint8_t> buildFetchStrangerByUinOidb(uint64_t uin);
[[nodiscard]] std::vector<uint8_t> buildFetchStrangerByUidOidb(std::string_view uid);
[[nodiscard]] std::expected<BotStranger, std::string> parseFetchStrangerOidb(
    std::span<const uint8_t> oidbPayload);

// FetchGroupExtra (OidbSvcTrpcTcp.0x88d_0)
[[nodiscard]] std::vector<uint8_t> buildFetchGroupExtraOidb(uint64_t groupUin, uint64_t random = 0);
[[nodiscard]] std::expected<BotGroupExtra, std::string> parseFetchGroupExtraOidb(
    std::span<const uint8_t> oidbPayload);

// FetchFriendRequests (OidbSvcTrpcTcp.0x5cf_11)
[[nodiscard]] std::vector<uint8_t> buildFetchFriendRequestsOidb(
    std::string_view selfUid,
    uint32_t requestCount = 80);
[[nodiscard]] std::expected<std::vector<BotFriendRequest>, std::string> parseFetchFriendRequestsOidb(
    std::span<const uint8_t> oidbPayload);

// FetchGroupNotifications (OidbSvcTrpcTcp.0x10c0_1 / 0x10c0_2)
[[nodiscard]] std::vector<uint8_t> buildFetchGroupNotificationsOidb(
    uint64_t count = 20,
    uint64_t startSequence = 0,
    bool filtered = false);
[[nodiscard]] std::expected<std::vector<BotGroupNotification>, std::string> parseFetchGroupNotificationsOidb(
    std::span<const uint8_t> oidbPayload,
    bool filtered = false);

// SetGroupNotification (OidbSvcTrpcTcp.0x10c8_1)
[[nodiscard]] std::vector<uint8_t> buildSetGroupNotificationOidb(
    uint64_t sequence,
    uint64_t subType,
    uint64_t groupUin,
    GroupNotificationOperate operate,
    std::string_view message = {});
[[nodiscard]] std::expected<void, std::string> parseSetGroupNotificationOidb(
    std::span<const uint8_t> oidbPayload);

}  // namespace deepsuki::qqnt::protocol
