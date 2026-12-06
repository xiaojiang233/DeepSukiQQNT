#include "deepsuki/qqnt/msf/msf_client.hpp"

#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/net/async_http.hpp"

#include <nlohmann/json.hpp>
#include <trantor/net/EventLoop.h>
#include <trantor/net/InetAddress.h>
#include <trantor/net/Resolver.h>
#include <trantor/net/TcpClient.h>
#include <trantor/net/TcpConnection.h>
#include <trantor/utils/MsgBuffer.h>

#include <cctype>
#include <expected>
#include <functional>
#include <future>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace deepsuki::qqnt::msf {
namespace {

enum class LinkState { Idle, ProxyHandshake, Ready, Closed };

constexpr std::size_t kMaxFrameSize = 16 * 1024 * 1024;
constexpr std::size_t kMaxProxyHeaderSize = 16 * 1024;

bool isZeroAddress(const trantor::InetAddress& address) {
    const std::string ip = address.toIp();
    return ip.empty() || ip == "0.0.0.0" || ip == "::" || ip == "0:0:0:0:0:0:0:0";
}

// Benchmark and proxy fake-IP ranges that must not be dialled directly as real QQ endpoints.
bool isFakeIp(const trantor::InetAddress& address) {
    const std::string ip = address.toIp();
    if (!address.isIpV6()) {
        return ip.starts_with("198.18.") || ip.starts_with("198.19.");
    }
    return ip.starts_with("2001:2:") || ip.starts_with("fdfe:dcba:9876:");
}

bool isLocalHostname(std::string_view host) {
    std::string lower;
    lower.reserve(host.size());
    for (const unsigned char ch : host) {
        lower.push_back(static_cast<char>(std::tolower(ch)));
    }
    if (lower == "localhost" || lower.ends_with(".localhost") || lower.ends_with(".local")) {
        return true;
    }
    return lower.find('.') == std::string::npos;
}

void resolveViaDoh(
    trantor::EventLoop* loop,
    const std::string& dohBaseUrl,
    std::string host,
    std::function<void(std::expected<std::vector<std::string>, std::string>)> callback) {
    const char sep = dohBaseUrl.find('?') == std::string::npos ? '?' : '&';
    const std::string url = dohBaseUrl + sep + "name=" + host + "&type=1";
    net::asyncHttp(
        loop, "GET", url, {{"Accept", "application/dns-json"}}, {}, 64 * 1024,
        [callback = std::move(callback)](std::expected<net::AsyncHttpResponse, std::string> response) mutable {
            if (!response) {
                callback(std::unexpected("DoH request failed: " + response.error()));
                return;
            }
            if (response->status != 200) {
                callback(std::unexpected("DoH returned HTTP " + std::to_string(response->status)));
                return;
            }
            auto document = nlohmann::json::parse(response->body, nullptr, false);
            if (document.is_discarded()) {
                callback(std::unexpected("DoH returned invalid JSON"));
                return;
            }
            if (document.value("Status", -1) != 0) {
                callback(std::unexpected("DoH returned DNS status " + std::to_string(document.value("Status", -1))));
                return;
            }
            std::vector<std::string> addresses;
            if (document.contains("Answer") && document["Answer"].is_array()) {
                for (const auto& answer : document["Answer"]) {
                    if (answer.value("type", 0) != 1) {
                        continue;
                    }
                    const auto ip = answer.value("data", std::string{});
                    if (!ip.empty()) {
                        addresses.push_back(ip);
                    }
                }
            }
            if (addresses.empty()) {
                callback(std::unexpected("DoH returned no A records"));
                return;
            }
            callback(std::move(addresses));
        });
}

} // namespace

struct MsfClient::Impl : std::enable_shared_from_this<MsfClient::Impl> {
    explicit Impl(trantor::EventLoop* loop) : loop(loop) {}

