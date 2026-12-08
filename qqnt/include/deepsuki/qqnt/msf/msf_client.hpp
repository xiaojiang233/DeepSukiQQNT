#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace trantor {
class EventLoop;
}

namespace deepsuki::qqnt::msf {

struct MsfOptions {
    std::string host{"msfwifi.3g.qq.com"};
    std::uint16_t port{8080};
    std::string proxyHost;  // empty = direct connection
    std::uint16_t proxyPort{0};
    // Empty uses built-in resolvers only for the default public MSF hostname.
    std::string backupDnsServers;
};

// MSF transport over Trantor: optional HTTP CONNECT proxy, then raw frames
// ([u32 BE total_len][payload], length includes the prefix).
// Public methods may be called from outside the event-loop thread; callbacks
// run on that thread. The running loop must outlive this object, including its
// destructor, which waits for queued shutdown work when called off-loop.
class MsfClient {
public:
    using ReadyCallback = std::function<void(std::string error)>;
    using FrameCallback = std::function<void(std::vector<std::uint8_t>)>;
    using ErrorCallback = std::function<void(std::string)>;

    explicit MsfClient(trantor::EventLoop* loop);
    ~MsfClient();
    MsfClient(const MsfClient&) = delete;
    MsfClient& operator=(const MsfClient&) = delete;

    void start(const MsfOptions& options, ReadyCallback onReady);
    void setFrameCallback(FrameCallback cb);
    void setErrorCallback(ErrorCallback cb);
    void send(std::vector<std::uint8_t> frame);
    void stop();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace deepsuki::qqnt::msf
