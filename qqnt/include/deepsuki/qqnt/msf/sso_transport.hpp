#pragma once

#include "deepsuki/qqnt/codec/service_frame.hpp"
#include "deepsuki/qqnt/codec/sso.hpp"
#include "deepsuki/qqnt/msf/msf_client.hpp"
#include "deepsuki/qqnt/platform/profile.hpp"
#include "deepsuki/qqnt/sign/qsign_client.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace trantor {
class EventLoop;
}

namespace deepsuki::qqnt::msf {

struct SsoTransportConfig {
    MsfOptions msf;
    std::string signUrl{std::string(platform::kDefaultQSignUrl)};
    std::string signApiKey;
    platform::ClientProfile profile;
    std::array<std::uint8_t, 16> guid{};
    std::chrono::milliseconds signTimeout{std::chrono::seconds{15}};
    std::chrono::milliseconds defaultRequestTimeout{std::chrono::seconds{15}};
    std::chrono::milliseconds heartbeatInterval{std::chrono::seconds{10}};
    std::chrono::milliseconds heartbeatTimeout{std::chrono::seconds{8}};
};

struct SsoRequestOptions {
    std::string command;
    std::vector<std::uint8_t> payload;
    codec::ServiceProtocol protocol{codec::ServiceProtocol::Protocol12};
    codec::EncryptType encrypt{codec::EncryptType::D2Key};
    std::chrono::milliseconds timeout{std::chrono::milliseconds::zero()}; // <= 0 uses config default
    bool signIfWhitelisted{true};
    std::optional<std::int32_t> explicitSequence;
};

struct SsoError {
    enum class Kind {
        NotConnected,
        InvalidRequest,
        MissingCredentials,
        Signing,
        Transport,
        Timeout,
        Cancelled,
        Decode,
    };

    Kind kind{Kind::Transport};
    std::string message;
};

using SsoRequestId = std::uint64_t;
using SsoConnectCallback = std::function<void(std::string error)>;
using SsoResponseCallback = std::function<void(std::expected<codec::SsoResponse, SsoError>)>;
using SsoPushCallback = std::function<void(codec::SsoResponse)>;
using SsoDisconnectCallback = std::function<void(std::string reason)>;
using SsoChannelRequestsCallback = std::function<void(std::vector<sign::SecurityChannelRequest>)>;

// Async SSO request multiplexer and server-push dispatcher over MsfClient and QSignClient.
// All public methods are safe to call from off-loop threads; callbacks run on the EventLoop.
// The running EventLoop must outlive this object, including its destructor.
class SsoTransport {
public:
    explicit SsoTransport(trantor::EventLoop* loop, SsoTransportConfig config);
    ~SsoTransport();
    SsoTransport(const SsoTransport&) = delete;
    SsoTransport& operator=(const SsoTransport&) = delete;

    void setPushCallback(SsoPushCallback cb);
    void setDisconnectCallback(SsoDisconnectCallback cb);
    void setChannelRequestsCallback(SsoChannelRequestsCallback cb);

    void connect(SsoConnectCallback onConnected);
    void disconnect();

    void setCredentials(std::uint64_t uin, std::string uid,
                        std::span<const std::uint8_t> a2,
                        std::span<const std::uint8_t> d2,
                        std::span<const std::uint8_t, 16> d2Key);
    void setIdentity(std::uint64_t uin, std::string uid);
    void setDeviceGuid(std::array<std::uint8_t, 16> guid);
    void setQimei(std::string qimei);
    void clearCredentials();

    void updateSecurityChannelSession(std::string uinOverride,
                                      std::chrono::milliseconds wait,
                                      sign::SecurityChannelCallback callback);
    void completeSecurityChannelRequest(std::uint64_t requestId,
                                        bool ok,
                                        std::string cmdOrError,
                                        std::span<const std::uint8_t> responsePayload,
                                        sign::SecurityChannelCallback callback);
    void pollSecurityChannelRequests(std::chrono::milliseconds wait,
                                     sign::SecurityChannelCallback callback);
    void closeSecurityChannelSession();

    SsoRequestId sendRequest(SsoRequestOptions options, SsoResponseCallback callback);
    void sendOneWay(SsoRequestOptions options);
    void cancelRequest(SsoRequestId id);

    [[nodiscard]] std::int32_t allocateSequence();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace deepsuki::qqnt::msf
