#include "deepsuki/qqnt/onebot11/server.hpp"
#include "deepsuki/qqnt/net/async_http.hpp"
#include "deepsuki/qqnt/net/http_ws_util.hpp"
#include "deepsuki/qqnt/protocol/group_fs.hpp"
#include "deepsuki/qqnt/protocol/long_msg.hpp"
#include "deepsuki/qqnt/protocol/qzone.hpp"
#include <openssl/crypto.h>
#include "deepsuki/qqnt/protocol/rich_media.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"
#include "deepsuki/qqnt/runtime/media_pipeline.hpp"

#include "deepsuki/qqnt/onebot11/cq_codec.hpp"
#include "deepsuki/qqnt/version.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <trantor/net/EventLoop.h>
#include <trantor/net/Resolver.h>
#include <trantor/net/TcpClient.h>
#include <trantor/net/TcpConnection.h>
#include <trantor/net/TcpServer.h>
#include <trantor/net/TLSPolicy.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace deepsuki::qqnt::onebot11 {
namespace {

constexpr std::string_view kWsMagicGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
constexpr size_t kMaxHttpBodyBytes = 8 * 1024 * 1024;
constexpr size_t kMaxWsFrameBytes = 8 * 1024 * 1024;

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string trimAscii(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

std::string urlDecode(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            out.push_back(' ');
        } else if (in[i] == '%' && i + 2 < in.size()) {
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hexVal(in[i + 1]);
            const int lo = hexVal(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(in[i]);
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

std::string base64Encode(std::span<const uint8_t> data) {
    if (data.empty()) {
        return {};
    }
    std::string out(((data.size() + 2) / 3) * 4, '\0');
    const int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(out.data()),
        data.data(),
        static_cast<int>(data.size()));
    if (written < 0) {
        return {};
    }
    out.resize(static_cast<size_t>(written));
    return out;
}

std::string computeWsAcceptKey(std::string_view clientKey) {
    std::string concat;
    concat.reserve(clientKey.size() + kWsMagicGuid.size());
    concat.append(clientKey);
    concat.append(kWsMagicGuid);

    std::array<uint8_t, SHA_DIGEST_LENGTH> digest{};
    SHA1(
        reinterpret_cast<const unsigned char*>(concat.data()),
        concat.size(),
        digest.data());
    return base64Encode(digest);
}

std::string computeHmacSha1Hex(std::string_view key, std::string_view message) {
    std::array<uint8_t, EVP_MAX_MD_SIZE> mac{};
    unsigned int macLen = 0;
    HMAC(
        EVP_sha1(),
        key.data(),
        static_cast<int>(key.size()),
        reinterpret_cast<const unsigned char*>(message.data()),
        message.size(),
        mac.data(),
        &macLen);

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(macLen * 2);
    for (unsigned int i = 0; i < macLen; ++i) {
        out.push_back(kHex[(mac[i] >> 4) & 0x0FU]);
        out.push_back(kHex[mac[i] & 0x0FU]);
    }
    return out;
}

int32_t computeGtk(std::string_view skey) noexcept {
    int32_t hash = 5381;
    for (unsigned char c : skey) {
        hash += (hash << 5) + static_cast<int32_t>(c);
    }
    return hash & 0x7FFFFFFF;
}

std::vector<uint8_t> encodeWsFrame(uint8_t opcode, std::span<const uint8_t> payload, bool mask) {
    std::vector<uint8_t> out;
    out.reserve(payload.size() + 14);
    out.push_back(static_cast<uint8_t>(0x80U | (opcode & 0x0FU)));

    const uint8_t maskBit = mask ? 0x80U : 0x00U;
    if (payload.size() < 126) {
        out.push_back(static_cast<uint8_t>(maskBit | payload.size()));
    } else if (payload.size() <= 0xFFFFU) {
        out.push_back(static_cast<uint8_t>(maskBit | 126U));
        out.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFFU));
        out.push_back(static_cast<uint8_t>(payload.size() & 0xFFU));
    } else {
        out.push_back(static_cast<uint8_t>(maskBit | 127U));
        const uint64_t len64 = payload.size();
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<uint8_t>((len64 >> shift) & 0xFFU));
        }
    }

    if (mask) {
        std::array<uint8_t, 4> maskKey{};
        if (RAND_bytes(maskKey.data(), static_cast<int>(maskKey.size())) != 1) {
            maskKey = {0x12, 0x34, 0x56, 0x78};
        }
        out.insert(out.end(), maskKey.begin(), maskKey.end());
        for (size_t i = 0; i < payload.size(); ++i) {
            out.push_back(payload[i] ^ maskKey[i & 3U]);
        }
    } else {
        out.insert(out.end(), payload.begin(), payload.end());
    }
    return out;
}

void sendWsText(const trantor::TcpConnectionPtr& conn, std::string_view text, bool mask = false) {
    if (!conn || !conn->connected()) {
        return;
    }
    const std::span<const uint8_t> bytes(
        reinterpret_cast<const uint8_t*>(text.data()),
        text.size());
    auto frame = encodeWsFrame(0x01U, bytes, mask);
    conn->send(reinterpret_cast<const char*>(frame.data()), frame.size());
}

void sendWsPong(const trantor::TcpConnectionPtr& conn, std::span<const uint8_t> payload, bool mask = false) {
    if (!conn || !conn->connected()) {
        return;
    }
    auto frame = encodeWsFrame(0x0AU, payload, mask);
    conn->send(reinterpret_cast<const char*>(frame.data()), frame.size());
}

void sendWsClose(const trantor::TcpConnectionPtr& conn, bool mask = false) {
    if (!conn || !conn->connected()) {
        return;
    }
    auto frame = encodeWsFrame(0x08U, {}, mask);
    conn->send(reinterpret_cast<const char*>(frame.data()), frame.size());
}

struct ParsedUrl {
    std::string scheme;
    std::string host;
    uint16_t port{80};
    std::string path{"/"};
};

std::optional<ParsedUrl> parseSimpleUrl(std::string_view url) {
    auto parsed = net::parseSimpleUrl(url);
    if (!parsed) return std::nullopt;
    return ParsedUrl{parsed->scheme, parsed->host, parsed->port, parsed->path};
}

uint64_t getJsonU64(const nlohmann::json& obj, const char* key, uint64_t fallback = 0) {
    if (!obj.is_object() || !obj.contains(key)) {
        return fallback;
    }
    const auto& v = obj.at(key);
    if (v.is_number_unsigned()) {
        return v.get<uint64_t>();
    }
    if (v.is_number_integer()) {
        const auto val = v.get<int64_t>();
        return val >= 0 ? static_cast<uint64_t>(val) : fallback;
    }
    if (v.is_string()) {
        const auto s = v.get<std::string>();
        uint64_t parsed = 0;
        auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), parsed);
        if (ec == std::errc{} && ptr == s.data() + s.size()) {
            return parsed;
        }
    }
    return fallback;
}

int64_t getJsonI64(const nlohmann::json& obj, const char* key, int64_t fallback = 0) {
    if (!obj.is_object() || !obj.contains(key)) {
        return fallback;
    }
    const auto& v = obj.at(key);
    if (v.is_number_integer()) {
        return v.get<int64_t>();
    }
    if (v.is_number_unsigned()) {
        return static_cast<int64_t>(v.get<uint64_t>());
    }
    if (v.is_string()) {
        const auto s = v.get<std::string>();
        int64_t parsed = 0;
        auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), parsed);
        if (ec == std::errc{} && ptr == s.data() + s.size()) {
            return parsed;
        }
    }
    return fallback;
}

bool getJsonBool(const nlohmann::json& obj, const char* key, bool fallback = false) {
    if (!obj.is_object() || !obj.contains(key)) {
        return fallback;
    }
    const auto& v = obj.at(key);
    if (v.is_boolean()) {
        return v.get<bool>();
    }
    if (v.is_number_integer()) {
        return v.get<int64_t>() != 0;
    }
    if (v.is_string()) {
        const auto s = toLowerAscii(v.get<std::string>());
        if (s == "true" || s == "1" || s == "yes") return true;
        if (s == "false" || s == "0" || s == "no") return false;
    }
    return fallback;
}

std::string getJsonString(const nlohmann::json& obj, const char* key, std::string_view fallback = {}) {
    if (!obj.is_object() || !obj.contains(key)) {
        return std::string(fallback);
    }
    const auto& v = obj.at(key);
    if (v.is_string()) {
        return v.get<std::string>();
    }
    if (v.is_number_integer()) {
        return std::to_string(v.get<int64_t>());
    }
    if (v.is_number_unsigned()) {
        return std::to_string(v.get<uint64_t>());
    }
    return std::string(fallback);
}

std::string genderToOb11(protocol::BotGender g) {
    switch (g) {
        case protocol::BotGender::Male:
            return "male";
        case protocol::BotGender::Female:
            return "female";
        default:
            return "unknown";
    }
}

std::string roleToOb11(protocol::GroupMemberPermission perm) {
    switch (perm) {
        case protocol::GroupMemberPermission::Owner:
            return "owner";
        case protocol::GroupMemberPermission::Admin:
            return "admin";
        default:
            return "member";
    }
}

nlohmann::json okResp(nlohmann::json data, const std::optional<nlohmann::json>& echo = std::nullopt) {
    nlohmann::json out = {
        {"status", "ok"},
        {"retcode", 0},
        {"data", std::move(data)},
    };
    if (echo.has_value()) {
        out["echo"] = *echo;
    }
    return out;
}

nlohmann::json errResp(
    int retcode,
    std::string message,
    const std::optional<nlohmann::json>& echo = std::nullopt) {
    nlohmann::json out = {
        {"status", "failed"},
        {"retcode", retcode},
        {"data", nullptr},
        {"message", message},
        {"wording", std::move(message)},
    };
    if (echo.has_value()) {
        out["echo"] = *echo;
    }
    return out;
}

void sendHttpResponse(
    const trantor::TcpConnectionPtr& conn,
    int statusCode,
    std::string_view reason,
    std::string_view contentType,
    std::string_view body,
    bool closeConnection = true) {
    if (!conn || !conn->connected()) {
        return;
    }
    std::string resp =
        "HTTP/1.1 " + std::to_string(statusCode) + " " + std::string(reason) + "\r\n"
        "Content-Type: " + std::string(contentType) + "\r\n"
        "Content-Length: " + std::to_string(body.size()) + "\r\n"
        "Cache-Control: no-store\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: " + std::string(closeConnection ? "close" : "keep-alive") + "\r\n\r\n";
    resp.append(body);
    conn->send(resp);
    if (closeConnection) {
        conn->shutdown();
    }
}

enum class WsRole {
    Universal,
    ApiOnly,
    EventOnly,
};

struct ConnSession {
    enum class Mode {
        Http,
        WebSocket,
    };

    Mode mode{Mode::Http};
    WsRole role{WsRole::Universal};
    bool allowHttp{true};
    bool allowWs{true};
    std::string buffer;
    bool hasPartialFragment{false};
    uint8_t partialOpcode{0};
    std::vector<uint8_t> fragmentPayload;
};

struct HttpRequest {
    std::string method;
    std::string path;
    std::unordered_map<std::string, std::string> query;
    std::unordered_map<std::string, std::string> headers;
    std::string body;
};

std::unordered_map<std::string, std::string> parseFormOrQuery(std::string_view raw) {
    std::unordered_map<std::string, std::string> out;
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t amp = raw.find('&', pos);
        const std::string_view pair =
            (amp == std::string_view::npos) ? raw.substr(pos) : raw.substr(pos, amp - pos);
        if (!pair.empty()) {
            const size_t eq = pair.find('=');
            if (eq == std::string_view::npos) {
                out[urlDecode(pair)] = "";
            } else {
                out[urlDecode(pair.substr(0, eq))] = urlDecode(pair.substr(eq + 1));
            }
        }
        if (amp == std::string_view::npos) {
            break;
        }
        pos = amp + 1;
    }
    return out;
}

std::optional<HttpRequest> tryConsumeHttpRequest(std::string& buf, bool& malformed) {
    malformed = false;
    const size_t headerEnd = buf.find("\r\n\r\n");
    if (headerEnd == std::string::npos) {
        if (buf.size() > 65536) {
            malformed = true;
        }
        return std::nullopt;
    }

    const std::string_view headView(buf.data(), headerEnd);
    const size_t firstLineEnd = headView.find("\r\n");
    const std::string_view reqLine =
        (firstLineEnd == std::string_view::npos) ? headView : headView.substr(0, firstLineEnd);

    const size_t sp1 = reqLine.find(' ');
    const size_t sp2 = (sp1 == std::string_view::npos) ? std::string_view::npos : reqLine.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) {
        malformed = true;
        return std::nullopt;
    }

    HttpRequest req;
    req.method = toLowerAscii(reqLine.substr(0, sp1));
    const std::string_view target = reqLine.substr(sp1 + 1, sp2 - sp1 - 1);
    const size_t qPos = target.find('?');
    if (qPos == std::string_view::npos) {
        req.path = std::string(target);
    } else {
        req.path = std::string(target.substr(0, qPos));
        req.query = parseFormOrQuery(target.substr(qPos + 1));
    }

    size_t linePos = (firstLineEnd == std::string_view::npos) ? headView.size() : firstLineEnd + 2;
    while (linePos < headView.size()) {
        const size_t nextEnd = headView.find("\r\n", linePos);
        const std::string_view line =
            (nextEnd == std::string_view::npos)
                ? headView.substr(linePos)
                : headView.substr(linePos, nextEnd - linePos);
        const size_t colon = line.find(':');
        if (colon != std::string_view::npos) {
            req.headers[toLowerAscii(trimAscii(line.substr(0, colon)))] =
                trimAscii(line.substr(colon + 1));
        }
        if (nextEnd == std::string_view::npos) {
            break;
        }
        linePos = nextEnd + 2;
    }

    size_t contentLength = 0;
    if (auto it = req.headers.find("content-length"); it != req.headers.end()) {
        size_t cl = 0;
        const auto& val = it->second;
        auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), cl);
        if (ec != std::errc{} || ptr != val.data() + val.size() || cl > kMaxHttpBodyBytes) {
            malformed = true;
            return std::nullopt;
        }
        contentLength = cl;
    }

    const size_t totalNeeded = headerEnd + 4 + contentLength;
    if (buf.size() < totalNeeded) {
        return std::nullopt;
    }

    req.body = buf.substr(headerEnd + 4, contentLength);
    buf.erase(0, totalNeeded);
    return req;
}

