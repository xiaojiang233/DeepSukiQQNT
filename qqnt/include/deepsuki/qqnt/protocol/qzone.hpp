#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <string>
#include <string_view>

namespace trantor {
class EventLoop;
}

namespace deepsuki::qqnt::protocol {

// Compute the g_tk anti-CSRF value from the supplied key.
[[nodiscard]] std::uint32_t qzoneGtk(std::string_view key) noexcept;

[[nodiscard]] std::string qzoneCookieHeader(const std::map<std::string, std::string>& cookies);

// Construct album and photo listing URLs.
[[nodiscard]] std::string qzoneAlbumListUrl(std::uint64_t hostUin, std::uint32_t gtk, std::uint32_t pageStart, std::uint32_t pageNum);
[[nodiscard]] std::string qzonePhotoListUrl(
    std::uint64_t hostUin,
    std::string_view albumId,
    std::uint32_t gtk,
    std::uint32_t pageStart,
    std::uint32_t pageNum);
[[nodiscard]] std::string qunAlbumListUrl(std::uint64_t groupUin, std::uint32_t gtk);

// The group feed request schema is not yet verified.
[[nodiscard]] inline constexpr std::string_view kQunFeedsSchemaGap =
    "trpc.qzone.webapp_qun_feeds protobuf fields are not verified";

struct QzoneHttpResult {
    int status{0};
    std::string body;
};

void qzoneHttpGet(
    trantor::EventLoop* loop,
    std::string url,
    std::map<std::string, std::string> cookies,
    std::function<void(std::expected<QzoneHttpResult, std::string>)> callback);

} // namespace deepsuki::qqnt::protocol
