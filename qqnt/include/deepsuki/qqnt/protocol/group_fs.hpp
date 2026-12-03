#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::protocol {

struct GroupFsEntry {
    bool folder{false};
    std::string id;
    std::string parentId;
    std::string name;
    std::uint64_t size{0};
    std::uint32_t busId{0};
    std::uint64_t uploaderUin{0};
    std::uint32_t uploadTime{0};
    std::uint32_t modifyTime{0};
    std::uint32_t downloadTimes{0};
};

struct GroupFsList {
    std::vector<GroupFsEntry> files;
    std::vector<GroupFsEntry> folders;
    bool end{true};
};

struct GroupFsCount {
    std::uint32_t fileCount{0};
    std::uint32_t limitCount{0};
    bool full{false};
};

struct GroupFsSpace {
    std::uint64_t totalSpace{0};
    std::uint64_t usedSpace{0};
};

struct GroupFsUploadTicket {
    bool exists{false};
    std::string fileId;
    std::vector<std::uint8_t> fileKey;
    std::vector<std::uint8_t> checkKey;
    std::string uploadIp;
    std::uint32_t uploadPort{0};
};

struct OfflineUploadTicket {
    bool exists{false};
    std::string uuid;
    std::string crcMedia;
    std::vector<std::uint8_t> uploadKey;
    std::vector<std::string> uploadUrls;
};

struct GroupAtAllRemain {
    bool canAtAll{false};
    std::uint32_t remainForUin{0};
    std::uint32_t remainForGroup{0};
};

[[nodiscard]] std::vector<std::uint8_t> buildGroupFileUploadOidb(
    std::uint64_t groupUin,
    std::string_view folderId,
    std::string_view fileName,
    std::uint64_t fileSize,
    std::span<const std::uint8_t> sha1,
    std::span<const std::uint8_t> triSha1,
    std::span<const std::uint8_t> md5);

[[nodiscard]] std::expected<GroupFsUploadTicket, std::string> parseGroupFileUploadOidb(
    std::span<const std::uint8_t> payload);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFileDownloadOidb(
    std::uint64_t groupUin,
    std::string_view fileId);

[[nodiscard]] std::expected<std::string, std::string> parseGroupFileDownloadOidb(
    std::span<const std::uint8_t> payload,
    std::string_view fileName);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFileDeleteOidb(
    std::uint64_t groupUin,
    std::string_view fileId);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFileMoveOidb(
    std::uint64_t groupUin,
    std::string_view fileId,
    std::string_view parentFolderId,
    std::string_view destFolderId);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFolderCreateOidb(
    std::uint64_t groupUin,
    std::string_view parentFolderId,
    std::string_view name);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFolderDeleteOidb(
    std::uint64_t groupUin,
    std::string_view folderId);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFolderRenameOidb(
    std::uint64_t groupUin,
    std::string_view folderId,
    std::string_view newName);

[[nodiscard]] std::expected<void, std::string> parseGroupFsAck(
    std::span<const std::uint8_t> payload,
    std::uint32_t responseField,
    std::string_view label);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFileListOidb(
    std::uint64_t groupUin,
    std::string_view folderId,
    std::uint32_t startIndex,
    std::uint32_t count);

[[nodiscard]] std::expected<GroupFsList, std::string> parseGroupFileListOidb(
    std::span<const std::uint8_t> payload);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFileCountOidb(std::uint64_t groupUin);
[[nodiscard]] std::expected<GroupFsCount, std::string> parseGroupFileCountOidb(
    std::span<const std::uint8_t> payload);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFileSpaceOidb(std::uint64_t groupUin);
[[nodiscard]] std::expected<GroupFsSpace, std::string> parseGroupFileSpaceOidb(
    std::span<const std::uint8_t> payload);

[[nodiscard]] std::vector<std::uint8_t> buildGroupFileFeedOidb(
    std::uint64_t groupUin,
    std::string_view fileId,
    std::uint32_t random);

[[nodiscard]] std::vector<std::uint8_t> buildFileUploadExt(
    std::uint64_t senderUin,
    std::uint64_t groupUin,
    std::string_view fileName,
    std::uint64_t fileSize,
    std::span<const std::uint8_t> md5,
    std::span<const std::uint8_t> checkKey,
    std::span<const std::uint8_t> md5_10m,
    std::span<const std::uint8_t> triSha1,
    std::string_view fileId,
    std::span<const std::uint8_t> uploadKey,
    std::string_view host,
    std::uint32_t port,
    bool group);

[[nodiscard]] std::vector<std::uint8_t> buildOfflineFileUploadOidb(
    std::string_view senderUid,
    std::string_view receiverUid,
    std::string_view fileName,
    std::uint32_t fileSize,
    std::span<const std::uint8_t> md5,
    std::span<const std::uint8_t> md5_10m,
    std::span<const std::uint8_t> sha1,
    std::span<const std::uint8_t> triSha1);

[[nodiscard]] std::expected<OfflineUploadTicket, std::string> parseOfflineFileUploadOidb(
    std::span<const std::uint8_t> payload);

[[nodiscard]] std::vector<std::uint8_t> buildPrivateFileMessage(
    std::uint64_t peerUin,
    std::string_view peerUid,
    std::string_view fileName,
    std::string_view fileUuid,
    std::string_view crcMedia,
    std::span<const std::uint8_t> md5_10m,
    std::uint64_t fileSize,
    std::uint64_t clientSequence,
    std::uint32_t random,
    std::uint32_t expireTime);

[[nodiscard]] std::vector<std::uint8_t> buildGroupAtAllRemainOidb(
    std::uint64_t selfUin,
    std::uint64_t groupUin);
[[nodiscard]] std::expected<GroupAtAllRemain, std::string> parseGroupAtAllRemainOidb(
    std::span<const std::uint8_t> payload);

} // namespace deepsuki::qqnt::protocol
