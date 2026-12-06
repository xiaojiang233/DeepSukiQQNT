#include "deepsuki/qqnt/sign/qsign_client.hpp"

#include <trantor/net/EventLoop.h>
#include <trantor/net/InetAddress.h>
#include <trantor/net/Resolver.h>
#include <trantor/net/TcpClient.h>
#include <trantor/net/TcpConnection.h>
#include <trantor/utils/MsgBuffer.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <future>
#include <optional>

namespace deepsuki::qqnt::sign {
namespace {

constexpr std::size_t kMaxResponseSize = 4 * 1024 * 1024;
constexpr std::size_t kMaxPendingRequests = 64;

struct Endpoint {
    std::string host;
    std::uint16_t port{80};
    std::string path{"/"};
};

std::optional<Endpoint> parseUrl(const std::string& url) {
    constexpr std::string_view kScheme = "http://";
    if (url.rfind(kScheme, 0) != 0) {
        return std::nullopt;
    }
    std::string rest = url.substr(kScheme.size());
    const auto slash = rest.find('/');
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    std::string path = slash == std::string::npos ? "/" : rest.substr(slash);
    std::uint16_t port = 80;
    std::string host = authority;
    const auto colon = authority.rfind(':');
    if (colon != std::string::npos) {
        host = authority.substr(0, colon);
        try {
            std::size_t consumed = 0;
            const std::string portText = authority.substr(colon + 1);
            const auto parsed = std::stoul(portText, &consumed);
            if (consumed != portText.size() || parsed == 0 || parsed > 65535) {
                return std::nullopt;
            }
            port = static_cast<std::uint16_t>(parsed);
        } catch (...) {
            return std::nullopt;
        }
    }
    if (host.empty() || host.find_first_of("\r\n \t") != std::string::npos ||
        path.find_first_of("\r\n") != std::string::npos) {
        return std::nullopt;
    }
    return Endpoint{std::move(host), port, std::move(path)};
}

std::string toHex(std::span<const std::uint8_t> data) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(data.size() * 2);
    for (const std::uint8_t b : data) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

int hexNibble(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::vector<std::uint8_t> unhex(std::string_view hex) {
    if (hex.size() % 2 != 0) {
        return {};
    }
    std::vector<std::uint8_t> out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = hexNibble(hex[i]);
        const int lo = hexNibble(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            return {};
        }
        out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    }
    return out;
}

std::string lowerCopy(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::optional<std::string> deriveChannelUrl(const std::string& signUrl, std::string_view suffix) {
    const auto endpoint = parseUrl(signUrl);
    if (!endpoint) {
        return std::nullopt;
    }
    std::string path = endpoint->path;
    const auto qPos = path.find('?');
    if (qPos != std::string::npos) {
        path.erase(qPos);
    }
    if (path.size() >= 5 && path.compare(path.size() - 5, 5, "/sign") == 0) {
        path.erase(path.size() - 4);
    } else if (path.empty() || path.back() != '/') {
        path.push_back('/');
    }
    path += "channel/";
    path.append(suffix);
    return "http://" + endpoint->host + ":" + std::to_string(endpoint->port) + path;
}

struct HttpJsonResponse {
    int statusCode{0};
    nlohmann::json json;
};

using HttpJsonCallback = std::function<void(std::expected<HttpJsonResponse, std::string>)>;

struct State {
    SignRequestId id{0};
    trantor::EventLoop* loop{nullptr};
    std::string buffer;
    HttpJsonCallback callback;
    bool done{false};
    bool haveHeaders{false};
    int statusCode{0};
    std::size_t bodyOffset{0};
    std::size_t contentLength{0};
    bool haveContentLength{false};
    bool hasTimer{false};
    trantor::TimerId timerId{0};
    std::function<void()> onDone;
};

void finish(State& state, std::expected<HttpJsonResponse, std::string> result) {
    if (state.done) {
        return;
    }
    state.done = true;
    if (state.hasTimer && state.loop) {
        state.loop->invalidateTimer(state.timerId);
        state.hasTimer = false;
    }
    auto onDone = std::move(state.onDone);
    if (onDone) onDone();
    auto callback = std::move(state.callback);
    if (callback) callback(std::move(result));
}

int parseHttpStatusCode(std::string_view statusLine) {
    if (!statusLine.starts_with("HTTP/")) {
        return 0;
    }
    const auto sp = statusLine.find(' ');
    if (sp == std::string_view::npos) {
        return 0;
    }
    int code = 0;
    size_t i = sp + 1;
    while (i < statusLine.size() && statusLine[i] == ' ') ++i;
    size_t digits = 0;
    while (i < statusLine.size() && statusLine[i] >= '0' && statusLine[i] <= '9' && digits < 3) {
        code = code * 10 + (statusLine[i] - '0');
        ++i;
        ++digits;
    }
    if (digits != 3) {
        return 0;
    }
    if (i < statusLine.size() && statusLine[i] != ' ' && statusLine[i] != '\r') {
        return 0;
    }
    return code;
}

std::vector<SecurityChannelRequest> parseChannelRequestsArray(const nlohmann::json& arr) {
    std::vector<SecurityChannelRequest> out;
    if (!arr.is_array()) {
        return out;
    }
    for (const auto& item : arr) {
        if (!item.is_object()) continue;
        if (!item.contains("id") || !item.contains("cmd") || !item["cmd"].is_string()) continue;
        std::uint64_t id = 0;
        if (item["id"].is_number_unsigned()) {
            id = item["id"].get<std::uint64_t>();
        } else if (item["id"].is_number_integer() && item["id"].get<std::int64_t>() > 0) {
            id = static_cast<std::uint64_t>(item["id"].get<std::int64_t>());
        } else {
            continue;
        }
        SecurityChannelRequest req;
        req.id = id;
        req.command = item["cmd"].get<std::string>();
        if (item.contains("data") && item["data"].is_string()) {
            req.payload = unhex(item["data"].get<std::string>());
        }
        if (!req.command.empty()) {
            out.push_back(std::move(req));
        }
    }
    return out;
}

std::expected<QSignResult, std::string> parseSignResponse(const HttpJsonResponse& http) {
    if (http.statusCode != 200) {
        return std::unexpected("qsign: HTTP request rejected");
    }
    if (!http.json.is_object()) {
        return std::unexpected("qsign: invalid JSON response");
    }
    const nlohmann::json* value = &http.json;
    if (http.json.contains("value") && http.json["value"].is_object()) {
        value = &http.json["value"];
    }
    auto readHex = [&](const char* key) -> std::vector<std::uint8_t> {
        if (!value->contains(key) || !(*value)[key].is_string()) {
            return {};
        }
        return unhex((*value)[key].get<std::string>());
    };
    QSignResult result;
    result.sign = readHex("sign");
    result.token = readHex("token");
    result.extra = readHex("extra");
    if (http.json.contains("channel_requests")) {
        result.channelRequests = parseChannelRequestsArray(http.json["channel_requests"]);
    }
    if (result.sign.empty() && result.token.empty() && result.extra.empty()) {
        return std::unexpected("qsign: empty sign payload");
    }
    return result;
}

std::expected<SecurityChannelBatch, std::string> parseChannelResponse(const HttpJsonResponse& http) {
    if (http.statusCode == 404 || http.statusCode == 405) {
        return SecurityChannelBatch{false, {}};
    }
    if (http.statusCode != 200) {
        return std::unexpected("qsign: channel HTTP " + std::to_string(http.statusCode));
    }
    if (!http.json.is_object()) {
        return std::unexpected("qsign: invalid channel JSON response");
    }
    SecurityChannelBatch batch;
    batch.supported = true;
    if (http.json.contains("requests")) {
        batch.requests = parseChannelRequestsArray(http.json["requests"]);
    }
    return batch;
}

void finishFromHttpBody(State& state, std::string_view body) {
    if (state.statusCode != 200) {
        finish(state, HttpJsonResponse{state.statusCode, {}});
        return;
    }
    const auto parsed = nlohmann::json::parse(body, nullptr, false);
    if (parsed.is_discarded() || !parsed.is_object()) {
        finish(state, std::unexpected("qsign: invalid JSON response"));
        return;
    }
    finish(state, HttpJsonResponse{state.statusCode, parsed});
}

bool tryFinishFromBuffer(State& state, bool closing) {
    if (!state.haveHeaders) {
        const auto headerEnd = state.buffer.find("\r\n\r\n");
        if (headerEnd == std::string::npos) {
            if (closing) {
                finish(state, std::unexpected("qsign: incomplete HTTP response"));
                return true;
            }
            return false;
        }
        state.haveHeaders = true;
        state.bodyOffset = headerEnd + 4;

        const auto statusLine = state.buffer.substr(0, state.buffer.find("\r\n"));
        state.statusCode = parseHttpStatusCode(statusLine);
        if (state.statusCode == 0) {
            finish(state, std::unexpected("qsign: invalid HTTP status"));
            return true;
        }
        if (state.statusCode != 200) {
            finish(state, HttpJsonResponse{state.statusCode, {}});
            return true;
        }
        const auto headers = lowerCopy(state.buffer.substr(0, headerEnd));
        const auto clPos = headers.find("content-length:");
        if (clPos != std::string::npos) {
            const auto valueStart = clPos + std::string_view("content-length:").size();
            try {
                state.contentLength = static_cast<std::size_t>(
                    std::stoul(state.buffer.substr(valueStart)));
                if (state.contentLength > kMaxResponseSize) {
                    finish(state, std::unexpected("qsign: response too large"));
                    return true;
                }
                state.haveContentLength = true;
            } catch (...) {
                finish(state, std::unexpected("qsign: bad Content-Length"));
                return true;
            }
        }
    }

    const std::size_t bodySize = state.buffer.size() - state.bodyOffset;
    if (state.haveContentLength && bodySize >= state.contentLength) {
        finishFromHttpBody(
            state, std::string_view(state.buffer).substr(state.bodyOffset, state.contentLength));
        return true;
    }
    if (!state.haveContentLength && closing) {
        finishFromHttpBody(state, std::string_view(state.buffer).substr(state.bodyOffset));
        return true;
    }
    if (closing) {
        finish(state, std::unexpected("qsign: incomplete HTTP response"));
        return true;
    }
    return false;
}

} // namespace

struct QSignClient::Impl : std::enable_shared_from_this<QSignClient::Impl> {
    explicit Impl(trantor::EventLoop* loop, std::string apiKey) : loop(loop), apiKey(std::move(apiKey)) {}

