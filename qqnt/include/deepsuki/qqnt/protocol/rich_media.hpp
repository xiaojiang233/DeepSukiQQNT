#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::protocol {

enum class RichMediaKind : std::uint8_t { Image = 1, Video = 2, Record = 3 };

struct ImageProbe {
    std::uint32_t format{0};
    std::uint32_t width{0};
    std::uint32_t height{0};
    std::string extension{"jpg"};
};

struct AudioProbe {
    bool silk{false};
    bool amr{false};
    std::uint32_t durationSeconds{0};
    std::string extension;
};

struct RichMediaFile {
    std::vector<std::uint8_t> bytes;
    std::string fileName;
    std::string md5Hex;
    std::string sha1Hex;
    std::uint32_t width{0};
    std::uint32_t height{0};
    std::uint32_t durationSeconds{0};
    std::uint32_t picFormat{0};
    std::uint32_t typeCode{1};
};

struct RichUploadResponse {
    int retCode{0};
    std::string message;
    std::string uKey;
    std::string fileUuid;
    std::string fileSha1Hex;
    std::vector<std::uint8_t> msgInfo;
    std::vector<std::uint8_t> compatInner;
    std::vector<std::string> httpUrls;
    std::string subUKey;
    std::vector<std::string> subHttpUrls;
    bool fileExists{false};
};

struct DownloadUrl {
    std::string url;
    std::string rKeyParam;
    std::uint32_t ttlSeconds{0};
};

struct RKeyEntry {
    std::string rkey;
    std::uint32_t type{0};
    std::uint64_t ttlSeconds{0};
    std::uint32_t storeId{0};
    std::uint32_t createTime{0};
};

[[nodiscard]] std::string oidbTrpcCommand(std::uint32_t command, std::uint32_t service);
[[nodiscard]] std::uint32_t richUploadCommand(RichMediaKind kind, bool isGroup) noexcept;
[[nodiscard]] std::uint32_t richDownloadCommand(RichMediaKind kind, bool isGroup) noexcept;
[[nodiscard]] std::uint32_t richHighwayCommandId(RichMediaKind kind, bool isGroup, bool thumbnail) noexcept;

[[nodiscard]] std::expected<ImageProbe, std::string> probeImage(std::span<const std::uint8_t> bytes);
[[nodiscard]] std::expected<AudioProbe, std::string> probeAudio(std::span<const std::uint8_t> bytes);

[[nodiscard]] RichMediaFile describeImage(std::vector<std::uint8_t> bytes, std::string fileName);
[[nodiscard]] std::expected<RichMediaFile, std::string> describeRecord(
    std::vector<std::uint8_t> bytes,
    std::string fileName);
[[nodiscard]] RichMediaFile describeVideo(std::vector<std::uint8_t> bytes, std::string fileName, std::uint32_t durationSeconds);

[[nodiscard]] std::vector<std::uint8_t> buildRichUploadOidb(
    RichMediaKind kind,
    bool isGroup,
    std::uint64_t groupUin,
    std::string_view targetUid,
    const RichMediaFile& file,
    const RichMediaFile* thumbnail,
    std::uint32_t subType,
    std::string_view summary,
    std::uint64_t clientRandom);

[[nodiscard]] std::expected<RichUploadResponse, std::string> parseRichUploadOidb(
    std::span<const std::uint8_t> oidbPayload);

// Download scene matches the NT client: c2c target is the bot's own uid, and the
// group field is present with uin 0. The file is identified by the index node.
[[nodiscard]] std::vector<std::uint8_t> buildRichDownloadOidb(
    RichMediaKind kind,
    bool isGroup,
    std::string_view selfUid,
    std::string_view fileUuid,
    std::string_view md5Hex,
    std::string_view sha1Hex,
    std::string_view fileName,
    std::uint32_t fileSize,
    std::uint32_t storeId,
    std::uint32_t subType);

[[nodiscard]] std::expected<DownloadUrl, std::string> parseRichDownloadOidb(
    std::span<const std::uint8_t> oidbPayload);

// OidbSvcTrpcTcp.0x9067_202 — RichMediaSerive::GetDownloadRKey. Types 10, 20, 2.
[[nodiscard]] std::vector<std::uint8_t> buildFetchRKeyOidb();
[[nodiscard]] std::expected<std::vector<RKeyEntry>, std::string> parseFetchRKeyOidb(
    std::span<const std::uint8_t> oidbPayload);

// Public NT download URL. rkey comes from 0x9067_202; type 20 is a group, type 10 is private.
[[nodiscard]] std::string ntImageDownloadUrl(
    std::string_view fileId,
    std::string_view rkey,
    bool isGroup);

[[nodiscard]] std::vector<std::uint8_t> buildNtv2HighwayExt(
    std::string_view fileUuid,
    std::string_view uKey,
    std::string_view sha1Hex,
    const std::vector<std::string>& httpUrls,
    std::span<const std::uint8_t> msgInfo);

[[nodiscard]] std::vector<std::vector<std::uint8_t>> buildNtv2MessageElems(
    bool isGroup,
    RichMediaKind kind,
    std::span<const std::uint8_t> compatInner,
    std::span<const std::uint8_t> msgInfo);

[[nodiscard]] std::string upperHex(std::span<const std::uint8_t> bytes);
[[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string> parseHex(std::string_view hex);

} // namespace deepsuki::qqnt::protocol