nlohmann::json queryMapToParams(const std::unordered_map<std::string, std::string>& q) {
    nlohmann::json params = nlohmann::json::object();
    for (const auto& [k, v] : q) {
        if (k == "access_token") {
            continue;
        }
        if (v == "true") {
            params[k] = true;
        } else if (v == "false") {
            params[k] = false;
        } else {
            params[k] = v;
        }
    }
    return params;
}

nlohmann::json buildMessagePayloadJson(
    const protocol::MessageSegment* dummy,
    const std::vector<protocol::MessageSegment>& segs,
    const std::string& postFormat) {
    (void)dummy;
    if (postFormat == "string") {
        return segmentsToCqString(segs);
    }
    return segmentsToJsonArray(segs);
}

}  // namespace

struct OneBot11Server::Impl {
    struct ReverseWsLink {
        ParsedUrl url;
        std::shared_ptr<trantor::TcpClient> client;
        std::shared_ptr<trantor::Resolver> resolver;
        trantor::TcpConnectionPtr conn;
        bool upgraded{false};
        bool stopped{false};
        bool retryScheduled{false};
        std::string buf;
        std::string expectedAccept;
    };

    trantor::EventLoop* loop{nullptr};
    std::shared_ptr<runtime::BotClient> client;
    OneBot11Config config;

    std::atomic<bool> running{false};
    std::atomic<uint16_t> boundHttpPort{0};
    std::atomic<uint16_t> boundWsPort{0};

    std::unique_ptr<trantor::TcpServer> primaryServer;
    std::unique_ptr<trantor::TcpServer> secondaryWsServer;
    trantor::TimerId heartbeatTimer{0};
    uint64_t listenerId{0};

    std::mutex wsMutex;
    std::unordered_map<trantor::TcpConnectionPtr, WsRole> wsClients;
    std::vector<std::shared_ptr<ReverseWsLink>> reverseLinks;

    std::atomic<std::size_t> activeWebhooks{0};

    Impl(trantor::EventLoop* l, std::shared_ptr<runtime::BotClient> c, OneBot11Config cfg)
        : loop(l), client(std::move(c)), config(std::move(cfg)) {}

    uint64_t selfId() const noexcept {
        return (client && client->session()) ? client->session()->uin() : 0;
    }

    bool checkAuth(const HttpRequest& req, int& outStatus) const {
        if (config.managementOnly && req.headers.contains("origin")) {
            outStatus = 403;
            return false;
        }
        if (config.managementOnly && (config.accessToken.empty() || req.query.contains("access_token"))) {
            outStatus = 401;
            return false;
        }
        if (config.accessToken.empty()) {
            return true;
        }
        std::string provided;
        if (auto authIt = req.headers.find("authorization"); authIt != req.headers.end()) {
            const std::string lower = toLowerAscii(authIt->second);
            if (lower.rfind("bearer ", 0) == 0) {
                provided = authIt->second.substr(7);
            } else if (lower.rfind("token ", 0) == 0) {
                provided = authIt->second.substr(6);
            } else {
                provided = authIt->second;
            }
        } else if (auto qIt = req.query.find("access_token"); qIt != req.query.end()) {
            provided = qIt->second;
        }

        if (provided.empty()) {
            outStatus = 401;
            return false;
        }
        if (provided.size() != config.accessToken.size() ||
            CRYPTO_memcmp(provided.data(), config.accessToken.data(), provided.size()) != 0) {
            outStatus = 403;
            return false;
        }
        return true;
    }

    nlohmann::json makeMetaEvent(std::string_view metaType, std::string_view subType = {}) const {
        const bool online = client && client->session() && client->session()->isOnline();
        nlohmann::json ev = {
            {"time", static_cast<int64_t>(std::time(nullptr))},
            {"self_id", selfId()},
            {"post_type", "meta_event"},
            {"meta_event_type", std::string(metaType)},
        };
        if (metaType == "lifecycle") {
            ev["sub_type"] = std::string(subType);
        } else if (metaType == "heartbeat") {
            ev["status"] = {{"online", online}, {"good", online}};
            ev["interval"] = config.heartbeatIntervalMs;
        }
        return ev;
    }

    void broadcastEvent(const nlohmann::json& eventJson) {
        const std::string dumped = eventJson.dump();
        std::vector<trantor::TcpConnectionPtr> targets;
        {
            std::lock_guard lock(wsMutex);
            for (const auto& [conn, role] : wsClients) {
                if (role == WsRole::Universal || role == WsRole::EventOnly) {
                    targets.push_back(conn);
                }
            }
        }
        for (const auto& conn : targets) {
            sendWsText(conn, dumped, false);
        }
        {
            std::lock_guard lock(wsMutex);
            for (const auto& rlink : reverseLinks) {
                if (rlink->upgraded && rlink->conn && rlink->conn->connected()) {
                    sendWsText(rlink->conn, dumped, true);
                }
            }
        }
        postWebhooks(dumped);
    }

    void postWebhooks(const std::string& body) {
        if (!running.load() || config.httpPostUrls.empty()) {
            return;
        }
        for (const auto& urlStr : config.httpPostUrls) {
            if (activeWebhooks.fetch_add(1) >= 128) { activeWebhooks.fetch_sub(1); continue; }
            std::unordered_map<std::string, std::string> headers{
                {"Content-Type", "application/json"}, {"X-Self-ID", std::to_string(selfId())}};
            if (!config.accessToken.empty()) headers["Authorization"] = "Bearer " + config.accessToken;
            if (!config.webhookSecret.empty()) headers["X-Signature"] = "sha1=" + computeHmacSha1Hex(config.webhookSecret, body);
            std::weak_ptr<Impl> weakThis = weakFromThis();
            net::asyncHttp(loop, "POST", urlStr, std::move(headers), body, 65536,
                [weakThis](auto) { if (auto self = weakThis.lock()) self->activeWebhooks.fetch_sub(1); });
        }
    }

    void hookBotClient() {
        if (!client) {
            return;
        }
        std::weak_ptr<Impl> weakThis = weakFromThis();
        runtime::BotClientCallbacks cbs;
        cbs.onOnline = [weakThis]() {
            if (auto self = weakThis.lock()) {
                self->broadcastEvent(self->makeMetaEvent("lifecycle", "enable"));
            }
        };
        cbs.onOffline = [weakThis](std::string, std::string, std::string) {
            if (auto self = weakThis.lock()) {
                self->broadcastEvent(self->makeMetaEvent("lifecycle", "disable"));
            }
        };
        cbs.onMessage = [weakThis](const protocol::BotMessage& msg, int64_t messageId) {
            auto self = weakThis.lock();
            if (!self || !self->running.load()) {
                return;
            }
            if (msg.isOutgoing && !self->config.reportSelfMessage) {
                return;
            }
            std::vector<protocol::MessageSegment> resolvedSegs = msg.segments;
            for (auto& seg : resolvedSegs) {
                if (seg.kind == protocol::SegmentKind::Reply && seg.replySeq != 0) {
                    if (auto found = self->client->messageStore().findIdBySeq(
                            msg.chatType, msg.peerUin, seg.replySeq);
                        found.has_value()) {
                        seg.replySeq = static_cast<uint64_t>(*found);
                    }
                }
            }
            const bool isGroup = msg.chatType == protocol::ChatType::Group;
            auto publish = [weakThis, msg, messageId](std::vector<protocol::MessageSegment> segs) {
                auto current = weakThis.lock();
                if (!current || !current->running.load()) {
                    return;
                }
                const std::string raw = segmentsToCqString(segs);
                nlohmann::json ev = {
                    {"time", static_cast<int64_t>(msg.timestamp ? msg.timestamp : std::time(nullptr))},
                    {"self_id", current->selfId()},
                    {"post_type", "message"},
                    {"message_type", msg.chatType == protocol::ChatType::Group ? "group" : "private"},
                    {"sub_type",
                     msg.chatType == protocol::ChatType::Group
                         ? "normal"
                         : (msg.chatType == protocol::ChatType::Temp ? "group" : "friend")},
                    {"message_id", messageId},
                    {"real_id", msg.sequence},
                    {"user_id", msg.senderUin},
                    {"message", buildMessagePayloadJson(nullptr, segs, current->config.postFormat)},
                    {"raw_message", raw},
                    {"font", 0},
                };
                if (msg.chatType == protocol::ChatType::Group) {
                    ev["group_id"] = msg.peerUin;
                    ev["sender"] = {
                        {"user_id", msg.senderUin},
                        {"nickname", msg.senderName.empty() ? msg.senderCard : msg.senderName},
                        {"card", msg.senderCard},
                        {"role", "member"},
                    };
                } else {
                    ev["sender"] = {
                        {"user_id", msg.senderUin},
                        {"nickname", msg.senderName},
                    };
                }
                current->broadcastEvent(std::move(ev));
            };
            std::vector<std::size_t> imageIndexes;
            for (std::size_t i = 0; i < resolvedSegs.size(); ++i) {
                const auto& seg = resolvedSegs[i];
                const bool signedUrl = seg.url.find("&rkey=") != std::string::npos;
                if (seg.kind == protocol::SegmentKind::Image && !seg.fileId.empty() && !signedUrl) {
                    imageIndexes.push_back(i);
                }
            }
            if (imageIndexes.empty()) {
                publish(std::move(resolvedSegs));
            } else {
                struct ImageResolve {
                    int pending{0};
                    bool launching{true};
                    bool published{false};
                };
                auto state = std::make_shared<ImageResolve>();
                state->pending = static_cast<int>(imageIndexes.size());
                auto segments = std::make_shared<std::vector<protocol::MessageSegment>>(std::move(resolvedSegs));
                auto finishOne = [state, segments, publish]() {
                    if (--state->pending != 0 || state->launching || state->published) {
                        return;
                    }
                    state->published = true;
                    publish(std::move(*segments));
                };
                for (const std::size_t index : imageIndexes) {
                    self->client->resolveImageDownloadUrl(
                        isGroup, (*segments)[index],
                        [segments, index, finishOne](std::string url) {
                            if (!url.empty()) {
                                (*segments)[index].url = std::move(url);
                            }
                            finishOne();
                        });
                }
                state->launching = false;
                if (state->pending == 0 && !state->published) {
                    state->published = true;
                    publish(std::move(*segments));
                }
            }
            for (const auto& seg : msg.segments) {
                if (seg.kind != protocol::SegmentKind::File) {
                    continue;
                }
                if (msg.chatType == protocol::ChatType::Group) {
                    self->broadcastEvent({
                        {"time", static_cast<int64_t>(msg.timestamp ? msg.timestamp : std::time(nullptr))},
                        {"self_id", self->selfId()},
                        {"post_type", "notice"},
                        {"notice_type", "group_upload"},
                        {"group_id", msg.peerUin},
                        {"user_id", msg.senderUin},
                        {"file", {{"id", seg.fileId}, {"name", seg.fileName}, {"size", seg.fileSize}, {"busid", seg.busiType}}},
                    });
                } else {
                    self->broadcastEvent({
                        {"time", static_cast<int64_t>(msg.timestamp ? msg.timestamp : std::time(nullptr))},
                        {"self_id", self->selfId()},
                        {"post_type", "notice"},
                        {"notice_type", "offline_file"},
                        {"user_id", msg.senderUin},
                        {"file", {{"id", seg.fileId}, {"name", seg.fileName}, {"size", seg.fileSize}, {"url", seg.url}}},
                    });
                }
            }
        };

        cbs.onNotice = [weakThis](const protocol::PushEvent& notice) {
            auto self = weakThis.lock();
            if (!self || !self->running.load()) {
                return;
            }
            const int64_t now = static_cast<int64_t>(std::time(nullptr));
            if (const auto* fr = std::get_if<protocol::FriendRecallNotice>(&notice)) {
                const uint64_t peer = fr->fromUin != 0 ? fr->fromUin : fr->toUin;
                const auto msgId = self->client->messageStore().findIdBySeq(
                    protocol::ChatType::Private, peer, fr->sequence);
                self->broadcastEvent({
                    {"time", now},
                    {"self_id", self->selfId()},
                    {"post_type", "notice"},
                    {"notice_type", "friend_recall"},
                    {"user_id", fr->fromUin},
                    {"message_id", msgId.value_or(static_cast<int64_t>(fr->sequence))},
                });
            } else if (const auto* gr = std::get_if<protocol::GroupRecallNotice>(&notice)) {
                const auto msgId = self->client->messageStore().findIdBySeq(
                    protocol::ChatType::Group, gr->groupUin, gr->sequence);
                self->broadcastEvent({
                    {"time", now},
                    {"self_id", self->selfId()},
                    {"post_type", "notice"},
                    {"notice_type", "group_recall"},
                    {"group_id", gr->groupUin},
                    {"user_id", gr->authorUin},
                    {"operator_id", gr->operatorUin},
                    {"message_id", msgId.value_or(static_cast<int64_t>(gr->sequence))},
                });
            } else if (const auto* nudge = std::get_if<protocol::GroupNudgeNotice>(&notice)) {
                self->broadcastEvent({
                    {"time", now},
                    {"self_id", self->selfId()},
                    {"post_type", "notice"},
                    {"notice_type", "notify"},
                    {"sub_type", "poke"},
                    {"group_id", nudge->groupUin},
                    {"user_id", nudge->operatorUin},
                    {"operator_id", nudge->operatorUin},
                    {"target_id", nudge->targetUin},
                    {"action", nudge->action},
                    {"suffix", nudge->suffix},
                });
            } else if (const auto* react = std::get_if<protocol::GroupReactionNotice>(&notice)) {
                const auto msgId = self->client->messageStore().findIdBySeq(
                    protocol::ChatType::Group, react->groupUin, react->sequence);
                self->broadcastEvent({
                    {"time", now},
                    {"self_id", self->selfId()},
                    {"post_type", "notice"},
                    {"notice_type", "group_msg_emoji_like"},
                    {"group_id", react->groupUin},
                    {"user_id", react->operatorUin},
                    {"message_id", msgId.value_or(static_cast<int64_t>(react->sequence))},
                    {"is_add", react->isAdd},
                    {"likes", {{{"emoji_id", react->code}, {"count", react->count}}}},
                });
            } else if (const auto* mc = std::get_if<protocol::GroupMemberChangeNotice>(&notice)) {
                std::string noticeType = mc->isIncrease ? "group_increase" : "group_decrease";
                std::string subType;
                if (mc->isIncrease) {
                    subType = (mc->subType == 131) ? "invite" : "approve";
                } else {
                    if (mc->subType == 3) {
                        subType = "kick_me";
                    } else if (mc->subType == 131) {
                        subType = "kick";
                    } else {
                        subType = "leave";
                    }
                }
                self->broadcastEvent({
                    {"time", now},
                    {"self_id", self->selfId()},
                    {"post_type", "notice"},
                    {"notice_type", noticeType},
                    {"sub_type", subType},
                    {"group_id", mc->groupUin},
                    {"user_id", mc->memberUin},
                    {"operator_id", mc->operatorUin},
                });
            }
        };

        cbs.onRequest = [weakThis](const protocol::PushEvent& reqEv) {
            auto self = weakThis.lock();
            if (!self || !self->running.load()) {
                return;
            }
            const int64_t now = static_cast<int64_t>(std::time(nullptr));
            if (const auto* fr = std::get_if<protocol::FriendRequestNotice>(&reqEv)) {
                self->broadcastEvent({
                    {"time", now},
                    {"self_id", self->selfId()},
                    {"post_type", "request"},
                    {"request_type", "friend"},
                    {"user_id", fr->sourceUin},
                    {"comment", fr->message},
                    {"flag", fr->sourceUid},
                });
            } else if (const auto* jr = std::get_if<protocol::GroupJoinRequestNotice>(&reqEv)) {
                self->broadcastEvent({
                    {"time", now},
                    {"self_id", self->selfId()},
                    {"post_type", "request"},
                    {"request_type", "group"},
                    {"sub_type", "add"},
                    {"group_id", jr->groupUin},
                    {"user_id", jr->targetUin},
                    {"comment", jr->comment},
                    {"flag", std::to_string(jr->groupUin) + ":0:1"},
                });
            } else if (const auto* inv = std::get_if<protocol::GroupInviteNotice>(&reqEv)) {
                self->broadcastEvent({
                    {"time", now},
                    {"self_id", self->selfId()},
                    {"post_type", "request"},
                    {"request_type", "group"},
                    {"sub_type", "invite"},
                    {"group_id", inv->groupUin},
                    {"user_id", inv->targetUin},
                    {"comment", ""},
                    {"flag", std::to_string(inv->groupUin) + ":0:22"},
                });
            }
        };

        if (listenerId != 0) {
            client->removeListener(listenerId);
        }
        listenerId = client->addListener(std::move(cbs));
    }