    trantor::EventLoop* loop;
    std::string apiKey;
    std::atomic_size_t admitted{0};
    std::atomic<SignRequestId> nextId{1};
    struct Request {
        std::shared_ptr<trantor::TcpClient> client;
        std::shared_ptr<State> state;
        std::shared_ptr<trantor::Resolver> resolver;
    };
    std::vector<Request> clients;

    void abortRequest(Request& request, const std::string& reason) {
        if (request.state && !request.state->done) {
            if (request.client) {
                request.client->stop();
                request.client->disconnect();
            }
            request.resolver.reset();
            finish(*request.state, std::unexpected(reason));
        }
    }

    void cancelById(SignRequestId id) {
        for (auto& request : clients) {
            if (request.state && request.state->id == id) {
                abortRequest(request, "qsign: cancelled");
                break;
            }
        }
    }

    void cancelAll() {
        auto current = clients;
        for (auto& request : current) {
            abortRequest(request, "qsign: cancelled");
        }
    }

    void shutdown() {
        for (auto& request : clients) {
            if (request.state) {
                if (request.state->hasTimer && request.state->loop) {
                    request.state->loop->invalidateTimer(request.state->timerId);
                    request.state->hasTimer = false;
                }
                request.state->done = true;
                request.state->callback = {};
                request.state->onDone = {};
            }
            if (request.client) {
                request.client->stop();
                request.client->disconnect();
            }
            request.resolver.reset();
        }
        clients.clear();
    }

