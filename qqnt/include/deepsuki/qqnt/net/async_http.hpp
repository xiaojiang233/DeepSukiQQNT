#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace trantor {
class EventLoop;
}

namespace deepsuki::qqnt::net {

struct AsyncHttpResponse {
    int status{0};
    std::string body;
};

// One-shot HTTP/1.1 exchange on the caller's EventLoop. Header values are not logged.
void asyncHttp(
    trantor::EventLoop* loop,
    std::string method,
    std::string url,
    std::unordered_map<std::string, std::string> headers,
    std::string body,
    std::size_t maxBodyBytes,
    std::function<void(std::expected<AsyncHttpResponse, std::string>)> callback);

} // namespace deepsuki::qqnt::net