    trantor::EventLoop* loop;
    MsfOptions options;
    std::shared_ptr<trantor::TcpClient> client;
    std::shared_ptr<trantor::Resolver> resolver;
    LinkState state{LinkState::Idle};
    std::string buffer;
    ReadyCallback readyCallback;
    FrameCallback frameCallback;
    ErrorCallback errorCallback;
    bool readyNotified{false};
    bool started{false};
    std::vector<trantor::InetAddress> candidates;
    std::size_t nextCandidate{0};
    bool useProxy{false};
    bool resolvedViaDoh{false};
    std::string dohFailure;
    std::string connectHost;
    std::uint16_t connectPort{0};

    void tryNextAddress() {
        if (state == LinkState::Closed) return;
        if (nextCandidate == candidates.size()) {
            if (resolvedViaDoh) {
                fail("msf: connect failed to " + connectHost + ":" + std::to_string(connectPort) +
                     " (all " + std::to_string(candidates.size()) +
                     " DoH-resolved addresses failed; check proxy routing and firewall)");
            } else if (!dohFailure.empty()) {
                fail("msf: connect failed to " + connectHost + ":" + std::to_string(connectPort) +
                     " (DoH failed: " + dohFailure + "; all " + std::to_string(candidates.size()) +
                     " system DNS addresses failed)");
            } else {
                fail("msf: connect failed to " + connectHost + ":" + std::to_string(connectPort) +
                     " (all " + std::to_string(candidates.size()) +
                     " addresses failed; check proxy routing and firewall)");
            }
            return;
        }
        const auto address = candidates[nextCandidate++];
        const std::weak_ptr<Impl> weak = shared_from_this();
        client = std::make_shared<trantor::TcpClient>(loop, address, "msf");
        client->setConnectionCallback([weak](const trantor::TcpConnectionPtr& conn) {
            if (auto active = weak.lock()) active->onConnected(conn);
        });
        client->setConnectionErrorCallback([weak]() {
            if (auto active = weak.lock()) {
                // Do not destroy the TcpClient while its callback is running.
                active->loop->queueInLoop([weak] {
                    if (auto current = weak.lock(); current && current->state != LinkState::Closed) {
                        auto old = std::move(current->client);
                        if (old) old->stop();
                        current->tryNextAddress();
                    }
                });
            }
        });
        client->setMessageCallback([weak](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
            if (auto active = weak.lock()) active->onData(conn, buf);
        });
        client->connect();
    }

    void shutdown() {
        state = LinkState::Closed;
        readyCallback = {};
        frameCallback = {};
        errorCallback = {};
        resolver.reset();
        if (client) {
            auto oldClient = std::move(client);
            oldClient->stop();
            oldClient->disconnect();
            // A close callback may be on this client's stack. Keep it alive
            // until the event loop has returned from that callback.
            loop->queueInLoop([oldClient = std::move(oldClient)] {});
        }
    }

    void notifyReady(const std::string& error) {
        if (readyNotified || !readyCallback) {
            return;
        }
        readyNotified = true;
        auto cb = readyCallback;
        cb(error);
    }

    void fail(const std::string& error) {
        if (state == LinkState::Closed) {
            return;
        }
        state = LinkState::Closed;
        notifyReady(error);
        auto cb = errorCallback;
        if (cb) cb(error);
        if (client) {
            client->disconnect();
        }
    }

    void onConnected(const trantor::TcpConnectionPtr& conn) {
        if (state == LinkState::Closed) {
            if (conn->connected()) conn->forceClose();
            return;
        }
        if (!conn->connected()) {
            if (state != LinkState::Closed) {
                state = LinkState::Closed;
                notifyReady("msf: connection closed");
                auto cb = errorCallback;
                if (cb) cb("msf: connection closed");
            }
            return;
        }
        if (options.proxyHost.empty()) {
            state = LinkState::Ready;
            notifyReady({});
            return;
        }
        const std::string authority =
            (options.host.find(':') == std::string::npos ? options.host : "[" + options.host + "]") +
            ":" + std::to_string(options.port);
        conn->send("CONNECT " + authority + " HTTP/1.1\r\nHost: " + authority + "\r\n\r\n");
        state = LinkState::ProxyHandshake;
    }