    std::weak_ptr<Impl> weakFromThis() {
        return selfWeak_;
    }
    std::weak_ptr<Impl> selfWeak_;

    void resolveReplySegments(std::vector<protocol::MessageSegment>& segs) const {
        if (!client) {
            return;
        }
        for (auto& seg : segs) {
            if (seg.kind == protocol::SegmentKind::Reply && seg.replySeq != 0) {
                if (auto rec = client->messageStore().findById(static_cast<int64_t>(seg.replySeq));
                    rec.has_value()) {
                    seg.replySeq = rec->sequence;
                    if (seg.replySenderUin == 0) {
                        seg.replySenderUin = rec->senderUin;
                    }
                    if (seg.replySenderUid.empty()) {
                        seg.replySenderUid = rec->senderUid;
                    }
                    if (seg.replyTime == 0) {
                        seg.replyTime = rec->timestamp;
                    }
                    if (seg.replyMsgUid == 0) {
                        seg.replyMsgUid = rec->qqMsgUid;
                    }
                }
            }
        }
    }

    void invokeAction(
        const std::string& action,
        const nlohmann::json& params,
        std::function<void(nlohmann::json)> callback,
        const std::optional<nlohmann::json>& echo = std::nullopt) {
        if (!client) {
            callback(errResp(10004, "BotClient is not configured", echo));
            return;
        }

        auto finish = [callback = std::move(callback), echo](nlohmann::json resp) {
            if (callback) {
                callback(std::move(resp));
            }
        };

        if (config.managementOnly) {
            if (!config.managementHandler || action.rfind("management/", 0) != 0) {
                finish(errResp(1404, "Unsupported management action", echo));
                return;
            }
            try {
                auto result = config.managementHandler(action, params);
                if (!result) finish(errResp(10003, result.error(), echo));
                else finish(okResp(std::move(*result), echo));
            } catch (const std::exception&) {
                finish(errResp(10003, "Invalid management request", echo));
            }
            return;
        }

        if (action == "get_status") {
            const bool online = client->session() && client->session()->isOnline();
            finish(okResp({{"online", online}, {"good", online}}, echo));
            return;
        }

        if (action == "get_version_info") {
            finish(okResp(
                {{"app_name", "DeepSuki-QQNT"},
                 {"app_version", std::string(kFrameworkVersion)},
                 {"protocol_version", "v11"}},
                echo));
            return;
        }

        if (action == "get_login_info") {
            if (!client->session() || client->session()->uin() == 0) {
                finish(errResp(10003, "BotSession is not authenticated", echo));
                return;
            }
            const auto uin = client->session()->uin();
            client->loadSelfProfile([finish = std::move(finish), echo, uin](std::string nick) {
                finish(okResp({{"user_id", uin}, {"nickname", std::move(nick)}}, echo));
            });
            return;
        }

        if (action == "can_send_image" || action == "can_send_record") {
            finish(okResp({{"yes", true}}, echo));
            return;
        }

        if (action == "get_image") {
            auto file = getJsonString(params, "file");
            if (file.empty()) file = getJsonString(params, "file_id");
            if (file.empty()) {
                finish(errResp(10002, "Missing required parameter 'file'", echo));
                return;
            }
            auto image = client->messageStore().findImage(file);
            if (!image) {
                finish(errResp(10004, "Image not found in message cache", echo));
                return;
            }
            const auto& seg = image->segment;
            nlohmann::json data = {{"file", file}, {"file_id", file}, {"file_name", seg.fileName},
                                   {"file_size", seg.fileSize}};
            const bool isGroup = image->chatType == protocol::ChatType::Group;
            const auto originalUrl = seg.url;
            client->resolveImageDownloadUrl(isGroup, std::move(image->segment),
                [finish, echo, originalUrl, data = std::move(data)](std::string url) mutable {
                    if (url.empty()) url = originalUrl;
                    if (url.empty()) {
                        finish(errResp(10003, "Image download URL unavailable", echo));
                        return;
                    }
                    data["url"] = std::move(url);
                    finish(okResp(std::move(data), echo));
                });
            return;
        }

        if (action == "get_msg") {
            const int64_t msgId = getJsonI64(params, "message_id");
            auto rec = client->messageStore().findById(msgId);
            if (!rec.has_value()) {
                finish(errResp(10004, "Message not found", echo));
                return;
            }
            const bool isGroup = (rec->chatType == protocol::ChatType::Group);
            nlohmann::json data = {
                {"time", static_cast<int64_t>(rec->timestamp)},
                {"message_type", isGroup ? "group" : "private"},
                {"message_id", rec->messageId},
                {"real_id", rec->sequence},
                {"sender", {{"user_id", rec->senderUin}, {"nickname", rec->senderName}}},
                {"message", buildMessagePayloadJson(nullptr, rec->segments, config.postFormat)},
                {"raw_message", segmentsToCqString(rec->segments)},
            };
            if (isGroup) {
                data["group_id"] = rec->peerUin;
            }
            finish(okResp(std::move(data), echo));
            return;
        }

        if (action == "send_private_msg" || action == "send_group_msg" || action == "send_msg") {
            if (!client->session() || !client->session()->isOnline()) {
                finish(errResp(10003, "BotSession is not online", echo));
                return;
            }
            if (!params.is_object() || !params.contains("message")) {
                finish(errResp(10002, "Missing required parameter 'message'", echo));
                return;
            }
            const bool autoEscape = getJsonBool(params, "auto_escape", false);
            auto parsedSegs = parseMessageJson(params.at("message"), autoEscape);
            if (!parsedSegs.has_value()) {
                finish(errResp(10002, parsedSegs.error(), echo));
                return;
            }
            resolveReplySegments(*parsedSegs);

            uint64_t groupId = getJsonU64(params, "group_id");
            uint64_t userId = getJsonU64(params, "user_id");
            const std::string msgType = getJsonString(params, "message_type");

            bool isGroup = false;
            if (action == "send_group_msg" || msgType == "group" || (action == "send_msg" && msgType.empty() && groupId != 0)) {
                isGroup = true;
            }

            if (isGroup) {
                if (groupId == 0) {
                    finish(errResp(10002, "Missing or invalid 'group_id'", echo));
                    return;
                }
                client->sendGroupMessage(
                    groupId,
                    std::move(*parsedSegs),
                    [finish = std::move(finish), echo](
                        std::expected<runtime::SentMessageInfo, std::string> res) {
                        if (!res.has_value()) {
                            finish(errResp(10003, res.error(), echo));
                            return;
                        }
                        finish(okResp({{"message_id", res->messageId}}, echo));
                    });
            } else {
                if (userId == 0) {
                    finish(errResp(10002, "Missing or invalid 'user_id'", echo));
                    return;
                }
                client->sendPrivateMessage(
                    userId,
                    std::move(*parsedSegs),
                    [finish = std::move(finish), echo](
                        std::expected<runtime::SentMessageInfo, std::string> res) {
                        if (!res.has_value()) {
                            finish(errResp(10003, res.error(), echo));
                            return;
                        }
                        finish(okResp({{"message_id", res->messageId}}, echo));
                    });
            }
            return;
        }

        if (action == "delete_msg") {
            const int64_t msgId = getJsonI64(params, "message_id");
            if (msgId <= 0) {
                finish(errResp(10002, "Missing or invalid 'message_id'", echo));
                return;
            }
            client->recallMessageById(
                msgId,
                [finish = std::move(finish), echo](std::expected<void, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    finish(okResp(nullptr, echo));
                });
            return;
        }

        if (action == "get_friend_list") {
            const bool noCache = getJsonBool(params, "no_cache", false);
            client->fetchFriends(
                noCache,
                [finish = std::move(finish), echo](
                    std::expected<std::vector<protocol::BotFriend>, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    nlohmann::json arr = nlohmann::json::array();
                    for (const auto& f : *res) {
                        arr.push_back({
                            {"user_id", f.uin},
                            {"nickname", f.nickname},
                            {"remark", f.remark},
                        });
                    }
                    finish(okResp(std::move(arr), echo));
                });
            return;
        }

        if (action == "get_group_list") {
            const bool noCache = getJsonBool(params, "no_cache", false);
            client->fetchGroups(
                noCache,
                [finish = std::move(finish), echo](
                    std::expected<std::vector<protocol::BotGroup>, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    nlohmann::json arr = nlohmann::json::array();
                    for (const auto& g : *res) {
                        arr.push_back({
                            {"group_id", g.groupUin},
                            {"group_name", g.groupName},
                            {"member_count", g.memberCount},
                            {"max_member_count", g.maxMemberCount},
                        });
                    }
                    finish(okResp(std::move(arr), echo));
                });
            return;
        }

        if (action == "get_group_info") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const bool noCache = getJsonBool(params, "no_cache", false);
            if (groupId == 0) {
                finish(errResp(10002, "Missing or invalid 'group_id'", echo));
                return;
            }
            client->fetchGroups(
                noCache,
                [groupId, finish = std::move(finish), echo](
                    std::expected<std::vector<protocol::BotGroup>, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    for (const auto& g : *res) {
                        if (g.groupUin == groupId) {
                            finish(okResp(
                                {{"group_id", g.groupUin},
                                 {"group_name", g.groupName},
                                 {"member_count", g.memberCount},
                                 {"max_member_count", g.maxMemberCount}},
                                echo));
                            return;
                        }
                    }
                    finish(errResp(10004, "Group not found", echo));
                });
            return;
        }

