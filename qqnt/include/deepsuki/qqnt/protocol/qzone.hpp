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
// The QQ cookie service issues a parent-domain p_skey for QZone web hosts.
[[nodiscard]] std::string qzoneCookieDomain(std::string_view domain);

[[nodiscard]] std::string qzoneCookieHeader(const std::map<std::string, std::string>& cookies);

// Construct album and photo listing URLs.
[[nodiscard]] std::string qzoneAlbumListUrl(std::uint64_t hostUin, std::uint64_t selfUin, std::uint32_t gtk, std::uint32_t pageStart, std::uint32_t pageNum);
[[nodiscard]] std::string qzonePhotoListUrl(
    std::uint64_t hostUin,
    std::string_view albumId,
    std::uint32_t gtk,
    std::uint32_t pageStart,
    std::uint32_t pageNum);
[[nodiscard]] std::string qunAlbumListUrl(std::uint64_t groupUin, std::uint32_t gtk);

struct QzoneHttpResult {
    int status{0};
    std::string body;
};

// Encode form fields and perform a QQ Space CGI request using explicit cookie names.
[[nodiscard]] std::string qzoneForm(const std::map<std::string, std::string>& fields);
void qzoneHttpPost(trantor::EventLoop* loop, std::string url, std::uint64_t uin,
    std::string pskey, std::map<std::string, std::string> fields,
    std::function<void(std::expected<QzoneHttpResult, std::string>)> callback);

// The group feed request schema is not yet verified.
[[nodiscard]] inline constexpr std::string_view kQunFeedsSchemaGap =
    "trpc.qzone.webapp_qun_feeds protobuf fields are not verified";

void qzoneHttpGet(
    trantor::EventLoop* loop,
    std::string url,
    std::map<std::string, std::string> cookies,
    std::function<void(std::expected<QzoneHttpResult, std::string>)> callback);

} // namespace deepsuki::qqnt::protocol
