#include "deepsuki/qqnt/highway/uploader.hpp"

#include "deepsuki/qqnt/highway/frame.hpp"

#include <trantor/net/EventLoop.h>
#include <trantor/net/InetAddress.h>
#include <trantor/net/TcpClient.h>
#include <trantor/net/Resolver.h>

#include <openssl/crypto.h>

#include <memory>
#include <sstream>
#include <utility>

namespace deepsuki::qqnt::highway {
namespace {

struct UploadJob : std::enable_shared_from_this<UploadJob> {
    trantor::EventLoop* loop{nullptr};
    net::ParsedEndpointUrl endpoint;
    std::vector<std::vector<std::uint8_t>> frames;
    std::function<void(std::expected<void, std::string>)> callback;
    std::size_t index{0};
    std::shared_ptr<trantor::TcpClient> client;
    std::shared_ptr<trantor::Resolver> resolver;
    std::string buffer;
    bool headerDone{false};
    bool hasLength{false};
    std::size_t contentLength{0};
    bool settled{false};
    bool advancing{false};

    void finish(std::expected<void, std::string> result) {
        if (settled && !callback) {
            return;
        }
        settled = true;
        for (auto& frame : frames) {
            if (!frame.empty()) {
                OPENSSL_cleanse(frame.data(), frame.size());
            }
        }
        frames.clear();
        if (client) {
            client->disconnect();
            client.reset();
        }
        resolver.reset();
        if (callback) {
            auto cb = std::move(callback);
            callback = nullptr;
            cb(std::move(result));
        }
    }

    void fail(std::string message) {
        finish(std::unexpected(std::move(message)));
    }

    void acceptBody(std::span<const std::uint8_t> body) {
        advancing = true;
        auto decoded = decodeHighwayFrame(body);
        buffer.clear();
        if (!decoded.has_value()) {
            finish(std::unexpected(decoded.error()));
            return;
        }
        if (decoded->errorCode != 0) {
            finish(std::unexpected(
                "Highway block rejected with error " + std::to_string(decoded->errorCode)));
            return;
        }
        if (decoded->hasSegRet && decoded->segRet != 0) {
            finish(std::unexpected(
                "Highway segment rejected with retcode " + std::to_string(decoded->segRet)));
            return;
        }
        ++index;
        headerDone = false;
        hasLength = false;
        contentLength = 0;
        client.reset();
        loop->queueInLoop([self = shared_from_this()] { self->postCurrent(); });
    }

    void onBytes(const trantor::TcpConnectionPtr& conn, bool closed) {
        if (settled) {
            return;
        }
        if (!headerDone) {
            const auto pos = buffer.find("\r\n\r\n");
            if (pos == std::string::npos) {
                if (closed) {
                    fail("Highway connection closed before HTTP headers");
                } else if (buffer.size() > 64U * 1024U) {
                    fail("Highway HTTP response header is too large");
                }
                return;
            }
            const std::string headers = buffer.substr(0, pos);
            if (headers.size() < 12 || headers.compare(0, 5, "HTTP/") != 0) {
                fail("Highway endpoint did not return an HTTP response");
                return;
            }
            const auto lineEnd = headers.find("\r\n");
            const std::string status = headers.substr(0, lineEnd == std::string::npos ? headers.size() : lineEnd);
            const auto sp1 = status.find(' ');
            const auto sp2 = sp1 == std::string::npos ? std::string::npos : status.find(' ', sp1 + 1);
            const std::string codeText =
                sp1 == std::string::npos
                    ? std::string()
                    : status.substr(sp1 + 1, (sp2 == std::string::npos ? status.size() : sp2) - (sp1 + 1));
            int httpCode = 0;
            try {
                httpCode = std::stoi(codeText);
            } catch (...) {
                httpCode = 0;
            }
            if (httpCode < 200 || httpCode >= 300) {
                fail("Highway HTTP status " + std::to_string(httpCode));
                return;
            }
            const auto lower = net::toLowerAscii(headers);
            const auto key = lower.find("content-length:");
            if (key != std::string::npos) {
                const auto valueStart = key + std::string("content-length:").size();
                const auto valueEnd = lower.find("\r\n", valueStart);
                try {
                    contentLength = static_cast<std::size_t>(std::stoul(net::trimAscii(
                        lower.substr(valueStart, valueEnd == std::string::npos ? std::string::npos : valueEnd - valueStart))));
                    hasLength = true;
                } catch (...) {
                    fail("Highway HTTP Content-Length is invalid");
                    return;
                }
            }
            buffer.erase(0, pos + 4);
            headerDone = true;
        }
        if (headerDone && hasLength && buffer.size() >= contentLength) {
            const auto body = std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(buffer.data()),
                contentLength);
            acceptBody(body);
            if (conn && conn->connected()) {
                conn->shutdown();
            }
            return;
        }
        if (closed) {
            if (headerDone && !hasLength && !buffer.empty()) {
                const auto body = std::span<const std::uint8_t>(
                    reinterpret_cast<const std::uint8_t*>(buffer.data()),
                    buffer.size());
                acceptBody(body);
                return;
            }
            fail("Highway connection closed before a complete response");
        }
    }