    void onData(const trantor::TcpConnectionPtr&, trantor::MsgBuffer* buf) {
        const std::size_t n = buf->readableBytes();
        if (n > kMaxFrameSize || buffer.size() > kMaxFrameSize - n) {
            buf->retrieve(n);
            fail("msf: receive buffer limit exceeded");
            return;
        }
        buffer.append(buf->peek(), n);
        buf->retrieve(n);

        if (state == LinkState::ProxyHandshake) {
            const auto headerEnd = buffer.find("\r\n\r\n");
            if (headerEnd == std::string::npos) {
                if (buffer.size() > kMaxProxyHeaderSize) {
                    fail("msf: proxy response headers too large");
                }
                return;
            }
            if (headerEnd > kMaxProxyHeaderSize) {
                fail("msf: proxy response headers too large");
                return;
            }
            const auto statusLine = buffer.substr(0, buffer.find("\r\n"));
            if (!(statusLine.starts_with("HTTP/1.0 200 ") ||
                  statusLine.starts_with("HTTP/1.1 200 ") ||
                  statusLine == "HTTP/1.0 200" || statusLine == "HTTP/1.1 200")) {
                fail("msf: proxy CONNECT rejected");
                return;
            }
            buffer.erase(0, headerEnd + 4);
            state = LinkState::Ready;
            notifyReady({});
        }

        if (state != LinkState::Ready) {
            return;
        }
        while (buffer.size() >= 4) {
            const std::uint32_t total = codec::loadBe32(
                reinterpret_cast<const std::uint8_t*>(buffer.data()));
            if (total < 4 || total > kMaxFrameSize) {
                fail("msf: invalid frame length " + std::to_string(total));
                return;
            }
            if (buffer.size() < total) {
                break;
            }
            std::vector<std::uint8_t> frame(buffer.begin(), buffer.begin() + total);
            buffer.erase(0, total);
            auto cb = frameCallback;
            if (cb) cb(std::move(frame));
            if (state != LinkState::Ready) return;
        }
    }
};

MsfClient::MsfClient(trantor::EventLoop* loop) : impl_(std::make_shared<Impl>(loop)) {}

MsfClient::~MsfClient() {
    auto impl = std::move(impl_);
    if (impl->loop->isInLoopThread()) {
        impl->shutdown();
        return;
    }
    std::promise<void> finished;
    auto done = finished.get_future();
    impl->loop->runInLoop([impl, &finished] {
        impl->shutdown();
        // TcpClient shutdown can itself queue connector work. Wait for an
        // additional loop turn before the owning thread is allowed to quit.
        impl->loop->queueInLoop([impl, &finished] { finished.set_value(); });
    });
    done.wait();
}

