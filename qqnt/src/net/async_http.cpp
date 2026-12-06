#include "deepsuki/qqnt/net/async_http.hpp"

#include "deepsuki/qqnt/net/http_ws_util.hpp"

#include <trantor/net/EventLoop.h>
#include <trantor/net/InetAddress.h>
#include <trantor/net/Resolver.h>
#include <trantor/net/TcpClient.h>
#include <trantor/net/TLSPolicy.h>

#include <memory>
#include <sstream>
#include <utility>

namespace deepsuki::qqnt::net {
namespace {

struct HttpJob : std::enable_shared_from_this<HttpJob> {
    trantor::EventLoop* loop{nullptr};
    std::string method;
    ParsedEndpointUrl endpoint;
    std::unordered_map<std::string, std::string> headers;
    std::string requestBody;
    std::size_t maxBodyBytes{0};
    std::function<void(std::expected<AsyncHttpResponse, std::string>)> callback;
    std::shared_ptr<trantor::TcpClient> client;
    std::shared_ptr<trantor::Resolver> resolver;
    std::string buffer;
    bool headerDone{false};
    bool hasLength{false};
    std::size_t contentLength{0};
    int status{0};
    bool settled{false};
    trantor::TimerId timeoutTimer{0};

    void finish(std::expected<AsyncHttpResponse, std::string> result) {
        if (settled) {
            return;
        }
        settled = true;
        if (timeoutTimer != 0) {
            loop->invalidateTimer(timeoutTimer);
            timeoutTimer = 0;
        }
        client.reset();
        resolver.reset();
        if (callback) {
            auto cb = std::move(callback);
            callback = nullptr;
            cb(std::move(result));
        }
    }

    void onBytes(bool closed) {
        if (settled) {
            return;
        }
        if (!headerDone) {
            const auto pos = buffer.find("\r\n\r\n");
            if (pos == std::string::npos) {
                if (buffer.size() > 65536) {
                    finish(std::unexpected(std::string("HTTP headers exceed the size limit")));
                    return;
                }
                if (closed) {
                    finish(std::unexpected(std::string("HTTP connection closed before headers")));
                }
                return;
            }
            if (pos > 65536) {
                finish(std::unexpected(std::string("HTTP headers exceed the size limit")));
                return;
            }
            const std::string headersText = buffer.substr(0, pos);
            const auto lineEnd = headersText.find("\r\n");
            const std::string statusLine = headersText.substr(0, lineEnd == std::string::npos ? headersText.size() : lineEnd);
            const auto sp = statusLine.find(' ');
            try {
                status = std::stoi(statusLine.substr(sp == std::string::npos ? 0 : sp + 1));
            } catch (...) {
                status = 0;
            }
            const auto lower = toLowerAscii(headersText);
            const auto key = lower.find("content-length:");
            if (key != std::string::npos) {
                const auto start = key + std::string("content-length:").size();
                const auto end = lower.find("\r\n", start);
                try {
                    contentLength = static_cast<std::size_t>(std::stoul(trimAscii(
                        lower.substr(start, end == std::string::npos ? std::string::npos : end - start))));
                    hasLength = true;
                } catch (...) {
                    finish(std::unexpected(std::string("HTTP Content-Length is invalid")));
                    return;
                }
            }
            buffer.erase(0, pos + 4);
            headerDone = true;
        }
        if (buffer.size() > maxBodyBytes) {
            finish(std::unexpected(std::string("HTTP body exceeds the size limit")));
            return;
        }
        if (headerDone && hasLength && buffer.size() >= contentLength) {
            AsyncHttpResponse resp;
            resp.status = status;
            resp.body = buffer.substr(0, contentLength);
            finish(std::move(resp));
            return;
        }
        if (closed && headerDone) {
            AsyncHttpResponse resp;
            resp.status = status;
            resp.body = std::move(buffer);
            finish(std::move(resp));
        } else if (closed) {
            finish(std::unexpected(std::string("HTTP connection closed before a complete response")));
        }
    }

