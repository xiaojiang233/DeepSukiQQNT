#include "deepsuki/qqnt/protocol/qzone.hpp"

#include "deepsuki/qqnt/net/async_http.hpp"

namespace deepsuki::qqnt::protocol {
namespace {

std::string enc(std::string_view value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : value) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0f]);
        }
    }
    return out;
}

} // namespace

std::uint32_t qzoneGtk(std::string_view key) noexcept {
    std::uint32_t hash = 5381;
    for (unsigned char c : key) {
        hash = hash + ((hash << 5) + c);
    }
    return hash & 0x7fffffffU;
}

std::string qzoneCookieHeader(const std::map<std::string, std::string>& cookies) {
    std::string header;
    for (const auto& [name, value] : cookies) {
        if (name.empty()) {
            continue;
        }
        if (!header.empty()) {
            header += "; ";
        }
        header += name;
        header += "=";
        header += value;
    }
    return header;
}

std::string qzoneAlbumListUrl(std::uint64_t hostUin, std::uint32_t gtk, std::uint32_t pageStart, std::uint32_t pageNum) {
    return "https://h5.qzone.qq.com/proxy/domain/photo.qzone.qq.com/fcgi-bin/fcg_list_album_v3?g_tk=" +
           std::to_string(gtk) + "&hostUin=" + std::to_string(hostUin) + "&inCharset=utf-8&outCharset=utf-8&pageStart=" +
           std::to_string(pageStart) + "&pageNum=" + std::to_string(pageNum == 0 ? 30 : pageNum);
}

std::string qzonePhotoListUrl(
    std::uint64_t hostUin,
    std::string_view albumId,
    std::uint32_t gtk,
    std::uint32_t pageStart,
    std::uint32_t pageNum) {
    return "https://h5.qzone.qq.com/proxy/domain/photo.qzone.qq.com/fcgi-bin/cgi_list_photo?g_tk=" +
           std::to_string(gtk) + "&hostUin=" + std::to_string(hostUin) + "&albumId=" + enc(albumId) +
           "&inCharset=utf-8&outCharset=utf-8&pageStart=" + std::to_string(pageStart) +
           "&pageNum=" + std::to_string(pageNum == 0 ? 30 : pageNum);
}

std::string qunAlbumListUrl(std::uint64_t groupUin, std::uint32_t gtk) {
    return "https://h5.qzone.qq.com/proxy/domain/u.photo.qzone.qq.com/cgi-bin/upp/qun_list_album_v2?g_tk=" +
           std::to_string(gtk) + "&qunid=" + std::to_string(groupUin) + "&inCharset=utf-8&outCharset=utf-8";
}

void qzoneHttpGet(
    trantor::EventLoop* loop,
    std::string url,
    std::map<std::string, std::string> cookies,
    std::function<void(std::expected<QzoneHttpResult, std::string>)> callback) {
    std::unordered_map<std::string, std::string> headers;
    const auto cookie = qzoneCookieHeader(cookies);
    if (!cookie.empty()) {
        headers.emplace("Cookie", cookie);
    }
    headers.emplace("User-Agent", "Mozilla/5.0");
    net::asyncHttp(
        loop,
        "GET",
        std::move(url),
        std::move(headers),
        {},
        2U * 1024U * 1024U,
        [callback = std::move(callback)](std::expected<net::AsyncHttpResponse, std::string> resp) {
            if (!callback) {
                return;
            }
            if (!resp.has_value()) {
                callback(std::unexpected(resp.error()));
                return;
            }
            callback(QzoneHttpResult{resp->status, std::move(resp->body)});
        });
}

} // namespace deepsuki::qqnt::protocol