    void postJson(SignRequestId id, const std::string& url, const std::string& body,
                  std::chrono::milliseconds timeout, HttpJsonCallback callback) {
        const auto endpoint = parseUrl(url);
        if (!endpoint) {
            callback(std::unexpected("qsign: invalid sign URL"));
            return;
        }
        if (apiKey.size() > 512 || !std::all_of(apiKey.begin(), apiKey.end(), [](unsigned char c) { return c >= 0x21 && c <= 0x7e; })) {
            callback(std::unexpected("qsign: invalid API key"));
            return;
        }
        const std::string authorization = apiKey.empty() ? "" : "Authorization: Bearer " + apiKey + "\r\n";
        const std::string request =
            "POST " + endpoint->path + " HTTP/1.1\r\nHost: " + endpoint->host + ":" +
            std::to_string(endpoint->port) +
            "\r\nContent-Type: application/json\r\nAccept: application/json\r\n" + authorization +
            "Content-Length: " + std::to_string(body.size()) +
            "\r\nConnection: close\r\n\r\n" + body;

        auto state = std::make_shared<State>();
        state->id = id;
        state->loop = loop;
        state->callback = std::move(callback);
        const std::weak_ptr<Impl> weak = shared_from_this();
        state->onDone = [weak, loop = loop] {
            // Defer erasing TcpClient until its current callback has returned.
            loop->queueInLoop([weak] {
                if (auto impl = weak.lock()) {
                    std::erase_if(impl->clients,
                                  [](const Request& req) { return req.state->done; });
                }
            });
        };

        if (timeout.count() > 0) {
            const double seconds = static_cast<double>(timeout.count()) / 1000.0;
            state->hasTimer = true;
            state->timerId = loop->runAfter(seconds, [weak, id] {
                if (auto impl = weak.lock()) {
                    for (auto& entry : impl->clients) {
                        if (entry.state && entry.state->id == id && !entry.state->done) {
                            impl->abortRequest(entry, "qsign: timeout");
                            break;
                        }
                    }
                }
            });
        }

        clients.push_back({{}, state, {}});
        auto connect = [weak, state, request](const trantor::InetAddress& address) {
            auto impl = weak.lock();
            if (!impl || state->done) return;
            auto item = std::find_if(impl->clients.begin(), impl->clients.end(),
                                     [&](const Request& entry) { return entry.state == state; });
            if (item == impl->clients.end()) return;
            auto client = std::make_shared<trantor::TcpClient>(impl->loop, address, "qsign");
            client->setConnectionCallback(
                [request, state](const trantor::TcpConnectionPtr& conn) {
                    if (state->done) {
                        if (conn->connected()) conn->forceClose();
                        return;
                    }
                    if (conn->connected()) conn->send(request);
                    else tryFinishFromBuffer(*state, true);
                });
            client->setConnectionErrorCallback([state]() {
                finish(*state, std::unexpected("qsign: connection failed"));
            });
            client->setMessageCallback(
                [state](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
                    if (state->done) {
                        buf->retrieveAll();
                        return;
                    }
                    const std::size_t n = buf->readableBytes();
                    if (n > kMaxResponseSize || state->buffer.size() > kMaxResponseSize - n) {
                        buf->retrieve(n);
                        finish(*state, std::unexpected("qsign: response too large"));
                        conn->shutdown();
                        return;
                    }
                    state->buffer.append(buf->peek(), n);
                    buf->retrieve(n);
                    if (tryFinishFromBuffer(*state, false)) conn->shutdown();
                });
            item->client = client;
            client->connect();
        };
        const trantor::InetAddress numeric(endpoint->host, endpoint->port,
                                            endpoint->host.find(':') != std::string::npos);
        if (!numeric.isUnspecified()) {
            connect(numeric);
            return;
        }
        auto resolver = trantor::Resolver::newResolver(loop, 10);
        if (!resolver) {
            finish(*state, std::unexpected("qsign: DNS resolver unavailable"));
            return;
        }
        clients.back().resolver = resolver;
        resolver->resolve(endpoint->host, trantor::Resolver::ResolverResultsCallback(
            [weak, state, connect, port = endpoint->port](
                const std::vector<trantor::InetAddress>& addresses) {
                if (!weak.lock() || state->done) return;
                const trantor::InetAddress* selected = nullptr;
                for (const auto& address : addresses) {
                    if (!address.isUnspecified() && (!selected || !address.isIpV6())) {
                        selected = &address;
                        if (!address.isIpV6()) break;
                    }
                }
                if (!selected) {
                    finish(*state, std::unexpected("qsign: DNS resolution failed"));
                    return;
                }
                connect(trantor::InetAddress(selected->toIp(), port, selected->isIpV6()));
            }));
    }