    void connectTo(const trantor::InetAddress& address) {
        auto self = shared_from_this();
        client = std::make_shared<trantor::TcpClient>(loop, address, "AsyncHttp");
        if (endpoint.scheme == "https") {
            client->enableSSL(trantor::TLSPolicy::defaultClientPolicy(endpoint.host));
        }
        client->setConnectionCallback([self](const trantor::TcpConnectionPtr& conn) {
            if (self->settled) {
                return;
            }
            if (!conn || !conn->connected()) {
                self->onBytes(true);
                return;
            }
            std::ostringstream req;
            const std::string path = self->endpoint.path.empty() ? "/" : self->endpoint.path;
            req << self->method << " " << path << " HTTP/1.1\r\n";
            const auto host = self->endpoint.host.find(':') == std::string::npos
                ? self->endpoint.host : "[" + self->endpoint.host + "]";
            req << "Host: " << host << ":" << self->endpoint.port << "\r\n";
            req << "Connection: close\r\n";
            req << "Accept-Encoding: identity\r\n";
            bool hasLengthHeader = false;
            for (const auto& [name, value] : self->headers) {
                if (toLowerAscii(name) == "content-length") {
                    hasLengthHeader = true;
                }
                req << name << ": " << value << "\r\n";
            }
            if (!hasLengthHeader) {
                req << "Content-Length: " << self->requestBody.size() << "\r\n";
            }
            req << "\r\n";
            conn->send(req.str());
            if (!self->requestBody.empty()) {
                conn->send(self->requestBody);
            }
        });
        client->setConnectionErrorCallback([self]() {
            if (!self->settled) {
                self->finish(std::unexpected(std::string("HTTP connection failed")));
            }
        });
        client->setMessageCallback([self](const trantor::TcpConnectionPtr&, trantor::MsgBuffer* msg) {
            if (self->settled) {
                msg->retrieveAll();
                return;
            }
            self->buffer.append(msg->peek(), msg->readableBytes());
            msg->retrieveAll();
            self->onBytes(false);
        });
        client->connect();
    }

    void start() {
        const std::uint16_t port = endpoint.port == 0 ? (endpoint.scheme == "https" ? 443 : 80) : endpoint.port;
        endpoint.port = port;
        const bool ipv6 = endpoint.host.find(':') != std::string::npos;
        const trantor::InetAddress numeric(endpoint.host, port, ipv6);
        if (!numeric.isUnspecified()) {
            connectTo(numeric);
            return;
        }
        resolver = trantor::Resolver::newResolver(loop, 10);
        if (!resolver) {
            finish(std::unexpected(std::string("HTTP DNS resolver is unavailable")));
            return;
        }
        auto self = shared_from_this();
        resolver->resolve(
            endpoint.host,
            trantor::Resolver::ResolverResultsCallback([self, port](const std::vector<trantor::InetAddress>& addresses) {
                if (self->settled) {
                    return;
                }
                const trantor::InetAddress* selected = nullptr;
                for (const auto& address : addresses) {
                    const auto ip = address.toIp();
                    if (address.isUnspecified() || ip.empty() || ip == "0.0.0.0" ||
                        ip == "::" || ip == "0:0:0:0:0:0:0:0") {
                        continue;
                    }
                    if (selected == nullptr || !address.isIpV6()) {
                        selected = &address;
                        if (!address.isIpV6()) {
                            break;
                        }
                    }
                }
                if (selected == nullptr) {
                    self->finish(std::unexpected(std::string("HTTP DNS resolution failed")));
                    return;
                }
                self->connectTo(trantor::InetAddress(selected->toIp(), port, selected->isIpV6()));
            }));
    }
};

} // namespace

void asyncHttp(
    trantor::EventLoop* loop,
    std::string method,
    std::string url,
    std::unordered_map<std::string, std::string> headers,
    std::string body,
    std::size_t maxBodyBytes,
    std::function<void(std::expected<AsyncHttpResponse, std::string>)> callback) {
    if (loop == nullptr) {
        if (callback) {
            callback(std::unexpected(std::string("HTTP request requires an EventLoop")));
        }
        return;
    }
    auto endpoint = parseSimpleUrl(url);
    if (!endpoint.has_value() || (endpoint->scheme != "http" && endpoint->scheme != "https")) {
        if (callback) {
            callback(std::unexpected(std::string("HTTP URL must be http or https")));
        }
        return;
    }
    auto job = std::make_shared<HttpJob>();
    job->loop = loop;
    job->method = std::move(method);
    job->endpoint = std::move(*endpoint);
    job->headers = std::move(headers);
    job->requestBody = std::move(body);
    job->maxBodyBytes = maxBodyBytes == 0 ? (8U * 1024U * 1024U) : maxBodyBytes;
    job->callback = std::move(callback);
    std::weak_ptr<HttpJob> weakJob = job;
    job->timeoutTimer = loop->runAfter(15.0, [weakJob]() {
        if (auto active = weakJob.lock()) active->finish(std::unexpected(std::string("HTTP request timed out")));
    });
    if (loop->isInLoopThread()) {
        job->start();
    } else {
        loop->runInLoop([job] { job->start(); });
    }
}

} // namespace deepsuki::qqnt::net
