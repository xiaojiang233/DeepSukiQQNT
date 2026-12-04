#pragma once

#include "deepsuki/qqnt/runtime/bot_client.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace trantor {
class EventLoop;
}

namespace deepsuki::qqnt::onebot11 {

struct OneBot11Config {
    std::string host{"127.0.0.1"};
    uint16_t httpPort{5700};
    uint16_t wsPort{6700};
    bool sharePort{false};  // When true (or wsPort == httpPort && httpPort != 0), HTTP and Forward WS share one listener
    bool enableHttp{true};
    bool enableWs{true};

    std::string accessToken;
    std::string postFormat{"array"};  // "array" or "string"
    uint32_t heartbeatIntervalMs{30000};
    bool enableHeartbeats{true};

    std::vector<std::string> httpPostUrls;
    std::string webhookSecret;
    std::vector<std::string> reverseWsUrls;
    uint32_t reverseWsReconnectMs{5000};

    // Messages sent by this account are not reported unless an endpoint opts in.
    bool reportSelfMessage{false};

    // Optional isolated management listener. Requires a non-empty access token.
    bool managementOnly{false};
    std::function<std::expected<nlohmann::json, std::string>(
        const std::string&, const nlohmann::json&)> managementHandler;
};

// Independent OneBot 11 HTTP API, Forward/Reverse WebSocket, and Webhook server
// built directly on Trantor without Drogon process-wide singleton dependencies.
// The caller's EventLoop must remain running until OneBot11Server is stopped and destroyed.
class OneBot11Server {
public:
    OneBot11Server(
        trantor::EventLoop* loop,
        std::shared_ptr<runtime::BotClient> client,
        OneBot11Config config = {});
    ~OneBot11Server();

    OneBot11Server(const OneBot11Server&) = delete;
    OneBot11Server& operator=(const OneBot11Server&) = delete;

    void start();
    void stop();

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] uint16_t httpPort() const noexcept;
    [[nodiscard]] uint16_t wsPort() const noexcept;
    [[nodiscard]] size_t forwardWsClientCount() const noexcept;

    // Directly invokes an OneBot 11 action JSON payload (e.g. for embedded callers or tests).
    void invokeAction(
        const std::string& action,
        const nlohmann::json& params,
        std::function<void(nlohmann::json response)> callback);

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace deepsuki::qqnt::onebot11