        if (action == "get_group_member_list") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const bool noCache = getJsonBool(params, "no_cache", false);
            if (groupId == 0) {
                finish(errResp(10002, "Missing or invalid 'group_id'", echo));
                return;
            }
            client->fetchGroupMembers(
                groupId,
                noCache,
                [finish = std::move(finish), echo](
                    std::expected<std::vector<protocol::BotGroupMember>, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    nlohmann::json arr = nlohmann::json::array();
                    for (const auto& m : *res) {
                        arr.push_back({
                            {"group_id", m.groupUin},
                            {"user_id", m.uin},
                            {"nickname", m.nickname},
                            {"card", m.card},
                            {"sex", "unknown"},
                            {"age", 0},
                            {"join_time", m.joinTime},
                            {"last_sent_time", m.lastMsgTime},
                            {"level", std::to_string(m.level)},
                            {"role", roleToOb11(m.permission)},
                            {"title", m.specialTitle},
                            {"shut_up_timestamp", m.shutUpTimestamp},
                        });
                    }
                    finish(okResp(std::move(arr), echo));
                });
            return;
        }

        if (action == "get_group_member_info") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const uint64_t userId = getJsonU64(params, "user_id");
            const bool noCache = getJsonBool(params, "no_cache", false);
            if (groupId == 0 || userId == 0) {
                finish(errResp(10002, "Missing 'group_id' or 'user_id'", echo));
                return;
            }
            client->fetchGroupMembers(
                groupId,
                noCache,
                [userId, finish = std::move(finish), echo](
                    std::expected<std::vector<protocol::BotGroupMember>, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    for (const auto& m : *res) {
                        if (m.uin == userId) {
                            finish(okResp(
                                {{"group_id", m.groupUin},
                                 {"user_id", m.uin},
                                 {"nickname", m.nickname},
                                 {"card", m.card},
                                 {"sex", "unknown"},
                                 {"age", 0},
                                 {"join_time", m.joinTime},
                                 {"last_sent_time", m.lastMsgTime},
                                 {"level", std::to_string(m.level)},
                                 {"role", roleToOb11(m.permission)},
                                 {"title", m.specialTitle},
                                 {"shut_up_timestamp", m.shutUpTimestamp}},
                                echo));
                            return;
                        }
                    }
                    finish(errResp(10004, "Group member not found", echo));
                });
            return;
        }

        if (action == "get_stranger_info") {
            const uint64_t userId = getJsonU64(params, "user_id");
            if (userId == 0) {
                finish(errResp(10002, "Missing or invalid 'user_id'", echo));
                return;
            }
            client->fetchStranger(
                userId,
                [finish = std::move(finish), echo](
                    std::expected<protocol::BotStranger, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    finish(okResp(
                        {{"user_id", res->uin},
                         {"nickname", res->nickname},
                         {"sex", genderToOb11(res->gender)},
                         {"age", res->age},
                         {"qid", res->qid},
                         {"level", res->level}},
                        echo));
                });
            return;
        }

        if (action == "get_group_msg_history") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            if (groupId == 0) {
                finish(errResp(10002, "Missing or invalid 'group_id'", echo));
                return;
            }
            const uint64_t endSeq = getJsonU64(params, "message_seq", 0);
            const uint64_t count = std::min<uint64_t>(std::max<uint64_t>(getJsonU64(params, "count", 20), 1), 100);
            const uint64_t startSeq = (endSeq >= count) ? (endSeq - count + 1) : 1;
            client->getGroupHistory(
                groupId,
                startSeq,
                endSeq > 0 ? endSeq : 20,
                [this, finish = std::move(finish), echo](
                    std::expected<std::vector<protocol::BotMessage>, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    nlohmann::json arr = nlohmann::json::array();
                    for (const auto& msg : *res) {
                        const auto storedId = client->messageStore().findIdBySeq(
                            msg.chatType, msg.peerUin, msg.sequence);
                        arr.push_back({
                            {"time", static_cast<int64_t>(msg.timestamp)},
                            {"message_type", "group"},
                            {"message_id", storedId.value_or(static_cast<int64_t>(msg.sequence))},
                            {"real_id", msg.sequence},
                            {"group_id", msg.peerUin},
                            {"user_id", msg.senderUin},
                            {"sender", {{"user_id", msg.senderUin}, {"nickname", msg.senderName}, {"card", msg.senderCard}}},
                            {"message", buildMessagePayloadJson(nullptr, msg.segments, config.postFormat)},
                            {"raw_message", segmentsToCqString(msg.segments)},
                        });
                    }
                    finish(okResp({{"messages", std::move(arr)}}, echo));
                });
            return;
        }

        if (action == "set_essence_msg" || action == "delete_essence_msg") {
            const int64_t msgId = getJsonI64(params, "message_id");
            auto rec = client->messageStore().findById(msgId);
            if (!rec.has_value() || rec->chatType != protocol::ChatType::Group) {
                finish(errResp(10004, "Group message not found for essence operation", echo));
                return;
            }
            client->setEssenceMessage(
                rec->peerUin,
                rec->sequence,
                rec->random,
                action == "set_essence_msg",
                [finish = std::move(finish), echo](std::expected<void, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    finish(okResp(nullptr, echo));
                });
            return;
        }

        if (action == "set_group_add_request") {
            const std::string flag = getJsonString(params, "flag");
            const bool approve = getJsonBool(params, "approve", true);
            const std::string reason = getJsonString(params, "reason");
            // Flag format emitted by PushEvent: "<group_uin>:<seq>:<sub_type>"
            const size_t c1 = flag.find(':');
            const size_t c2 = (c1 == std::string::npos) ? std::string::npos : flag.find(':', c1 + 1);
            if (c1 == std::string::npos || c2 == std::string::npos) {
                finish(errResp(10002, "Invalid group request flag format", echo));
                return;
            }
            uint64_t groupUin = 0;
            uint64_t seq = 0;
            uint64_t subType = 1;
            (void)std::from_chars(flag.data(), flag.data() + c1, groupUin);
            (void)std::from_chars(flag.data() + c1 + 1, flag.data() + c2, seq);
            (void)std::from_chars(flag.data() + c2 + 1, flag.data() + flag.size(), subType);
            client->setGroupNotification(
                seq,
                subType,
                groupUin,
                approve ? protocol::GroupNotificationOperate::Accept : protocol::GroupNotificationOperate::Reject,
                reason,
                [finish = std::move(finish), echo](std::expected<void, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    finish(okResp(nullptr, echo));
                });
            return;
        }

        if (action == "get_cookies" || action == "get_csrf_token" || action == "get_credentials") {
            const std::string domain = protocol::qzoneCookieDomain(getJsonString(params, "domain", "qun.qq.com"));
            client->fetchCookies(
                {domain},
                [action, domain, selfUin = client->session() ? client->session()->uin() : 0, finish = std::move(finish), echo](
                    std::expected<std::map<std::string, std::string>, std::string> res) {
                    if (!res.has_value()) {
                        finish(errResp(10003, res.error(), echo));
                        return;
                    }
                    std::string cookieStr = selfUin ? "uin=o" + std::to_string(selfUin) + "; p_uin=o" + std::to_string(selfUin) : "";
                    int32_t token = 0;
                    const auto found = res->find(domain);
                    if (found == res->end() || found->second.empty()) {
                        finish(errResp(10003, "Requested domain p_skey was not returned", echo));
                        return;
                    }
                    if (!cookieStr.empty()) cookieStr += "; ";
                    cookieStr += "p_skey=" + found->second;
                    token = computeGtk(found->second);
                    if (action == "get_csrf_token") {
                        finish(okResp({{"token", token}}, echo));
                    } else if (action == "get_cookies") {
                        finish(okResp({{"cookies", cookieStr}}, echo));
                    } else {
                        finish(okResp({{"cookies", cookieStr}, {"csrf_token", token}}, echo));
                    }
                });
            return;
        }

        if (action == "set_group_whole_ban") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const bool enable = getJsonBool(params, "enable", true);
            if (groupId == 0) { finish(errResp(10002, "Missing 'group_id'", echo)); return; }
            client->muteGroupGlobal(groupId, enable, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_group_ban") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const uint64_t userId = getJsonU64(params, "user_id");
            const uint32_t duration = static_cast<uint32_t>(getJsonU64(params, "duration", 1800));
            if (groupId == 0 || userId == 0) { finish(errResp(10002, "Missing 'group_id' or 'user_id'", echo)); return; }
            client->muteGroupMember(groupId, userId, duration, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_group_kick") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const uint64_t userId = getJsonU64(params, "user_id");
            const bool reject = getJsonBool(params, "reject_add_request", false);
            const std::string reason = getJsonString(params, "reason");
            if (groupId == 0 || userId == 0) { finish(errResp(10002, "Missing 'group_id' or 'user_id'", echo)); return; }
            client->kickGroupMember(groupId, userId, reject, reason, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_group_name") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const std::string name = getJsonString(params, "group_name");
            if (groupId == 0) { finish(errResp(10002, "Missing 'group_id'", echo)); return; }
            client->renameGroup(groupId, name, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_group_card") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const uint64_t userId = getJsonU64(params, "user_id");
            const std::string card = getJsonString(params, "card");
            if (groupId == 0 || userId == 0) { finish(errResp(10002, "Missing 'group_id' or 'user_id'", echo)); return; }
            client->setGroupMemberCard(groupId, userId, card, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_group_special_title") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const uint64_t userId = getJsonU64(params, "user_id");
            const std::string title = getJsonString(params, "special_title");
            if (groupId == 0 || userId == 0) { finish(errResp(10002, "Missing 'group_id' or 'user_id'", echo)); return; }
            client->setGroupMemberSpecialTitle(groupId, userId, title, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_group_leave") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            if (groupId == 0) { finish(errResp(10002, "Missing 'group_id'", echo)); return; }
            client->quitGroup(groupId, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_group_remark") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const std::string remark = getJsonString(params, "remark");
            if (groupId == 0) { finish(errResp(10002, "Missing 'group_id'", echo)); return; }
            client->setGroupRemark(groupId, remark, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "group_poke" || action == "friend_poke" || action == "send_poke") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const uint64_t userId = getJsonU64(params, "user_id");
            if (userId == 0) { finish(errResp(10002, "Missing 'user_id'", echo)); return; }
            const bool isGroup = (groupId != 0 && action != "friend_poke");
            client->sendNudge(isGroup ? groupId : userId, userId, isGroup, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_msg_emoji_like" || action == "set_group_reaction") {
            const int64_t msgId = getJsonI64(params, "message_id");
            uint64_t groupId = getJsonU64(params, "group_id");
            uint64_t seq = getJsonU64(params, "message_seq");
            if (msgId > 0) {
                if (auto rec = client->messageStore().findById(msgId); rec.has_value() && rec->chatType == protocol::ChatType::Group) {
                    groupId = rec->peerUin;
                    seq = rec->sequence;
                }
            }
            const std::string code = params.contains("emoji_id")
                                         ? getJsonString(params, "emoji_id")
                                         : getJsonString(params, "code");
            const bool isAdd = params.contains("set")
                                   ? getJsonBool(params, "set", true)
                                   : getJsonBool(params, "is_add", true);
            if (groupId == 0 || seq == 0 || code.empty()) {
                finish(errResp(10002, "Missing message target or emoji code", echo));
                return;
            }
            client->setGroupReaction(groupId, seq, code, isAdd, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_group_sign" || action == "send_group_sign") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            if (groupId == 0) { finish(errResp(10002, "Missing 'group_id'", echo)); return; }
            client->groupClockIn(groupId, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(
                    {{"title", res->title},
                     {"keep_day_text", res->keepDayText},
                     {"group_rank_text", res->groupRankText},
                     {"clock_in_time", res->clockInTime},
                     {"detail_url", res->detailUrl}},
                    echo));
            });
            return;
        }

        if (action == "get_friend_msg_history") {
            const uint64_t userId = getJsonU64(params, "user_id");
            const uint32_t count = static_cast<uint32_t>(getJsonU64(params, "count") == 0 ? 20 : getJsonU64(params, "count"));
            if (userId == 0) { finish(errResp(10002, "Missing 'user_id'", echo)); return; }
            client->getRoamHistory(userId, static_cast<uint32_t>(std::time(nullptr)), count,
                [finish = std::move(finish), echo, format = config.postFormat](auto res) {
                    if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                    nlohmann::json messages = nlohmann::json::array();
                    for (const auto& msg : *res) {
                        messages.push_back({
                            {"message_id", msg.sequence},
                            {"real_id", msg.sequence},
                            {"time", msg.timestamp},
                            {"sender", {{"user_id", msg.senderUin}, {"nickname", msg.senderName}}},
                            {"message", buildMessagePayloadJson(nullptr, msg.segments, format)},
                        });
                    }
                    finish(okResp({{"messages", std::move(messages)}}, echo));
                });
            return;
        }

        if (action == "get_group_at_all_remain") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            if (groupId == 0 || !client->session()) { finish(errResp(10002, "Missing 'group_id'", echo)); return; }
            msf::SsoRequestOptions opts;
            opts.command = "OidbSvcTrpcTcp.0x8a7_0";
            opts.payload = protocol::buildGroupAtAllRemainOidb(client->session()->uin(), groupId);
            opts.protocol = codec::ServiceProtocol::Protocol12;
            opts.encrypt = codec::EncryptType::D2Key;
            opts.signIfWhitelisted = true;
            client->session()->sendSsoRequest(std::move(opts), [finish = std::move(finish), echo](auto resp) {
                if (!resp.has_value() || resp->retcode != 0) {
                    finish(errResp(10003, resp.has_value() ? "at-all query failed" : resp.error().message, echo));
                    return;
                }
                auto parsed = protocol::parseGroupAtAllRemainOidb(resp->payload);
                if (!parsed.has_value()) { finish(errResp(10003, parsed.error(), echo)); return; }
                finish(okResp({{"can_at_all", parsed->canAtAll}, {"remain_at_all_count_for_uin", parsed->remainForUin}, {"remain_at_all_count_for_group", parsed->remainForGroup}}, echo));
            });
            return;
        }

        if (action == "set_online_status") {
            protocol::SetStatusRequest req;
            req.status = static_cast<int32_t>(getJsonI64(params, "status") == 0 ? 10 : getJsonI64(params, "status"));
            client->setOnlineStatus(req, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                if (res->errCode != 0) { finish(errResp(10003, res->errMsg, echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "upload_group_file" || action == "upload_private_file") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const uint64_t userId = getJsonU64(params, "user_id");
            protocol::MessageSegment seg;
            seg.kind = protocol::SegmentKind::File;
            seg.fileId = getJsonString(params, "file");
            seg.fileName = getJsonString(params, "name");
            const bool isGroup = action == "upload_group_file";
            if (seg.fileId.empty() || (isGroup ? groupId == 0 : userId == 0)) {
                finish(errResp(10002, "Missing file path or target id", echo));
                return;
            }
            runtime::prepareOutboundSegments(
                client->session(),
                isGroup ? protocol::ChatType::Group : protocol::ChatType::Private,
                isGroup ? groupId : userId,
                client->contacts().resolveUid(userId),
                {seg},
                {},
                [finish = std::move(finish), echo](auto prepared) {
                    if (!prepared.has_value()) { finish(errResp(10003, prepared.error(), echo)); return; }
                    std::string fileId;
                    if (!prepared->segments.empty()) fileId = prepared->segments.front().fileId;
                    finish(okResp({{"file_id", fileId}}, echo));
                });
            return;
        }

        if (action == "qzone_list_albums" || action == "qzone_list_photos" || action == "qzone_list_group_albums" ||
            action == "qzone_list_feeds") {
            if (!client->session() || !client->session()->isOnline()) {
                finish(errResp(10003, "BotSession is not online", echo));
                return;
            }
            const uint64_t hostUin = getJsonU64(params, "user_id") == 0 ? client->session()->uin() : getJsonU64(params, "user_id");
            if (action == "qzone_list_photos" && getJsonString(params, "album_id").empty()) {
                finish(errResp(10002, "Missing album_id", echo)); return;
            }
            client->fetchCookies({"qzone.qq.com", "user.qzone.qq.com", "h5.qzone.qq.com"},
                [finish = std::move(finish), echo, action, hostUin, params, selfUin = client->session()->uin(), loop = client->session()->eventLoop()](auto cookies) {
                    if (!cookies.has_value()) { finish(errResp(10003, cookies.error(), echo)); return; }
                    const auto key = cookies->find("qzone.qq.com");
                    const std::string pskey = key == cookies->end() ? std::string{} : key->second;
                    if (pskey.empty()) { finish(errResp(10003, "qzone p_skey cookie was not returned", echo)); return; }
                    const auto gtk = protocol::qzoneGtk(pskey);
                    std::string url;
                    if (action == "qzone_list_photos") {
                        url = protocol::qzonePhotoListUrl(hostUin, selfUin, getJsonString(params, "album_id"), gtk,
                            static_cast<uint32_t>(std::min<uint64_t>(getJsonU64(params, "page"), UINT32_MAX)), 30);
                    } else if (action == "qzone_list_group_albums") {
                        const auto group = getJsonU64(params, "group_id");
                        url = protocol::qunAlbumListUrl(group ? group : hostUin, gtk);
                    } else if (action == "qzone_list_feeds") {
                        const auto pos = static_cast<uint32_t>(std::min<uint64_t>(getJsonU64(params, "pos"), 500));
                        url = protocol::qzoneFeedListUrl(selfUin, gtk, pos);
                    } else {
                        url = protocol::qzoneAlbumListUrl(hostUin, selfUin, gtk, 0, 30);
                    }
                    protocol::qzoneHttpGet(loop, url, {{"uin", "o" + std::to_string(selfUin)}, {"p_uin", "o" + std::to_string(selfUin)}, {"p_skey", pskey}}, [finish = std::move(finish), echo](auto page) {
                        if (!page.has_value()) { finish(errResp(10003, page.error(), echo)); return; }
                        if (page->status < 200 || page->status >= 300) { finish(errResp(10003, "QZone HTTP status " + std::to_string(page->status), echo)); return; }
                        nlohmann::json result = nlohmann::json::parse(page->body, nullptr, false);
                        if (result.is_discarded()) {
                            const auto start = page->body.find('('), end = page->body.rfind(')');
                            if (start != std::string::npos && end != std::string::npos && end > start)
                                result = nlohmann::json::parse(page->body.substr(start + 1, end - start - 1), nullptr, false);
                        }
                        if (!result.is_object() || !result.contains("code") || !result["code"].is_number_integer()) {
                            finish(errResp(10003, "Invalid QZone response", echo)); return;
                        }
                        if (result["code"].get<int>() != 0) {
                            finish(errResp(10003, "QZone rejected the request (code " + std::to_string(result["code"].get<int>()) + ")", echo)); return;
                        }
                        finish(okResp({{"status", page->status}, {"body", page->body}}, echo));
                    });
                });
            return;
        }

        if (action == "qzone_publish" || action == "qzone_delete" || action == "qzone_comment" ||
            action == "qzone_create_album" || action == "qzone_delete_album" || action == "qzone_delete_photo") {
            if (!client->session() || !client->session()->isOnline()) {
                finish(errResp(10003, "BotSession is not online", echo)); return;
            }
            const auto self = client->session()->uin();
            const auto target = getJsonU64(params, "user_id") ? getJsonU64(params, "user_id") : self;
            const auto content = getJsonString(params, "content");
            const auto tid = getJsonString(params, "tid");
            const auto album = getJsonString(params, "album_id");
            const auto photo = getJsonString(params, "photo_id");
            const auto name = getJsonString(params, "name");
            if (action == "qzone_publish" && params.contains("visibility") && !params["visibility"].is_string()) {
                finish(errResp(10002, "visibility must be a string", echo)); return;
            }
            const auto visibility = getJsonString(params, "visibility", "public");
            if (action == "qzone_publish" && visibility != "public" &&
                visibility != "friends" && visibility != "private") {
                finish(errResp(10002, "visibility must be public, friends or private", echo)); return;
            }
            std::vector<std::string> zoneImages;
            if (action == "qzone_publish" && params.contains("images")) {
                if (!params["images"].is_array() || params["images"].size() > 9) {
                    finish(errResp(10002, "images must be an array of at most 9 base64 images", echo)); return;
                }
                std::size_t totalBytes = 0;
                for (const auto& image : params["images"]) {
                    if (!image.is_string()) { finish(errResp(10002, "invalid QZone image", echo)); return; }
                    const auto value = image.get<std::string>();
                    if (!value.starts_with("base64://") || value.size() <= 9) {
                        finish(errResp(10002, "QZone images must use base64://", echo)); return;
                    }
                    totalBytes += value.size() - 9;
                    if (totalBytes > 6U * 1024U * 1024U) {
                        finish(errResp(10002, "QZone images exceed size limit", echo)); return;
                    }
                    zoneImages.push_back(value.substr(9));
                }
            }
            if ((action == "qzone_publish" && content.empty() && zoneImages.empty()) ||
                (action == "qzone_comment" && (content.empty() || tid.empty())) ||
                (action == "qzone_delete" && tid.empty()) ||
                (action == "qzone_create_album" && name.empty()) ||
                (action == "qzone_delete_album" && album.empty()) ||
                (action == "qzone_delete_photo" && (album.empty() || photo.empty()))) {
                finish(errResp(10002, "Missing required QZone parameter", echo)); return;
            }
            std::map<std::string, std::string> form{{"format", "json"}, {"qzreferrer", "https://user.qzone.qq.com/"}};
            std::string endpoint;
            const auto own = std::to_string(self);
            const auto owner = std::to_string(target);
            if (action == "qzone_publish") {
                endpoint = "taotao.qzone.qq.com/cgi-bin/emotion_cgi_publish_v6";
                form.insert({{"con", content}, {"hostuin", own}, {"syn_tweet_version", "1"}, {"paramstr", "1"}, {"feedversion", "1"}, {"ver", "1"}, {"ugc_right", "1"}, {"to_sign", "0"}, {"code_version", "1"}});
            } else if (action == "qzone_delete") {
                endpoint = "taotao.qzone.qq.com/cgi-bin/emotion_cgi_delete_v6";
                form.insert({{"hostuin", own}, {"tid", tid}, {"code_version", "1"}});
            } else if (action == "qzone_comment") {
                endpoint = "taotao.qzone.qq.com/cgi-bin/emotion_cgi_re_feeds";
                form.insert({{"hostUin", owner}, {"uin", own}, {"topicId", owner + "_" + tid + "__1"}, {"content", content}, {"paramstr", "1"}});
            } else {
                endpoint = "photo.qzone.qq.com/cgi-bin/";
                form["hostUin"] = own;
                if (action == "qzone_create_album") {
                    endpoint += "cgi_create_album";
                    form.insert({{"albumname", name}, {"albumdesc", getJsonString(params, "description")}, {"priv", "1"}});
                } else if (action == "qzone_delete_album") {
                    endpoint += "cgi_del_album"; form["topicId"] = album;
                } else {
                    endpoint += "cgi_del_photo"; form["topicId"] = album; form["lloc"] = photo;
                }
            }
            client->fetchCookies({"qzone.qq.com"}, [finish = std::move(finish), echo, self, endpoint, action, content, visibility, zoneImages = std::move(zoneImages), form = std::move(form), loop = client->session()->eventLoop()](auto cookies) mutable {
                if (!cookies) { finish(errResp(10003, cookies.error(), echo)); return; }
                const auto it = cookies->find("qzone.qq.com");
                if (it == cookies->end() || it->second.empty()) { finish(errResp(10003, "qzone p_skey cookie was not returned", echo)); return; }
                const auto url = "https://user.qzone.qq.com/proxy/domain/" + endpoint + "?g_tk=" + std::to_string(protocol::qzoneGtk(it->second));
                auto complete = [finish = std::move(finish), echo, action](auto response) {
                    if (!response) { finish(errResp(10003, response.error(), echo)); return; }
                    if (response->status < 200 || response->status >= 300) { finish(errResp(10003, "QZone HTTP status " + std::to_string(response->status), echo)); return; }
                    nlohmann::json body = nlohmann::json::parse(response->body, nullptr, false);
                    if (body.is_discarded()) {
                        const auto start = response->body.find('('), end = response->body.rfind(')');
                        if (start != std::string::npos && end != std::string::npos && end > start)
                            body = nlohmann::json::parse(response->body.substr(start + 1, end - start - 1), nullptr, false);
                    }
                    if (!body.is_object() || !body.contains("code") || !body["code"].is_number_integer()) {
                        finish(errResp(10003, "Invalid QZone response", echo)); return;
                    }
                    if (body["code"].get<int>() != 0 || (body.contains("subcode") && body["subcode"].is_number_integer() && body["subcode"].get<int>() != 0)) {
                        finish(errResp(10003, "QZone rejected the request (code " + std::to_string(body["code"].get<int>()) + ")", echo)); return;
                    }
                    if (action == "qzone_publish") {
                        const bool hasTid = (body.contains("tid") && body["tid"].is_string() && !body["tid"].get<std::string>().empty()) ||
                            (body.contains("t1_tid") && body["t1_tid"].is_string() && !body["t1_tid"].get<std::string>().empty()) ||
                            (body.contains("data") && body["data"].is_object() && body["data"].contains("tid") &&
                             body["data"]["tid"].is_string() && !body["data"]["tid"].get<std::string>().empty());
                        if (!hasTid) { finish(errResp(10003, "QZone publish result is uncertain: missing post ID", echo)); return; }
                    }
                    finish(okResp(body, echo));
                };
                if (action == "qzone_publish") {
                    protocol::qzonePublish(loop, self, it->second, content.empty() ? " " : content,
                                           std::move(zoneImages), visibility, std::move(complete));
                } else {
                    protocol::qzoneHttpPost(loop, url, self, it->second, std::move(form), std::move(complete));
                }
            });
            return;
        }

        if (action == "set_group_admin") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const uint64_t userId = getJsonU64(params, "user_id");
            const bool enable = params.contains("enable")
                                    ? getJsonBool(params, "enable", true)
                                    : getJsonBool(params, "is_admin", true);
            if (groupId == 0 || userId == 0) { finish(errResp(10002, "Missing 'group_id' or 'user_id'", echo)); return; }
            client->setGroupAdmin(groupId, userId, enable, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "delete_friend") {
            const uint64_t userId = getJsonU64(params, "user_id");
            const bool block = params.contains("block")
                                   ? getJsonBool(params, "block", false)
                                   : getJsonBool(params, "temp_block", false);
            if (userId == 0) { finish(errResp(10002, "Missing 'user_id'", echo)); return; }
            client->deleteFriend(userId, block, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_friend_add_request") {
            std::string uid = getJsonString(params, "flag");
            if (uid.empty()) uid = getJsonString(params, "user_uid");
            if (uid.empty()) uid = client->contacts().resolveUid(getJsonU64(params, "user_id"));
            const bool approve = getJsonBool(params, "approve", true);
            if (uid.empty()) { finish(errResp(10002, "Missing friend request uid", echo)); return; }
            client->setFriendRequest(std::move(uid), approve, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "send_like") {
            const uint64_t userId = getJsonU64(params, "user_id");
            const uint32_t times = static_cast<uint32_t>(getJsonU64(params, "times") == 0 ? 1 : getJsonU64(params, "times"));
            if (userId == 0) { finish(errResp(10002, "Missing 'user_id'", echo)); return; }
            client->sendFriendLike(userId, times, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "get_rkey") {
            client->fetchRKeys([finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                nlohmann::json keys = nlohmann::json::array();
                for (const auto& key : *res) {
                    keys.push_back({
                        {"type", key.type},
                        {"ttl", key.ttlSeconds},
                        {"store_id", key.storeId},
                        {"create_time", key.createTime},
                        {"rkey", key.rkey},
                    });
                }
                finish(okResp({{"rkeys", std::move(keys)}}, echo));
            });
            return;
        }

        if (action == ".ocr_image" || action == "ocr_image") {
            const std::string image = getJsonString(params, "image");
            if (image.empty()) { finish(errResp(10002, "Missing 'image'", echo)); return; }
            client->ocrImage(image, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                nlohmann::json texts = nlohmann::json::array();
                for (const auto& text : res->texts) {
                    nlohmann::json points = nlohmann::json::array();
                    for (const auto& point : text.points) {
                        points.push_back({{"x", point.x}, {"y", point.y}});
                    }
                    texts.push_back({{"text", text.text}, {"confidence", text.confidence}, {"coordinates", std::move(points)}});
                }
                finish(okResp({{"language", res->language}, {"texts", std::move(texts)}}, echo));
            });
            return;
        }

        if (action == "recall_poke" || action == "delete_poke") {
            protocol::RecallNudgeRequest req;
            const int64_t messageId = getJsonI64(params, "message_id");
            req.tipsSeqId = getJsonU64(params, "tips_seq_id");
            if (messageId > 0) {
                if (auto rec = client->messageStore().findById(messageId); rec.has_value()) {
                    req.group = rec->chatType == protocol::ChatType::Group;
                    req.peerUin = rec->peerUin;
                    req.sequence = rec->sequence;
                    req.time = rec->timestamp;
                    req.messageUid = rec->qqMsgUid;
                }
            }
            if (getJsonU64(params, "group_id") != 0) {
                req.group = true;
                req.peerUin = getJsonU64(params, "group_id");
            } else if (getJsonU64(params, "user_id") != 0 && req.peerUin == 0) {
                req.peerUin = getJsonU64(params, "user_id");
            }
            if (getJsonU64(params, "message_seq") != 0) req.sequence = getJsonU64(params, "message_seq");
            if (getJsonU64(params, "time") != 0) req.time = getJsonU64(params, "time");
            if (getJsonU64(params, "message_uid") != 0) req.messageUid = getJsonU64(params, "message_uid");
            client->recallNudge(req, [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "get_group_files" || action == "get_group_root_files") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            if (groupId == 0 || !client->session()) { finish(errResp(10002, "Missing 'group_id'", echo)); return; }
            msf::SsoRequestOptions opts;
            opts.command = "OidbSvcTrpcTcp.0x6d8_1";
            opts.payload = protocol::buildGroupFileListOidb(
                groupId,
                getJsonString(params, "folder_id"),
                static_cast<uint32_t>(getJsonU64(params, "start")),
                static_cast<uint32_t>(getJsonU64(params, "count")));
            opts.protocol = codec::ServiceProtocol::Protocol12;
            opts.encrypt = codec::EncryptType::D2Key;
            opts.signIfWhitelisted = true;
            client->session()->sendSsoRequest(std::move(opts), [finish = std::move(finish), echo](auto resp) {
                if (!resp.has_value() || resp->retcode != 0) {
                    finish(errResp(10003, resp.has_value() ? "group file list failed" : resp.error().message, echo));
                    return;
                }
                auto parsed = protocol::parseGroupFileListOidb(resp->payload);
                if (!parsed.has_value()) { finish(errResp(10003, parsed.error(), echo)); return; }
                auto toJson = [](const protocol::GroupFsEntry& entry) {
                    return nlohmann::json{
                        {"id", entry.id},
                        {"parent_id", entry.parentId},
                        {"name", entry.name},
                        {"size", entry.size},
                        {"busid", entry.busId},
                        {"uploader", entry.uploaderUin},
                        {"upload_time", entry.uploadTime},
                        {"modify_time", entry.modifyTime},
                        {"download_times", entry.downloadTimes},
                        {"is_folder", entry.folder},
                    };
                };
                nlohmann::json files = nlohmann::json::array();
                nlohmann::json folders = nlohmann::json::array();
                for (const auto& file : parsed->files) files.push_back(toJson(file));
                for (const auto& folder : parsed->folders) folders.push_back(toJson(folder));
                finish(okResp({{"files", std::move(files)}, {"folders", std::move(folders)}, {"end", parsed->end}}, echo));
            });
            return;
        }

        if (action == "get_group_file_url") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            const std::string fileId = getJsonString(params, "file_id");
            const std::string fileName = getJsonString(params, "name");
            if (groupId == 0 || fileId.empty() || !client->session()) {
                finish(errResp(10002, "Missing 'group_id' or 'file_id'", echo));
                return;
            }
            msf::SsoRequestOptions opts;
            opts.command = "OidbSvcTrpcTcp.0x6d6_2";
            opts.payload = protocol::buildGroupFileDownloadOidb(groupId, fileId);
            opts.protocol = codec::ServiceProtocol::Protocol12;
            opts.encrypt = codec::EncryptType::D2Key;
            opts.signIfWhitelisted = true;
            client->session()->sendSsoRequest(std::move(opts), [finish = std::move(finish), echo, fileName](auto resp) {
                if (!resp.has_value() || resp->retcode != 0) {
                    finish(errResp(10003, resp.has_value() ? "group file url failed" : resp.error().message, echo));
                    return;
                }
                auto parsed = protocol::parseGroupFileDownloadOidb(resp->payload, fileName);
                if (!parsed.has_value()) { finish(errResp(10003, parsed.error(), echo)); return; }
                finish(okResp({{"url", *parsed}}, echo));
            });
            return;
        }

        if (action == "delete_group_file" || action == "create_group_file_folder" || action == "delete_group_folder") {
            const uint64_t groupId = getJsonU64(params, "group_id");
            if (groupId == 0 || !client->session()) { finish(errResp(10002, "Missing 'group_id'", echo)); return; }
            msf::SsoRequestOptions opts;
            opts.protocol = codec::ServiceProtocol::Protocol12;
            opts.encrypt = codec::EncryptType::D2Key;
            opts.signIfWhitelisted = true;
            std::uint32_t responseField = 1;
            if (action == "delete_group_file") {
                const std::string fileId = getJsonString(params, "file_id");
                if (fileId.empty()) { finish(errResp(10002, "Missing 'file_id'", echo)); return; }
                opts.command = "OidbSvcTrpcTcp.0x6d6_3";
                opts.payload = protocol::buildGroupFileDeleteOidb(groupId, fileId);
                responseField = 4;
            } else if (action == "delete_group_folder") {
                const std::string folderId = getJsonString(params, "folder_id");
                if (folderId.empty()) { finish(errResp(10002, "Missing 'folder_id'", echo)); return; }
                opts.command = "OidbSvcTrpcTcp.0x6d7_1";
                opts.payload = protocol::buildGroupFolderDeleteOidb(groupId, folderId);
                responseField = 2;
            } else {
                const std::string name = getJsonString(params, "name");
                if (name.empty()) { finish(errResp(10002, "Missing folder name", echo)); return; }
                opts.command = "OidbSvcTrpcTcp.0x6d7_0";
                opts.payload = protocol::buildGroupFolderCreateOidb(groupId, getJsonString(params, "folder_id"), name);
                responseField = 1;
            }
            const std::string command = opts.command;
            client->session()->sendSsoRequest(std::move(opts), [finish = std::move(finish), echo, responseField, command](auto resp) {
                if (!resp.has_value() || resp->retcode != 0) {
                    finish(errResp(10003, resp.has_value() ? "group file operation failed" : resp.error().message, echo));
                    return;
                }
                auto parsed = protocol::parseGroupFsAck(resp->payload, responseField, command);
                if (!parsed.has_value()) { finish(errResp(10003, parsed.error(), echo)); return; }
                finish(okResp(nullptr, echo));
            });
            return;
        }

        if (action == "set_input_status") {
            const auto userId = getJsonU64(params, "user_id");
            const auto eventType = getJsonI64(params, "event_type", -1);
            if (userId == 0 || eventType < 0 || eventType > 4) {
                finish(errResp(10002, "Invalid user_id or event_type", echo));
                return;
            }
            auto session = client->session();
            if (!session || !session->isOnline()) {
                finish(errResp(10003, "Session is not online", echo));
                return;
            }
            auto send = [client = client, session, userId, eventType, finish, echo]() {
                const auto uid = userId == session->uin() ? session->uid() : client->contacts().resolveUid(userId);
                if (uid.empty()) {
                    finish(errResp(10004, "Could not resolve user identity", echo));
                    return;
                }
                msf::SsoRequestOptions opts;
                opts.command = "OidbSvcTrpcTcp.0xcd4_1";
                opts.payload = protocol::buildInputStatusOidb(uid, static_cast<std::uint32_t>(eventType));
                opts.protocol = codec::ServiceProtocol::Protocol12;
                opts.encrypt = codec::EncryptType::D2Key;
                opts.signIfWhitelisted = true;
                session->sendSsoRequest(std::move(opts), [finish, echo](auto response) {
                    if (!response || response->retcode != 0) {
                        finish(errResp(10003, response ? "Input status request failed" : response.error().message, echo));
                        return;
                    }
                    auto oidb = protocol::decodeOidb(response->payload);
                    if (!oidb || oidb->result != 0 || oidb->command != 0xcd4 || oidb->service != 1) {
                        finish(errResp(10003, "Input status request rejected", echo));
                        return;
                    }
                    finish(okResp(nlohmann::json::object(), echo));
                });
            };
            if (userId == session->uin() || !client->contacts().resolveUid(userId).empty()) send();
            else client->fetchFriends(false, [client = client, userId, send, finish, echo](auto result) {
                if (result && !client->contacts().resolveUid(userId).empty()) { send(); return; }
                client->fetchStranger(userId, [send, finish, echo](auto stranger) {
                    if (!stranger) { finish(errResp(10003, stranger.error(), echo)); return; }
                    send();
                });
            });
            return;
        }

        if (action == "send_group_forward_msg" || action == "send_private_forward_msg") {
            if (!params.contains("messages") || !params.at("messages").is_array()) {
                finish(errResp(10002, "Missing messages array", echo));
                return;
            }
            nlohmann::json nodes = nlohmann::json::array();
            for (const auto& item : params.at("messages")) {
                if (item.is_object() && item.contains("data") && item.at("data").is_object()) {
                    nodes.push_back(item.at("data"));
                } else {
                    nodes.push_back(item);
                }
            }
            protocol::MessageSegment seg;
            seg.kind = protocol::SegmentKind::Forward;
            seg.appPayload = nodes.dump();
            const bool isGroup = action == "send_group_forward_msg" || getJsonU64(params, "group_id") != 0;
            auto done = [finish = std::move(finish), echo](auto res) {
                if (!res.has_value()) { finish(errResp(10003, res.error(), echo)); return; }
                finish(okResp({{"message_id", res->messageId}}, echo));
            };
            if (isGroup) {
                const uint64_t groupId = getJsonU64(params, "group_id");
                if (groupId == 0) { finish(errResp(10002, "Missing 'group_id'", echo)); return; }
                client->sendGroupMessage(groupId, {std::move(seg)}, std::move(done));
            } else {
                const uint64_t userId = getJsonU64(params, "user_id");
                if (userId == 0) { finish(errResp(10002, "Missing 'user_id'", echo)); return; }
                client->sendPrivateMessage(userId, {std::move(seg)}, std::move(done));
            }
            return;
        }

        if (action == "get_forward_msg") {
            const std::string resId = params.contains("id") ? getJsonString(params, "id") : getJsonString(params, "message_id");
            if (resId.empty() || !client->session()) { finish(errResp(10002, "Missing forward id", echo)); return; }
            const uint64_t groupId = getJsonU64(params, "group_id");
            const uint64_t userId = getJsonU64(params, "user_id");
            const bool isGroup = groupId != 0;
            const std::string peerUid = isGroup ? std::string{} : client->contacts().resolveUid(userId);
            msf::SsoRequestOptions opts;
            opts.command = "trpc.group.long_msg_interface.MsgService.SsoRecvLongMsg";
            opts.payload = protocol::buildLongMsgRecvRequest(isGroup, peerUid, resId);
            opts.protocol = codec::ServiceProtocol::Protocol12;
            opts.encrypt = codec::EncryptType::D2Key;
            opts.signIfWhitelisted = true;
            client->session()->sendSsoRequest(
                std::move(opts),
                [finish = std::move(finish), echo, selfUin = client->session()->uin(), format = config.postFormat](auto resp) {
                    if (!resp.has_value() || resp->retcode != 0) {
                        finish(errResp(10003, resp.has_value() ? "forward fetch failed" : resp.error().message, echo));
                        return;
                    }
                    auto parsed = protocol::parseLongMsgRecvResponse(resp->payload, selfUin);
                    if (!parsed.has_value()) { finish(errResp(10003, parsed.error(), echo)); return; }
                    nlohmann::json messages = nlohmann::json::array();
                    for (const auto& msg : *parsed) {
                        messages.push_back({
                            {"user_id", msg.senderUin},
                            {"nickname", msg.senderName},
                            {"time", msg.timestamp},
                            {"content", buildMessagePayloadJson(nullptr, msg.segments, format)},
                        });
                    }
                    finish(okResp({{"messages", std::move(messages)}}, echo));
                });
            return;
        }

        if (action == "qzone_like" ||
            action == "get_qun_feeds" || action == "qzone_group_like" ||
            action == "set_qq_profile" || action == "set_qq_avatar" || action == "set_group_portrait") {
            finish(errResp(
                1404,
                action + " is not implemented: the request format has not been verified",
                echo));
            return;
        }

        finish(errResp(1404, "Unsupported OneBot 11 action: " + action, echo));
    }

    void handleWsTextFrame(
        const trantor::TcpConnectionPtr& conn,
        WsRole role,
        std::string_view payload,
        bool maskOutgoing) {
        if (role == WsRole::EventOnly) {
            return;
        }
        auto parsed = nlohmann::json::parse(payload, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) {
            sendWsText(conn, errResp(1400, "Invalid JSON payload").dump(), maskOutgoing);
            return;
        }

        std::optional<nlohmann::json> echo;
        if (parsed.contains("echo")) {
            echo = parsed.at("echo");
        }
        if (!parsed.contains("action") || !parsed.at("action").is_string()) {
            sendWsText(conn, errResp(1400, "Missing 'action'", echo).dump(), maskOutgoing);
            return;
        }
        const std::string action = parsed.at("action").get<std::string>();
        const nlohmann::json params =
            (parsed.contains("params") && parsed.at("params").is_object())
                ? parsed.at("params")
                : nlohmann::json::object();

        std::weak_ptr<trantor::TcpConnection> weakConn = conn;
        invokeAction(
            action,
            params,
            [weakConn, maskOutgoing](nlohmann::json resp) {
                if (auto locked = weakConn.lock(); locked && locked->connected()) {
                    sendWsText(locked, resp.dump(), maskOutgoing);
                }
            },
            echo);
    }

    void processWsBuffer(
        const trantor::TcpConnectionPtr& conn,
        std::string& buf,
        WsRole role,
        bool& hasPartial,
        uint8_t& partialOpcode,
        std::vector<uint8_t>& fragBuf,
        bool maskOutgoing) {
        while (buf.size() >= 2) {
            const uint8_t b0 = static_cast<uint8_t>(buf[0]);
            const uint8_t b1 = static_cast<uint8_t>(buf[1]);
            const bool fin = (b0 & 0x80U) != 0;
            const uint8_t opcode = b0 & 0x0FU;
            const bool masked = (b1 & 0x80U) != 0;
            uint64_t payloadLen = b1 & 0x7FU;

            size_t headerSize = 2;
            if (payloadLen == 126) {
                if (buf.size() < 4) return;
                payloadLen = (static_cast<uint64_t>(static_cast<uint8_t>(buf[2])) << 8) |
                             static_cast<uint8_t>(buf[3]);
                headerSize = 4;
            } else if (payloadLen == 127) {
                if (buf.size() < 10) return;
                payloadLen = 0;
                for (size_t i = 0; i < 8; ++i) {
                    payloadLen = (payloadLen << 8) | static_cast<uint8_t>(buf[2 + i]);
                }
                headerSize = 10;
            }

            if (payloadLen > kMaxWsFrameBytes) {
                sendWsClose(conn, maskOutgoing);
                conn->shutdown();
                buf.clear();
                return;
            }

            if (masked) {
                headerSize += 4;
            }
            if (buf.size() < headerSize + payloadLen) {
                return;
            }

            std::array<uint8_t, 4> maskKey{};
            if (masked) {
                for (size_t i = 0; i < 4; ++i) {
                    maskKey[i] = static_cast<uint8_t>(buf[headerSize - 4 + i]);
                }
            }

            std::vector<uint8_t> framePayload(static_cast<size_t>(payloadLen));
            for (size_t i = 0; i < payloadLen; ++i) {
                const uint8_t raw = static_cast<uint8_t>(buf[headerSize + i]);
                framePayload[i] = masked ? static_cast<uint8_t>(raw ^ maskKey[i & 3U]) : raw;
            }
            buf.erase(0, headerSize + static_cast<size_t>(payloadLen));

            if (opcode == 0x08U) {
                sendWsClose(conn, maskOutgoing);
                conn->shutdown();
                return;
            }
            if (opcode == 0x09U) {
                sendWsPong(conn, framePayload, maskOutgoing);
                continue;
            }
            if (opcode == 0x0AU) {
                continue;
            }

            if (opcode == 0x01U || opcode == 0x02U) {
                if (fin) {
                    if (opcode == 0x01U) {
                        handleWsTextFrame(
                            conn,
                            role,
                            std::string_view(
                                reinterpret_cast<const char*>(framePayload.data()),
                                framePayload.size()),
                            maskOutgoing);
                    }
                } else {
                    hasPartial = true;
                    partialOpcode = opcode;
                    fragBuf = std::move(framePayload);
                }
            } else if (opcode == 0x00U && hasPartial) {
                if (fragBuf.size() + framePayload.size() > kMaxWsFrameBytes) {
                    sendWsClose(conn, maskOutgoing);
                    conn->shutdown();
                    return;
                }
                fragBuf.insert(fragBuf.end(), framePayload.begin(), framePayload.end());
                if (fin) {
                    auto complete = std::move(fragBuf);
                    fragBuf.clear();
                    hasPartial = false;
                    if (partialOpcode == 0x01U) {
                        handleWsTextFrame(
                            conn,
                            role,
                            std::string_view(
                                reinterpret_cast<const char*>(complete.data()),
                                complete.size()),
                            maskOutgoing);
                    }
                }
            }
        }
    }

    void handleIncomingData(
        const trantor::TcpConnectionPtr& conn,
        trantor::MsgBuffer* msgBuf,
        bool allowHttp,
        bool allowWs) {
        auto ctx = conn->getContext<ConnSession>();
        if (!ctx) {
            ctx = std::make_shared<ConnSession>();
            ctx->allowHttp = allowHttp;
            ctx->allowWs = allowWs;
            conn->setContext(ctx);
        }

        ctx->buffer.append(msgBuf->peek(), msgBuf->readableBytes());
        msgBuf->retrieveAll();

        if (ctx->mode == ConnSession::Mode::WebSocket) {
            processWsBuffer(
                conn,
                ctx->buffer,
                ctx->role,
                ctx->hasPartialFragment,
                ctx->partialOpcode,
                ctx->fragmentPayload,
                false);
            return;
        }

        while (ctx->mode == ConnSession::Mode::Http) {
            bool malformed = false;
            auto reqOpt = tryConsumeHttpRequest(ctx->buffer, malformed);
            if (malformed) {
                sendHttpResponse(conn, 400, "Bad Request", "application/json", errResp(1400, "Malformed HTTP request").dump(), true);
                return;
            }
            if (!reqOpt.has_value()) {
                return;
            }

            const HttpRequest& req = *reqOpt;
            int authFailCode = 401;
            if (!checkAuth(req, authFailCode)) {
                sendHttpResponse(
                    conn,
                    authFailCode,
                    authFailCode == 401 ? "Unauthorized" : "Forbidden",
                    "application/json",
                    errResp(authFailCode == 401 ? 1401 : 1403, "Invalid or missing access_token").dump(),
                    true);
                return;
            }

            const auto upgradeIt = req.headers.find("upgrade");
            const bool isWsUpgrade =
                upgradeIt != req.headers.end() && toLowerAscii(upgradeIt->second) == "websocket";
            if (isWsUpgrade) {
                if (!ctx->allowWs) {
                    sendHttpResponse(conn, 404, "Not Found", "application/json", errResp(1404, "WebSocket disabled on this port").dump(), true);
                    return;
                }
                auto keyIt = req.headers.find("sec-websocket-key");
                if (keyIt == req.headers.end() || keyIt->second.empty()) {
                    sendHttpResponse(conn, 400, "Bad Request", "application/json", errResp(1400, "Missing Sec-WebSocket-Key").dump(), true);
                    return;
                }

                WsRole role = WsRole::Universal;
                if (req.path == "/event" || req.path == "/event/") {
                    role = WsRole::EventOnly;
                } else if (req.path == "/api" || req.path == "/api/") {
                    role = WsRole::ApiOnly;
                } else if (req.path != "/" && req.path != "/universal" && req.path != "/universal/") {
                    sendHttpResponse(conn, 404, "Not Found", "application/json", errResp(1404, "Unknown WebSocket endpoint").dump(), true);
                    return;
                }

                const std::string accept = computeWsAcceptKey(keyIt->second);
                const std::string handshake =
                    "HTTP/1.1 101 Switching Protocols\r\n"
                    "Upgrade: websocket\r\n"
                    "Connection: Upgrade\r\n"
                    "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
                conn->send(handshake);

                ctx->mode = ConnSession::Mode::WebSocket;
                ctx->role = role;
                {
                    std::lock_guard lock(wsMutex);
                    wsClients[conn] = role;
                }
                if (role == WsRole::Universal || role == WsRole::EventOnly) {
                    sendWsText(conn, makeMetaEvent("lifecycle", "connect").dump(), false);
                }
                if (!ctx->buffer.empty()) {
                    processWsBuffer(
                        conn,
                        ctx->buffer,
                        ctx->role,
                        ctx->hasPartialFragment,
                        ctx->partialOpcode,
                        ctx->fragmentPayload,
                        false);
                }
                return;
            }

            if (!ctx->allowHttp) {
                sendHttpResponse(conn, 404, "Not Found", "application/json", errResp(1404, "HTTP disabled on this port").dump(), true);
                return;
            }

            std::string action = req.path;
            while (!action.empty() && action.front() == '/') {
                action.erase(action.begin());
            }
            while (!action.empty() && action.back() == '/') {
                action.pop_back();
            }
            if (action.empty()) {
                sendHttpResponse(conn, 404, "Not Found", "application/json", errResp(1404, "Action path required").dump(), true);
                return;
            }
            if (config.managementOnly) {
                const bool isRead = action == "management/capabilities" || action == "management/status" ||
                    action == "management/config" || action == "management/suki" || action == "management/qr" || action == "management/logs";
                if ((isRead && req.method != "get") || (!isRead && req.method != "post")) {
                    sendHttpResponse(conn, 405, "Method Not Allowed", "application/json",
                                     errResp(1405, "Method not allowed").dump(), true);
                    return;
                }
            }

            nlohmann::json params = queryMapToParams(req.query);
            if (req.method == "post" && !req.body.empty()) {
                const auto ctIt = req.headers.find("content-type");
                const std::string ct = (ctIt != req.headers.end()) ? toLowerAscii(ctIt->second) : "";
                if (ct.find("application/x-www-form-urlencoded") != std::string::npos) {
                    auto form = parseFormOrQuery(req.body);
                    for (const auto& [k, v] : form) {
                        params[k] = v;
                    }
                } else {
                    auto bodyJson = nlohmann::json::parse(req.body, nullptr, false);
                    if (bodyJson.is_discarded() || !bodyJson.is_object()) {
                        sendHttpResponse(conn, 400, "Bad Request", "application/json", errResp(1400, "Invalid JSON request body").dump(), true);
                        return;
                    }
                    for (auto it = bodyJson.begin(); it != bodyJson.end(); ++it) {
                        params[it.key()] = it.value();
                    }
                }
            } else if (req.method != "get" && req.method != "post") {
                sendHttpResponse(conn, 405, "Method Not Allowed", "application/json", errResp(1405, "Method not allowed").dump(), true);
                return;
            }

            bool closeAfter = true;
            if (auto connIt = req.headers.find("connection"); connIt != req.headers.end()) {
                if (toLowerAscii(connIt->second) == "keep-alive") {
                    closeAfter = false;
                }
            }

            std::weak_ptr<trantor::TcpConnection> weakConn = conn;
            invokeAction(
                action,
                params,
                [weakConn, closeAfter](nlohmann::json resp) {
                    if (auto locked = weakConn.lock(); locked && locked->connected()) {
                        sendHttpResponse(
                            locked,
                            200,
                            "OK",
                            "application/json; charset=utf-8",
                            resp.dump(),
                            closeAfter);
                    }
                });
            if (closeAfter) {
                return;
            }
        }
    }

    void scheduleReverseRetry(const std::shared_ptr<ReverseWsLink>& link) {
        if (link->stopped || !running.load() || link->retryScheduled) return;
        link->retryScheduled = true;
        const double delay = static_cast<double>(std::max<uint32_t>(config.reverseWsReconnectMs, 200)) / 1000.0;
        std::weak_ptr<Impl> weakThis = weakFromThis();
        loop->runAfter(delay, [weakThis, link]() {
            link->retryScheduled = false;
            if (auto self = weakThis.lock()) self->startReverseWs(link);
        });
    }

    void startReverseWs(const std::shared_ptr<ReverseWsLink>& link) {
        if (link->stopped || !running.load()) {
            return;
        }
        // A reverse WebSocket is registered by the peer using X-Self-ID.
        // Wait for the session identity so API replies can be routed to it.
        if (selfId() == 0) {
            std::weak_ptr<Impl> weakThis = weakFromThis();
            loop->runAfter(1.0, [weakThis, link]() {
                if (auto self = weakThis.lock()) {
                    self->startReverseWs(link);
                }
            });
            return;
        }
        link->upgraded = false;
        link->buf.clear();
        const bool ipv6 = link->url.host.find(':') != std::string::npos;
        const trantor::InetAddress numeric(link->url.host, link->url.port, ipv6);
        if (!numeric.isUnspecified()) {
            connectReverseWs(link, numeric);
            return;
        }
        link->resolver = trantor::Resolver::newResolver(loop, 10);
        if (!link->resolver) { scheduleReverseRetry(link); return; }
        std::weak_ptr<Impl> weakThis = weakFromThis();
        std::weak_ptr<ReverseWsLink> weakLink = link;
        link->resolver->resolve(link->url.host, trantor::Resolver::ResolverResultsCallback(
            [weakThis, weakLink](const std::vector<trantor::InetAddress>& addresses) {
                auto self = weakThis.lock();
                auto current = weakLink.lock();
                if (!self || !current || current->stopped || !self->running.load()) return;
                // c-ares 1.34 asserts if ares_destroy runs inside its own callback.
                auto resolver = std::move(current->resolver);
                if (resolver) {
                    self->loop->queueInLoop([resolver]() {});
                }
                const trantor::InetAddress* selected = nullptr;
                for (const auto& address : addresses) {
                    if (!address.isUnspecified()) {
                        if (!selected || !address.isIpV6()) selected = &address;
                        if (!address.isIpV6()) break;
                    }
                }
                if (selected) {
                    self->connectReverseWs(current, trantor::InetAddress(
                        selected->toIp(), current->url.port, selected->isIpV6()));
                    return;
                }
                self->scheduleReverseRetry(current);
            }));
    }

    void connectReverseWs(const std::shared_ptr<ReverseWsLink>& link, const trantor::InetAddress& address) {
        if (link->stopped || !running.load()) return;
        link->client = std::make_shared<trantor::TcpClient>(
            loop, address, "OB11ReverseWS");
        if (link->url.scheme == "wss") link->client->enableSSL(trantor::TLSPolicy::defaultClientPolicy(link->url.host));

        std::weak_ptr<Impl> weakThis = weakFromThis();
        link->client->setConnectionCallback(
            [weakThis, link](const trantor::TcpConnectionPtr& conn) {
                auto self = weakThis.lock();
                if (!self || link->stopped || !self->running.load()) {
                    return;
                }
                if (conn->connected()) {
                    link->conn = conn;
                    std::array<uint8_t, 16> rawKey{};
                    if (RAND_bytes(rawKey.data(), static_cast<int>(rawKey.size())) != 1) {
                        rawKey.fill(0x55);
                    }
                    const auto key = base64Encode(rawKey);
                    link->expectedAccept = computeWsAcceptKey(key);
                    std::string req =
                        "GET " + link->url.path + " HTTP/1.1\r\n"
                        "Host: " + (link->url.host.find(':') == std::string::npos ? link->url.host : "[" + link->url.host + "]") + ":" + std::to_string(link->url.port) + "\r\n"
                        "Upgrade: websocket\r\n"
                        "Connection: Upgrade\r\n"
                        "Sec-WebSocket-Key: " + key + "\r\n"
                        "Sec-WebSocket-Version: 13\r\n"
                        "X-Self-ID: " + std::to_string(self->selfId()) + "\r\n"
                        "X-Client-Role: Universal\r\n";
                    if (!self->config.accessToken.empty()) {
                        req += "Authorization: Bearer " + self->config.accessToken + "\r\n";
                    }
                    req += "\r\n";
                    conn->send(req);
                } else {
                    link->upgraded = false;
                    link->conn.reset();
                    self->scheduleReverseRetry(link);
                }
            });

        link->client->setConnectionErrorCallback([weakThis, link]() {
            if (auto self = weakThis.lock()) self->scheduleReverseRetry(link);
        });

        link->client->setMessageCallback(
            [weakThis, link](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
                auto self = weakThis.lock();
                if (!self || link->stopped || !self->running.load()) {
                    buf->retrieveAll();
                    return;
                }
                link->buf.append(buf->peek(), buf->readableBytes());
                buf->retrieveAll();
                if (!link->upgraded) {
                    const size_t hdrEnd = link->buf.find("\r\n\r\n");
                    if (hdrEnd == std::string::npos) {
                        if (link->buf.size() > 65536) conn->shutdown();
                        return;
                    }
                    if (hdrEnd > 65536) { conn->shutdown(); return; }
                    const std::string hdr = link->buf.substr(0, hdrEnd);
                    link->buf.erase(0, hdrEnd + 4);
                    std::istringstream lines(hdr);
                    std::string line;
                    std::getline(lines, line);
                    const bool switching = line.find(" 101 ") != std::string::npos;
                    std::string accept;
                    while (std::getline(lines, line)) {
                        const auto colon = line.find(':');
                        if (colon != std::string::npos && toLowerAscii(trimAscii(line.substr(0, colon))) == "sec-websocket-accept")
                            accept = trimAscii(line.substr(colon + 1));
                    }
                    if (!switching || accept != link->expectedAccept) {
                        conn->shutdown();
                        return;
                    }
                    link->upgraded = true;
                    sendWsText(conn, self->makeMetaEvent("lifecycle", "connect").dump(), true);
                }
                bool dummyPartial = false;
                uint8_t dummyOpcode = 0;
                std::vector<uint8_t> dummyFrag;
                self->processWsBuffer(
                    conn, link->buf, WsRole::Universal, dummyPartial, dummyOpcode, dummyFrag, true);
            });

        link->client->connect();
    }
};

OneBot11Server::OneBot11Server(
    trantor::EventLoop* loop,
    std::shared_ptr<runtime::BotClient> client,
    OneBot11Config config)
    : impl_(std::make_shared<Impl>(loop, std::move(client), std::move(config))) {
    impl_->selfWeak_ = impl_;
}

OneBot11Server::~OneBot11Server() {
    stop();
}

void OneBot11Server::start() {
    if (!impl_->loop || impl_->running.exchange(true)) {
        return;
    }

    impl_->hookBotClient();

    const bool useSharedServer =
        (impl_->config.enableHttp && impl_->config.enableWs &&
         (impl_->config.sharePort ||
          (impl_->config.httpPort != 0 && impl_->config.httpPort == impl_->config.wsPort)));

    if (impl_->config.enableHttp || (impl_->config.enableWs && useSharedServer)) {
        const bool allowWsOnPrimary = useSharedServer;
        impl_->primaryServer = std::make_unique<trantor::TcpServer>(
            impl_->loop,
            trantor::InetAddress(impl_->config.host, impl_->config.httpPort, impl_->config.host.find(':') != std::string::npos),
            "OneBot11HTTP",
            true,
            false);
        impl_->primaryServer->setConnectionCallback(
            [impl = impl_](const trantor::TcpConnectionPtr& conn) {
                if (!conn->connected()) {
                    std::lock_guard lock(impl->wsMutex);
                    impl->wsClients.erase(conn);
                }
            });
        impl_->primaryServer->setRecvMessageCallback(
            [impl = impl_, allowWsOnPrimary](
                const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
                impl->handleIncomingData(conn, buf, impl->config.enableHttp, allowWsOnPrimary);
            });
        impl_->primaryServer->start();
        const uint16_t port = impl_->primaryServer->address().toPort();
        impl_->boundHttpPort.store(port);
        if (useSharedServer) {
            impl_->boundWsPort.store(port);
        }
    }

    if (impl_->config.enableWs && !useSharedServer) {
        impl_->secondaryWsServer = std::make_unique<trantor::TcpServer>(
            impl_->loop,
            trantor::InetAddress(impl_->config.host, impl_->config.wsPort, impl_->config.host.find(':') != std::string::npos),
            "OneBot11WS",
            true,
            false);
        impl_->secondaryWsServer->setConnectionCallback(
            [impl = impl_](const trantor::TcpConnectionPtr& conn) {
                if (!conn->connected()) {
                    std::lock_guard lock(impl->wsMutex);
                    impl->wsClients.erase(conn);
                }
            });
        impl_->secondaryWsServer->setRecvMessageCallback(
            [impl = impl_](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
                impl->handleIncomingData(conn, buf, false, true);
            });
        impl_->secondaryWsServer->start();
        impl_->boundWsPort.store(impl_->secondaryWsServer->address().toPort());
    }

    if (impl_->config.enableHeartbeats && impl_->config.heartbeatIntervalMs > 0) {
        const double intervalSec = static_cast<double>(impl_->config.heartbeatIntervalMs) / 1000.0;
        std::weak_ptr<Impl> weakImpl = impl_;
        impl_->heartbeatTimer = impl_->loop->runEvery(intervalSec, [weakImpl]() {
            if (auto locked = weakImpl.lock(); locked && locked->running.load()) {
                locked->broadcastEvent(locked->makeMetaEvent("heartbeat"));
            }
        });
    }

    for (const auto& urlStr : impl_->config.reverseWsUrls) {
        auto parsed = parseSimpleUrl(urlStr);
        if (!parsed.has_value() || (parsed->scheme != "ws" && parsed->scheme != "wss")) {
            continue;
        }
        auto link = std::make_shared<Impl::ReverseWsLink>();
        link->url = std::move(*parsed);
        {
            std::lock_guard lock(impl_->wsMutex);
            impl_->reverseLinks.push_back(link);
        }
        impl_->startReverseWs(link);
    }
}

void OneBot11Server::stop() {
    if (!impl_ || !impl_->running.exchange(false)) {
        return;
    }

    if (impl_->client && impl_->listenerId != 0) {
        impl_->client->removeListener(impl_->listenerId);
        impl_->listenerId = 0;
    }

    if (impl_->loop && impl_->heartbeatTimer != 0) {
        impl_->loop->invalidateTimer(impl_->heartbeatTimer);
        impl_->heartbeatTimer = 0;
    }

    std::vector<trantor::TcpConnectionPtr> wsToClose;
    std::vector<std::shared_ptr<Impl::ReverseWsLink>> reverseToStop;
    {
        std::lock_guard lock(impl_->wsMutex);
        wsToClose.reserve(impl_->wsClients.size());
        for (const auto& [conn, role] : impl_->wsClients) {
            (void)role;
            wsToClose.push_back(conn);
        }
        impl_->wsClients.clear();
        reverseToStop = std::move(impl_->reverseLinks);
        impl_->reverseLinks.clear();
    }
    for (const auto& conn : wsToClose) {
        if (conn && conn->connected()) {
            conn->forceClose();
        }
    }
    for (const auto& rlink : reverseToStop) {
        rlink->stopped = true;
        rlink->resolver.reset();
        if (rlink->client) {
            rlink->client->disconnect();
            rlink->client.reset();
        }
        rlink->conn.reset();
    }

    if (impl_->primaryServer) {
        impl_->primaryServer->stop();
        impl_->primaryServer.reset();
    }
    if (impl_->secondaryWsServer) {
        impl_->secondaryWsServer->stop();
        impl_->secondaryWsServer.reset();
    }
    impl_->boundHttpPort.store(0);
    impl_->boundWsPort.store(0);
}

bool OneBot11Server::isRunning() const noexcept {
    return impl_ && impl_->running.load();
}

uint16_t OneBot11Server::httpPort() const noexcept {
    return impl_ ? impl_->boundHttpPort.load() : 0;
}

uint16_t OneBot11Server::wsPort() const noexcept {
    return impl_ ? impl_->boundWsPort.load() : 0;
}

size_t OneBot11Server::forwardWsClientCount() const noexcept {
    if (!impl_) {
        return 0;
    }
    std::lock_guard lock(impl_->wsMutex);
    return impl_->wsClients.size();
}

void OneBot11Server::invokeAction(
    const std::string& action,
    const nlohmann::json& params,
    std::function<void(nlohmann::json response)> callback) {
    impl_->invokeAction(action, params, std::move(callback));
}

}  // namespace deepsuki::qqnt::onebot11