    void connectResolved(const trantor::InetAddress& address) {
        auto self = shared_from_this();
        client = std::make_shared<trantor::TcpClient>(loop, address, "HighwayUpload");
        client->setConnectionCallback([self](const trantor::TcpConnectionPtr& conn) {
            if (self->settled) {
                if (conn && conn->connected()) {
                    conn->forceClose();
                }
                return;
            }
            if (!conn || !conn->connected()) {
                if (!self->advancing) {
                    self->onBytes(conn, true);
                }
                return;
            }
            const auto& frame = self->frames[self->index];
            std::string path = self->endpoint.path.empty() ? "/" : self->endpoint.path;
            std::ostringstream req;
            req << "POST " << path << " HTTP/1.1\r\n";
            req << "Host: " << self->endpoint.host << "\r\n";
            req << "User-Agent: Mozilla/5.0 (compatible; MSIE 10.0; Windows NT 6.2)\r\n";
            req << "Accept-Encoding: identity\r\n";
            req << "Content-Length: " << frame.size() << "\r\n";
            req << "Connection: close\r\n\r\n";
            conn->send(req.str());
            conn->send(std::string(reinterpret_cast<const char*>(frame.data()), frame.size()));
        });
        client->setConnectionErrorCallback([self]() {
            if (!self->settled) {
                self->fail("Highway TCP connection failed");
            }
        });
        client->setMessageCallback([self](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* msg) {
            if (self->settled) {
                msg->retrieveAll();
                return;
            }
            const std::size_t n = msg->readableBytes();
            if (self->buffer.size() + n > 8U * 1024U * 1024U) {
                msg->retrieveAll();
                self->fail("Highway HTTP response is too large");
                conn->shutdown();
                return;
            }
            self->buffer.append(msg->peek(), n);
            msg->retrieveAll();
            self->onBytes(conn, false);
        });
        client->connect();
    }

    void postCurrent() {
        if (settled) {
            return;
        }
        if (index >= frames.size()) {
            finish({});
            return;
        }
        if (endpoint.scheme == "https") {
            fail("Highway HTTPS upload is not implemented; use the HTTP session URL");
            return;
        }
        buffer.clear();
        headerDone = false;
        hasLength = false;
        contentLength = 0;
        advancing = false;
        const std::uint16_t port = endpoint.port == 0 ? 80 : endpoint.port;
        const bool ipv6 = endpoint.host.find(':') != std::string::npos;
        const trantor::InetAddress numeric(endpoint.host, port, ipv6);
        if (!numeric.isUnspecified()) {
            connectResolved(numeric);
            return;
        }
        resolver = trantor::Resolver::newResolver(loop, 10);
        if (!resolver) {
            fail("Highway DNS resolver is unavailable");
            return;
        }
        auto self = shared_from_this();
        resolver->resolve(
            endpoint.host,
            trantor::Resolver::ResolverResultsCallback(
                [self, port](const std::vector<trantor::InetAddress>& addresses) {
                if (self->settled) {
                    return;
                }
                const trantor::InetAddress* selected = nullptr;
                for (const auto& address : addresses) {
                    if (!address.isUnspecified() && (selected == nullptr || !address.isIpV6())) {
                        selected = &address;
                        if (!address.isIpV6()) {
                            break;
                        }
                    }
                }
                if (selected == nullptr) {
                    self->fail("Highway DNS resolution failed");
                    return;
                }
                self->connectResolved(trantor::InetAddress(selected->toIp(), port, selected->isIpV6()));
            }));
    }
};

} // namespace

void uploadHighwayFrames(
    trantor::EventLoop* loop,
    const net::ParsedEndpointUrl& endpoint,
    std::vector<std::vector<std::uint8_t>> frames,
    std::function<void(std::expected<void, std::string>)> callback) {
    if (loop == nullptr) {
        if (callback) {
            callback(std::unexpected(std::string("Highway upload requires an EventLoop")));
        }
        return;
    }
    auto job = std::make_shared<UploadJob>();
    job->loop = loop;
    job->endpoint = endpoint;
    job->frames = std::move(frames);
    job->callback = std::move(callback);
    auto start = [job] {
        if (job->frames.empty()) {
            job->finish({});
            return;
        }
        job->postCurrent();
    };
    if (loop->isInLoopThread()) {
        start();
    } else {
        loop->runInLoop(std::move(start));
    }
}

} // namespace deepsuki::qqnt::highway
