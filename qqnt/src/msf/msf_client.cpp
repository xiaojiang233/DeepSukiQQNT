#include "deepsuki/qqnt/msf/msf_client.hpp"

#include "deepsuki/qqnt/codec/wire.hpp"
#include "../net/backup_dns.hpp"

#include <trantor/net/EventLoop.h>
#include <trantor/net/InetAddress.h>
#include <trantor/net/Resolver.h>
#include <trantor/net/TcpClient.h>
#include <trantor/net/TcpConnection.h>
#include <trantor/utils/MsgBuffer.h>

#include <cctype>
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

// A public resolver must not redirect the built-in QQ endpoint to a private
// or local target. Private addresses remain valid for custom DNS and MSF hosts.
bool isPublicAddress(const trantor::InetAddress& address) {
    const auto bytes = address.toIpNetEndian();
    if (address.isIpV6()) {
        // IPv6 global unicast only (also excludes IPv4-mapped and ULA addresses).
        return bytes.size() == 16 && (static_cast<unsigned char>(bytes[0]) & 0xe0) == 0x20;
    }
    if (bytes.size() != 4) return false;
    const auto a = static_cast<unsigned char>(bytes[0]);
    const auto b = static_cast<unsigned char>(bytes[1]);
    return a != 0 && a != 10 && a != 127 && a < 224 &&
           !(a == 100 && b >= 64 && b <= 127) &&
           !(a == 169 && b == 254) && !(a == 172 && b >= 16 && b <= 31) &&
           !(a == 192 && b == 168);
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

// Do not send custom endpoints to public DNS: they may be internal names.
constexpr std::string_view kPublicMsfHost = "msfwifi.3g.qq.com";
constexpr std::string_view kBackupDnsServers = "223.5.5.5,119.29.29.29";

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
    bool systemDnsPending{false};
    bool usingBackupDns{false};
    bool usingPublicBackup{false};
    std::string backupDnsServers;
    std::string systemDnsFailure;
    trantor::TimerId dnsTimer{trantor::InvalidTimerId};
    std::string connectHost;
    std::uint16_t connectPort{0};

    void tryNextAddress() {
        if (state == LinkState::Closed) return;
        if (nextCandidate == candidates.size()) {
            fail("msf: connect failed to " + connectHost + ":" + std::to_string(connectPort) +
                 " (all " + std::to_string(candidates.size()) +
                 (usingBackupDns ? " backup DNS addresses failed; check proxy routing and firewall)"
                                 : " addresses failed; check proxy routing and firewall)"));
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

    void cancelDnsTimer() {
        if (dnsTimer != trantor::InvalidTimerId) {
            loop->invalidateTimer(std::exchange(dnsTimer, trantor::InvalidTimerId));
        }
    }

    bool appendAddresses(const std::vector<trantor::InetAddress>& addresses) {
        bool sawFakeIp = false;
        std::unordered_set<std::string> seen;
        for (bool ipv6 : {false, true}) {
            for (const auto& address : addresses) {
                if (address.isUnspecified() || isZeroAddress(address) || address.isIpV6() != ipv6) continue;
                if (!useProxy && isFakeIp(address)) {
                    sawFakeIp = true;
                    continue;
                }
                if (usingBackupDns && usingPublicBackup && !isPublicAddress(address)) continue;
                auto ip = address.toIp();
                if (seen.insert(ip).second) candidates.emplace_back(ip, connectPort, ipv6);
            }
        }
        return sawFakeIp;
    }

    void startBackupDns(std::string reason) {
        systemDnsPending = false;
        cancelDnsTimer();
        if (backupDnsServers.empty()) {
            fail("msf: " + reason + " for " + connectHost);
            return;
        }
        usingBackupDns = true;
        systemDnsFailure = std::move(reason);
        const std::weak_ptr<Impl> weak = shared_from_this();
        net::resolveWithBackupDns(loop, connectHost, backupDnsServers, [weak](net::DnsResult result) {
            auto self = weak.lock();
            if (!self || self->state == LinkState::Closed) return;
            if (result) {
                const bool fake = self->appendAddresses(*result);
                if (!self->candidates.empty()) {
                    self->tryNextAddress();
                    return;
                }
                result = std::unexpected(fake ? "only returned fake-IPs" : "no usable addresses");
            }
            self->fail("msf: DNS failed for " + self->connectHost + " (" +
                       self->systemDnsFailure + "; backup DNS: " + result.error() + ")");
        });
    }

    void resolveHostname() {
        resolver = trantor::Resolver::newResolver(loop, 10);
        if (!resolver) {
            startBackupDns("system DNS resolver unavailable");
            return;
        }
        systemDnsPending = true;
        const std::weak_ptr<Impl> weak = shared_from_this();
        if (!backupDnsServers.empty()) {
            dnsTimer = loop->runAfter(0.8, [weak] {
                auto self = weak.lock();
                if (!self || !self->systemDnsPending || self->state == LinkState::Closed) return;
                self->dnsTimer = trantor::InvalidTimerId;
                self->startBackupDns("system DNS timed out");
            });
        }
        resolver->resolve(connectHost, trantor::Resolver::ResolverResultsCallback(
            [weak](const std::vector<trantor::InetAddress>& addresses) {
                auto self = weak.lock();
                if (!self || !self->systemDnsPending || self->state == LinkState::Closed) return;
                self->systemDnsPending = false;
                self->cancelDnsTimer();
                const bool fake = self->appendAddresses(addresses);
                if (self->candidates.empty()) {
                    self->startBackupDns(fake ? "system DNS only returned fake-IPs" :
                                                "system DNS returned no usable address");
                    return;
                }
                self->tryNextAddress();
            }));
    }

    void shutdown() {
        state = LinkState::Closed;
        readyCallback = {};
        frameCallback = {};
        errorCallback = {};
        systemDnsPending = false;
        cancelDnsTimer();
        // Shutdown can be invoked by a ready callback inside the system resolver.
        if (resolver) loop->queueInLoop([oldResolver = std::move(resolver)] {});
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
        if (!impl->useProxy && !isLocalHostname(impl->connectHost)) {
            impl->backupDnsServers = options.backupDnsServers;
            if (impl->backupDnsServers.empty() && impl->connectHost == kPublicMsfHost) {
                impl->backupDnsServers = kBackupDnsServers;
                impl->usingPublicBackup = true;
            }
        }
        impl->resolveHostname();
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