    SignRequestId enqueuePost(std::string url, std::string body,
                              std::chrono::milliseconds timeout,
                              HttpJsonCallback callback) {
        std::size_t pending = admitted.load(std::memory_order_relaxed);
        do {
            if (pending >= kMaxPendingRequests) {
                loop->runInLoop([callback = std::move(callback)]() mutable {
                    if (callback) callback(std::unexpected("qsign: too many pending requests"));
                });
                return 0;
            }
        } while (!admitted.compare_exchange_weak(
            pending, pending + 1, std::memory_order_relaxed));

        const SignRequestId id = nextId.fetch_add(1, std::memory_order_relaxed);
        const std::weak_ptr<Impl> weak = shared_from_this();
        auto complete = [weak, callback = std::move(callback)](
                            std::expected<HttpJsonResponse, std::string> result) mutable {
            if (auto current = weak.lock()) {
                current->admitted.fetch_sub(1, std::memory_order_relaxed);
            }
            if (callback) callback(std::move(result));
        };
        auto self = shared_from_this();
        loop->runInLoop([self, id, url = std::move(url), body = std::move(body),
                         timeout, complete = std::move(complete)]() mutable {
            self->postJson(id, url, body, timeout, std::move(complete));
        });
        return id;
    }
};

QSignClient::QSignClient(trantor::EventLoop* loop) : QSignClient(loop, {}) {}

QSignClient::QSignClient(trantor::EventLoop* loop, std::string apiKey)
    : impl_(std::make_shared<Impl>(loop, std::move(apiKey))) {}

QSignClient::~QSignClient() {
    auto impl = std::move(impl_);
    if (impl->loop->isInLoopThread()) {
        impl->shutdown();
        return;
    }
    std::promise<void> finished;
    auto done = finished.get_future();
    impl->loop->runInLoop([impl, &finished] {
        impl->shutdown();
        // TcpClient shutdown can itself queue connector work. Drain that
        // turn before the owner is allowed to stop the event loop.
        impl->loop->queueInLoop([impl, &finished] { finished.set_value(); });
    });
    done.wait();
}

void QSignClient::sign(const std::string& url, const std::string& cmd, std::int32_t seq,
                       std::span<const std::uint8_t> src, QSignCallback callback) {
    (void)signWithTimeout(url, cmd, seq, src, std::chrono::milliseconds{0}, std::move(callback));
}

SignRequestId QSignClient::signWithTimeout(const std::string& url, const std::string& cmd,
                                           std::int32_t seq, std::span<const std::uint8_t> src,
                                           std::chrono::milliseconds timeout,
                                           QSignCallback callback, std::string uin,
                                           std::string machineId, std::string qimei) {
    if (src.size() > 2 * 1024 * 1024) {
        impl_->loop->runInLoop([callback = std::move(callback)]() mutable {
            if (callback) callback(std::unexpected("qsign: src too large"));
        });
        return 0;
    }
    nlohmann::json requestJson{
        {"cmd", cmd},
        {"seq", seq},
        {"src", toHex(src)},
    };
    if (!uin.empty()) requestJson["uin"] = uin;
    if (!machineId.empty()) requestJson["machine_id"] = machineId;
    if (!qimei.empty()) requestJson["qimei"] = qimei;
    return impl_->enqueuePost(
        url, requestJson.dump(), timeout,
        [callback = std::move(callback)](
            std::expected<HttpJsonResponse, std::string> resp) mutable {
            if (!callback) return;
            if (!resp) {
                callback(std::unexpected(resp.error()));
                return;
            }
            callback(parseSignResponse(*resp));
        });
}

SignRequestId QSignClient::updateChannelSession(
    const std::string& signUrl, const std::string& uin,
    const std::string& machineId, const std::string& qimei,
    std::chrono::milliseconds timeout, SecurityChannelCallback callback,
    std::chrono::milliseconds wait) {
    auto url = deriveChannelUrl(signUrl, "session");
    if (!url) {
        impl_->loop->runInLoop([callback = std::move(callback)]() mutable {
            if (callback) callback(std::unexpected("qsign: invalid sign URL"));
        });
        return 0;
    }
    nlohmann::json body{
        {"uin", uin.empty() ? "0" : uin},
        {"wait_ms", std::clamp<long long>(wait.count(), 0, 200)},
    };
    if (!machineId.empty()) body["machine_id"] = machineId;
    if (!qimei.empty()) body["qimei"] = qimei;
    return impl_->enqueuePost(
        std::move(*url), body.dump(), timeout,
        [callback = std::move(callback)](
            std::expected<HttpJsonResponse, std::string> resp) mutable {
            if (!callback) return;
            if (!resp) {
                callback(std::unexpected(resp.error()));
                return;
            }
            callback(parseChannelResponse(*resp));
        });
}

SignRequestId QSignClient::completeChannelRequest(
    const std::string& signUrl, const std::string& machineId,
    std::uint64_t requestId, bool ok, const std::string& cmdOrError,
    std::span<const std::uint8_t> responsePayload,
    std::chrono::milliseconds timeout, SecurityChannelCallback callback) {
    auto url = deriveChannelUrl(signUrl, "complete");
    if (!url) {
        impl_->loop->runInLoop([callback = std::move(callback)]() mutable {
            if (callback) callback(std::unexpected("qsign: invalid sign URL"));
        });
        return 0;
    }
    // Completing the share-key exchange can schedule a second channel request.
    const bool establishedShareKey =
        ok && cmdOrError == "trpc.o3.ecdh_access.EcdhAccess.SsoEstablishShareKey";
    nlohmann::json body{
        {"id", requestId},
        {"ok", ok},
        {"cmd", cmdOrError},
        {"data", toHex(responsePayload)},
        {"wait_ms", establishedShareKey ? 100 : 20},
    };
    if (!machineId.empty()) body["machine_id"] = machineId;
    return impl_->enqueuePost(
        std::move(*url), body.dump(), timeout,
        [callback = std::move(callback)](
            std::expected<HttpJsonResponse, std::string> resp) mutable {
            if (!callback) return;
            if (!resp) {
                callback(std::unexpected(resp.error()));
                return;
            }
            callback(parseChannelResponse(*resp));
        });
}

SignRequestId QSignClient::pollChannelRequests(
    const std::string& signUrl, const std::string& machineId,
    std::chrono::milliseconds wait, std::chrono::milliseconds timeout,
    SecurityChannelCallback callback) {
    auto url = deriveChannelUrl(signUrl, "poll");
    if (!url) {
        impl_->loop->runInLoop([callback = std::move(callback)]() mutable {
            if (callback) callback(std::unexpected("qsign: invalid sign URL"));
        });
        return 0;
    }
    nlohmann::json body{
        {"wait_ms", std::clamp<long long>(wait.count(), 0, 200)},
    };
    if (!machineId.empty()) body["machine_id"] = machineId;
    return impl_->enqueuePost(
        std::move(*url), body.dump(), timeout,
        [callback = std::move(callback)](
            std::expected<HttpJsonResponse, std::string> resp) mutable {
            if (!callback) return;
            if (!resp) {
                callback(std::unexpected(resp.error()));
                return;
            }
            callback(parseChannelResponse(*resp));
        });
}

void QSignClient::closeChannelSession(
    const std::string& signUrl, const std::string& machineId,
    std::chrono::milliseconds timeout) {
    auto url = deriveChannelUrl(signUrl, "close");
    if (!url) return;
    nlohmann::json body = nlohmann::json::object();
    if (!machineId.empty()) body["machine_id"] = machineId;
    (void)impl_->enqueuePost(std::move(*url), body.dump(), timeout, {});
}

void QSignClient::cancel(SignRequestId id) {
    if (id == 0) return;
    auto impl = impl_;
    impl->loop->runInLoop([impl, id] { impl->cancelById(id); });
}

void QSignClient::cancelAll() {
    auto impl = impl_;
    impl->loop->runInLoop([impl] { impl->cancelAll(); });
}

} // namespace deepsuki::qqnt::sign
