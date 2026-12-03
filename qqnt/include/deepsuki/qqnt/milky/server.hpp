#pragma once

#include "deepsuki/qqnt/runtime/bot_client.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace trantor {
class EventLoop;
}

namespace deepsuki::qqnt::milky {

struct MilkyConfig {
    std::string host{"127.0.0.1"};
    uint16_t port{3000};
    std::string accessToken;
    std::string allowCorsOrigins{"*"};
    // Messages sent by this account are not reported unless this is true.
    bool reportSelfMessage{false};
};

// Lightweight Milky protocol HTTP API (/api/{endpoint}) and WebSocket (/event) server
// backed directly by BotClient on Trantor without Drogon process-wide singletons.
// The caller's EventLoop must remain running until MilkyServer is stopped and destroyed.
class MilkyServer {
public:
    MilkyServer(
        trantor::EventLoop* loop,
        std::shared_ptr<runtime::BotClient> client,
        MilkyConfig config = {});
    ~MilkyServer();

    MilkyServer(const MilkyServer&) = delete;
    MilkyServer& operator=(const MilkyServer&) = delete;

    void start();
    void stop();

    [[nodiscard]] bool isRunning() const noexcept;
    [[nodiscard]] uint16_t port() const noexcept;
    [[nodiscard]] size_t wsClientCount() const noexcept;

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace deepsuki::qqnt::milky
