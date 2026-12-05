#pragma once

#include "deepsuki/qqnt/msf/sso_transport.hpp"
#include "deepsuki/qqnt/session/qr_login_flow.hpp"
#include "deepsuki/qqnt/session/session_store.hpp"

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

namespace deepsuki::qqnt::session {

struct BotSessionConfig {
    msf::SsoTransportConfig transport;
    std::chrono::seconds qrLifetime{std::chrono::seconds{120}};
    std::chrono::seconds qrPollInterval{std::chrono::seconds{2}};
    std::chrono::seconds ssoHeartbeatInterval{std::chrono::seconds{270}};
    bool autoReconnect{true};
    std::chrono::milliseconds reconnectInitialDelay{std::chrono::seconds{1}};
    std::chrono::milliseconds reconnectMaxDelay{std::chrono::seconds{60}};
    std::string deviceName{"DeepSuki-QQNT"};
};

struct BotSessionCallbacks {
    // Note: qrUrl and pngImage may contain sensitive QR credentials; never log them.
    std::function<void(std::vector<std::uint8_t> pngImage, std::string qrUrl)> onQrCode;
    std::function<void(QrLoginState state)> onStateChanged;
    std::function<void(bool success, int retcode, std::string message)> onLoginResult;
    std::function<void()> onOnline;
    std::function<void(std::string reason, std::string title, std::string message)> onOffline;
    // Fired when a dropped session will be retried with the saved tickets.
    std::function<void(unsigned attempt, std::chrono::milliseconds delay, std::string reason)> onReconnect;
    std::function<void(codec::SsoResponse packet)> onPushPacket;
    // Diagnostic messages contain only fixed labels and numeric counters.
    std::function<void(std::string level, std::string message)> onDiagnostic;
};

// Async QQNT production session managing QR generation, polling, confirmation,
// command-9 ticket exchange, SsoInfoSync registration, SSO heartbeat, and logout.
// The caller's EventLoop must remain running until BotSession is destroyed.
class BotSession {
public:
    explicit BotSession(trantor::EventLoop* loop, BotSessionConfig config);
    ~BotSession();
    BotSession(const BotSession&) = delete;
    BotSession& operator=(const BotSession&) = delete;

    void setCallbacks(BotSessionCallbacks callbacks);
    void setDeviceIdentity(DeviceIdentity device);

    // Starts an asynchronous QR login + registration session.
    void startQrLogin();

    // Connects and registers using existing A2/D2/D2Key tickets.
    // Remains in Authenticated until SsoInfoSync confirms "register success".
    void startWithCredentials(std::uint64_t uin, std::string uid,
                              std::span<const std::uint8_t> a2,
                              std::span<const std::uint8_t> d2,
                              std::span<const std::uint8_t, 16> d2Key);

    // Retries SsoInfoSync registration when currently in Authenticated state.
    void retryRegistration();

    // Cancels an active login attempt and cleanses ephemeral login material.
    void cancel();

    // Sends UnRegister (when Online), clears credentials, and disconnects transport.
    // `after` runs on the session loop once the in-memory session is idle.
    void logout(std::function<void()> after = {});

    msf::SsoRequestId sendSsoRequest(msf::SsoRequestOptions options,
                                     msf::SsoResponseCallback callback);
    void sendSsoOneWay(msf::SsoRequestOptions options);
    void cancelSsoRequest(msf::SsoRequestId id);

    // Builds and sends HttpConn.0x6ff_501 using the internal A2 ticket without exposing A2.
    void sendHighwaySessionRequest(msf::SsoResponseCallback callback);

    // Uploads one file through Highway. A2 is copied into frames inside the session
    // and is not returned to the caller.
    struct HighwayUploadRequest {
        std::string url;
        std::uint32_t commandId{0};
        std::vector<std::uint8_t> serviceTicket;
        std::vector<std::uint8_t> extendInfo;
        std::vector<std::uint8_t> file;
        std::uint32_t chunkSize{1024U * 1024U};
    };
    void uploadHighway(
        HighwayUploadRequest request,
        std::function<void(std::expected<void, std::string>)> callback);

    [[nodiscard]] trantor::EventLoop* eventLoop() const noexcept;

    // Writes the current A2/D2/D2Key, UIN, UID, and device GUID to a JSON
    // keystore. Ticket bytes are not logged. The callback runs on the EventLoop.
    void saveKeystore(
        std::string path,
        std::function<void(std::expected<void, std::string>)> callback);

    [[nodiscard]] QrLoginState state() const noexcept;
    [[nodiscard]] bool isAuthenticated() const noexcept;
    [[nodiscard]] bool isOnline() const noexcept;
    [[nodiscard]] bool isReconnecting() const noexcept;
    [[nodiscard]] std::uint64_t uin() const noexcept;
    [[nodiscard]] std::string uid() const;
    [[nodiscard]] std::optional<AccountProfile> accountProfile() const;
    // Updates the in-memory profile. It is not written to the keystore.
    void setAccountProfile(AccountProfile profile);
    [[nodiscard]] const platform::ClientProfile& clientProfile() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

} // namespace deepsuki::qqnt::session