void MsfClient::start(const MsfOptions& options, ReadyCallback onReady) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, options, onReady = std::move(onReady)]() mutable {
        if (impl->started) {
            if (onReady) onReady("msf: client already started");
            return;
        }
        impl->started = true;
        impl->options = options;
        impl->readyCallback = std::move(onReady);
        if (options.host.empty() || options.port == 0 ||
            options.host.find_first_of("\r\n \t/?#&@") != std::string::npos ||
            (!options.proxyHost.empty() && (options.proxyPort == 0 ||
             options.proxyHost.find_first_of("\r\n \t/?#&@") != std::string::npos))) {
            impl->fail("msf: invalid endpoint");
            return;
        }

        impl->useProxy = !options.proxyHost.empty();
        impl->connectHost = impl->useProxy ? options.proxyHost : options.host;
        impl->connectPort = impl->useProxy ? options.proxyPort : options.port;
        const std::weak_ptr<Impl> weak = impl;
        const trantor::InetAddress numeric(impl->connectHost, impl->connectPort,
                                            impl->connectHost.find(':') != std::string::npos);
        if (!numeric.isUnspecified() && !isZeroAddress(numeric)) {
            impl->candidates.push_back(numeric);
            impl->tryNextAddress();
            return;
        }
        if (!numeric.isUnspecified()) {
            impl->fail("msf: invalid endpoint");
            return;
        }
        auto resolveWithSystemDns = [impl, weak]() {
            impl->resolver = trantor::Resolver::newResolver(impl->loop, 10);
            if (!impl->resolver) {
                if (!impl->dohFailure.empty()) {
                    impl->fail("msf: DoH failed (" + impl->dohFailure + "); DNS resolver unavailable");
                } else {
                    impl->fail("msf: DNS resolver unavailable");
                }
                return;
            }
            impl->resolver->resolve(impl->connectHost, trantor::Resolver::ResolverResultsCallback(
                [weak](const std::vector<trantor::InetAddress>& addresses) {
                    auto active = weak.lock();
                    if (!active || active->state == LinkState::Closed) return;
                    bool sawFakeIp = false;
                    // Prefer IPv4, but preserve every address for connection failures.
                    for (bool ipv6 : {false, true}) {
                        for (const auto& address : addresses) {
                            if (address.isUnspecified() || isZeroAddress(address) ||
                                address.isIpV6() != ipv6) continue;
                            if (!active->useProxy && isFakeIp(address)) {
                                sawFakeIp = true;
                                continue;
                            }
                            active->candidates.emplace_back(address.toIp(), active->connectPort, ipv6);
                        }
                    }
                    if (active->candidates.empty()) {
                        if (!active->dohFailure.empty()) {
                            const std::string detail = sawFakeIp
                                ? "system DNS only returned fake-IPs"
                                : "system DNS resolution failed for " + active->connectHost;
                            active->fail("msf: DoH resolution failed (" + active->dohFailure + "); " + detail);
                        } else {
                            active->fail("msf: DNS resolution failed for " + active->connectHost);
                        }
                        return;
                    }
                    active->tryNextAddress();
                }));
        };

        if (!impl->useProxy && !isLocalHostname(impl->connectHost) && !options.dohUrl.empty()) {
            resolveViaDoh(impl->loop, options.dohUrl, impl->connectHost,
                [weak, resolveWithSystemDns](auto result) {
                    auto active = weak.lock();
                    if (!active || active->state == LinkState::Closed) return;
                    if (result) {
                        std::unordered_set<std::string> seen;
                        for (const auto& ip : *result) {
                            trantor::InetAddress address(ip, active->connectPort, false);
                            if (!address.isUnspecified() && !isZeroAddress(address) &&
                                !isFakeIp(address) && seen.insert(address.toIp()).second) {
                                active->candidates.push_back(address);
                            }
                        }
                        if (!active->candidates.empty()) {
                            active->resolvedViaDoh = true;
                            active->tryNextAddress();
                            return;
                        }
                        active->dohFailure = "DoH returned no usable A records";
                    } else {
                        active->dohFailure = result.error();
                    }
                    resolveWithSystemDns();
                });
            return;
        }
        resolveWithSystemDns();
    });
}

void MsfClient::setFrameCallback(FrameCallback cb) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, cb = std::move(cb)]() mutable {
        impl->frameCallback = std::move(cb);
    });
}

void MsfClient::setErrorCallback(ErrorCallback cb) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, cb = std::move(cb)]() mutable {
        impl->errorCallback = std::move(cb);
    });
}

void MsfClient::send(std::vector<std::uint8_t> frame) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, frame = std::move(frame)] {
        if (impl->state != LinkState::Ready || !impl->client) {
            auto cb = impl->errorCallback;
            if (cb) cb("msf: send before connection ready");
            return;
        }
        auto conn = impl->client->connection();
        if (!conn || !conn->connected()) {
            auto cb = impl->errorCallback;
            if (cb) cb("msf: send on closed connection");
            return;
        }
        conn->send(reinterpret_cast<const char*>(frame.data()), frame.size());
    });
}

void MsfClient::stop() {
    auto impl = impl_;
    impl->loop->runInLoop([impl] { impl->shutdown(); });
}

} // namespace deepsuki::qqnt::msf
