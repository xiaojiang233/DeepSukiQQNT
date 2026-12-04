#include "deepsuki/qqnt/protocol/qzone.hpp"

#include "deepsuki/qqnt/net/async_http.hpp"
#include "deepsuki/qqnt/net/http_ws_util.hpp"

#include <nlohmann/json.hpp>
#include <memory>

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

std::string qzoneCookieDomain(std::string_view domain) {
    if (domain == "user.qzone.qq.com" || domain == "h5.qzone.qq.com") return "qzone.qq.com";
    return std::string(domain);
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

std::string qzoneAlbumListUrl(std::uint64_t hostUin, std::uint64_t selfUin, std::uint32_t gtk, std::uint32_t pageStart, std::uint32_t pageNum) {
    return "https://h5.qzone.qq.com/proxy/domain/photo.qzone.qq.com/fcgi-bin/fcg_list_album_v3?g_tk=" +
           std::to_string(gtk) + "&hostUin=" + std::to_string(hostUin) + "&uin=" + std::to_string(selfUin) + "&inCharset=utf-8&outCharset=utf-8&pageStart=" +
           std::to_string(pageStart) + "&pageNum=" + std::to_string(pageNum == 0 ? 30 : pageNum);
}

std::string qzonePhotoListUrl(
    std::uint64_t hostUin,
    std::uint64_t selfUin,
    std::string_view albumId,
    std::uint32_t gtk,
    std::uint32_t pageStart,
    std::uint32_t pageNum) {
    return "https://h5.qzone.qq.com/proxy/domain/photo.qzone.qq.com/fcgi-bin/cgi_list_photo?g_tk=" +
           std::to_string(gtk) + "&hostUin=" + std::to_string(hostUin) + "&uin=" + std::to_string(selfUin) +
           "&topicId=" + enc(albumId) + "&appid=4&source=qzone&plat=qzone&format=json&inCharset=utf-8&outCharset=utf-8&pageStart=" +
           std::to_string(pageStart) + "&pageNum=" + std::to_string(pageNum == 0 ? 30 : pageNum);
}

std::string qzoneFeedListUrl(std::uint64_t uin, std::uint32_t gtk, std::uint32_t pos) {
    return "https://user.qzone.qq.com/proxy/domain/taotao.qq.com/cgi-bin/emotion_cgi_msglist_v6?g_tk=" +
           std::to_string(gtk) + "&uin=" + std::to_string(uin) + "&hostUin=" + std::to_string(uin) +
           "&num=20&pos=" + std::to_string(pos) +
           "&ftype=0&sort=0&replynum=20&code_version=1&format=json&need_private_comment=1";
}

std::string qunAlbumListUrl(std::uint64_t groupUin, std::uint32_t gtk) {
    return "https://h5.qzone.qq.com/proxy/domain/u.photo.qzone.qq.com/cgi-bin/upp/qun_list_album_v2?g_tk=" +
           std::to_string(gtk) + "&qunid=" + std::to_string(groupUin) + "&inCharset=utf-8&outCharset=utf-8";
}

std::string qzoneForm(const std::map<std::string, std::string>& fields) {
    std::string result;
    for (const auto& [key, value] : fields) {
        if (!result.empty()) result += '&';
        result += enc(key) + "=" + enc(value);
    }
    return result;
}

void qzoneHttpPost(trantor::EventLoop* loop, std::string url, std::uint64_t uin,
    std::string pskey, std::map<std::string, std::string> fields,
    std::function<void(std::expected<QzoneHttpResult, std::string>)> callback) {
    if (pskey.find_first_of("\r\n;") != std::string::npos) {
        callback(std::unexpected("invalid qzone credential"));
        return;
    }
    const auto account = "o" + std::to_string(uin);
    std::unordered_map<std::string, std::string> headers{
        {"Cookie", "uin=" + account + "; p_uin=" + account + "; p_skey=" + pskey},
        {"User-Agent", "Mozilla/5.0"},
        {"Referer", "https://user.qzone.qq.com/"},
        {"Origin", "https://user.qzone.qq.com"},
        {"Content-Type", "application/x-www-form-urlencoded; charset=UTF-8"}};
    net::asyncHttp(loop, "POST", std::move(url), std::move(headers), qzoneForm(fields),
        2U * 1024U * 1024U, [callback = std::move(callback)](auto resp) {
            if (!resp) { callback(std::unexpected(resp.error())); return; }
            callback(QzoneHttpResult{resp->status, std::move(resp->body)});
        });
}

std::expected<QzoneUploadedImage, std::string> qzoneParseUploadedImage(std::string_view response) {
    auto json = nlohmann::json::parse(response, nullptr, false);
    if (json.is_discarded()) {
        const auto start = response.find('('), end = response.rfind(')');
        if (start != std::string_view::npos && end != std::string_view::npos && end > start)
            json = nlohmann::json::parse(response.substr(start + 1, end - start - 1), nullptr, false);
    }
    if (!json.is_object()) return std::unexpected("invalid QZone image upload response");
    const auto* data = &json;
    if (json.contains("data") && json["data"].is_object()) data = &json["data"];
    for (const auto* key : {"code", "ret", "subcode"}) {
        if (data->contains(key) && (*data)[key].is_number_integer() && (*data)[key].get<int>() != 0)
            return std::unexpected("QZone image upload rejected (code " + std::to_string((*data)[key].get<int>()) + ")");
        if (json.contains(key) && json[key].is_number_integer() && json[key].get<int>() != 0)
            return std::unexpected("QZone image upload rejected (code " + std::to_string(json[key].get<int>()) + ")");
    }
    const auto value = [data](const char* key) -> std::string {
        if (!data->contains(key)) return {};
        const auto& item = (*data)[key];
        if (item.is_string()) return item.get<std::string>();
        if (item.is_number_integer()) return std::to_string(item.get<std::int64_t>());
        return {};
    };
    const auto album = value("albumid"), lloc = value("lloc"), sloc = value("sloc");
    const auto type = value("type"), height = value("height"), width = value("width");
    if (album.empty() || lloc.empty() || sloc.empty() || height.empty() || width.empty())
        return std::unexpected("QZone image upload response is missing image metadata");
    const auto pre = value("pre");
    const auto queryStart = pre.find('?');
    std::string bo;
    if (queryStart != std::string::npos) {
        auto query = net::parseFormOrQuery(std::string_view(pre).substr(queryStart + 1));
        if (auto it = query.find("bo"); it != query.end()) bo = it->second;
    }
    if (bo.empty()) return std::unexpected("QZone image upload response is missing pic_bo");
    return QzoneUploadedImage{"," + album + "," + lloc + "," + sloc + "," + (type.empty() ? "1" : type) +
        "," + height + "," + width + ",," + height + "," + width, bo};
}

std::map<std::string, std::string> qzonePublishForm(
    std::uint64_t uin, std::string_view content, std::string_view visibility,
    const std::vector<QzoneUploadedImage>& uploaded) {
    const auto own = std::to_string(uin);
    std::map<std::string, std::string> fields{
        {"con", std::string(content)}, {"hostuin", own}, {"syn_tweet_verson", "1"}, {"paramstr", "1"},
        {"feedversion", "1"}, {"ver", "1"}, {"ugc_right", "1"}, {"to_sign", "0"},
        {"code_version", "1"}, {"format", "json"}, {"qzreferrer", "https://user.qzone.qq.com/" + own}};
    if (visibility == "friends") {
        fields["ugc_right"] = "4";
        fields["who_can_see"] = "1";
    } else if (visibility == "private") {
        fields["ugc_right"] = "64";
        fields["who_can_see"] = "2";
        fields["secret"] = "1";
    }
    if (!uploaded.empty()) {
        std::string rich, bo;
        for (const auto& image : uploaded) {
            if (!rich.empty()) rich += '\t';
            if (!bo.empty()) bo += ',';
            rich += image.richval;
            bo += image.picBo;
        }
        fields["richtype"] = "1";
        fields["subrichtype"] = "1";
        fields["richval"] = std::move(rich);
        fields["pic_bo"] = std::move(bo);
        fields["pic_template"] = "";
    }
    return fields;
}

namespace {
struct PublishJob : std::enable_shared_from_this<PublishJob> {
    trantor::EventLoop* loop;
    std::uint64_t uin;
    std::string pskey;
    std::string content;
    std::string visibility;
    std::vector<std::string> images;
    std::vector<QzoneUploadedImage> uploaded;
    std::function<void(std::expected<QzoneHttpResult, std::string>)> callback;
    QzonePostTransport transport;

    void next() {
        const auto own = std::to_string(uin);
        const auto gtk = std::to_string(qzoneGtk(pskey));
        const auto ref = "https://user.qzone.qq.com/" + own;
        auto self = shared_from_this();
        if (uploaded.size() < images.size()) {
            const std::string url = "https://up.qzone.qq.com/cgi-bin/upload/cgi_upload_image?g_tk=" + gtk;
            std::map<std::string, std::string> fields{
                {"filename", "image"}, {"uin", own}, {"skey", pskey}, {"p_skey", pskey},
                {"zzpaneluin", own}, {"p_uin", own}, {"uploadtype", "1"}, {"albumtype", "7"},
                {"exttype", "0"}, {"refer", "shuoshuo"}, {"output_type", "json"}, {"charset", "utf-8"},
                {"output_charset", "utf-8"}, {"upload_hd", "1"}, {"hd_width", "2048"},
                {"hd_height", "10000"}, {"hd_quality", "96"}, {"base64", "1"},
                {"picfile", images[uploaded.size()]}, {"qzreferrer", ref}};
            transport(loop, url, uin, pskey, std::move(fields), [self](auto response) {
                if (!response) { self->callback(std::unexpected(response.error())); return; }
                if (response->status < 200 || response->status >= 300) {
                    self->callback(std::unexpected("QZone image upload HTTP status " + std::to_string(response->status)));
                    return;
                }
                auto image = qzoneParseUploadedImage(response->body);
                if (!image) { self->callback(std::unexpected(image.error())); return; }
                self->uploaded.push_back(std::move(*image));
                self->next();
            });
            return;
        }
        auto fields = qzonePublishForm(uin, content, visibility, uploaded);
        transport(loop, "https://h5.qzone.qq.com/proxy/domain/taotao.qzone.qq.com/cgi-bin/emotion_cgi_publish_v6?g_tk=" + gtk,
            uin, pskey, std::move(fields), [self](auto response) { self->callback(std::move(response)); });
    }
};
} // namespace

void qzonePublish(trantor::EventLoop* loop, std::uint64_t uin, std::string pskey,
    std::string content, std::vector<std::string> images, std::string visibility,
    std::function<void(std::expected<QzoneHttpResult, std::string>)> callback,
    QzonePostTransport transport) {
    auto job = std::make_shared<PublishJob>();
    job->loop = loop;
    job->uin = uin;
    job->pskey = std::move(pskey);
    job->content = std::move(content);
    job->visibility = std::move(visibility);
    job->images = std::move(images);
    job->callback = std::move(callback);
    job->transport = transport ? std::move(transport) : QzonePostTransport(qzoneHttpPost);
    job->next();
}

void qzoneHttpGet(
    trantor::EventLoop* loop,
    std::string url,
    std::map<std::string, std::string> cookies,
    std::function<void(std::expected<QzoneHttpResult, std::string>)> callback) {
    std::unordered_map<std::string, std::string> headers;
    for (const auto& [name, value] : cookies) {
        if (name.find_first_of("\r\n;=") != std::string::npos || value.find_first_of("\r\n;") != std::string::npos) {
            callback(std::unexpected("invalid qzone credential"));
            return;
        }
    }
    const auto cookie = qzoneCookieHeader(cookies);
    if (!cookie.empty()) {
        headers.emplace("Cookie", cookie);
    }
    headers.emplace("User-Agent", "Mozilla/5.0");
    headers.emplace("Referer", "https://user.qzone.qq.com/");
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
