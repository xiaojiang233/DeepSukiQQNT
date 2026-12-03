#include "deepsuki/qqnt/native/qqnt_api.h"

#include "deepsuki/qqnt/milky/server.hpp"
#include "deepsuki/qqnt/net/http_ws_util.hpp"
#include "deepsuki/qqnt/onebot11/server.hpp"
#include "deepsuki/qqnt/platform/profile.hpp"
#include "deepsuki/qqnt/runtime/bot_client.hpp"
#include "deepsuki/qqnt/session/bot_session.hpp"

#include <nlohmann/json.hpp>
#include <trantor/net/EventLoopThread.h>

#include <future>
#include <memory>
#include <mutex>
#include <string>

struct ds_qqnt_instance {
    std::unique_ptr<trantor::EventLoopThread> loopThread;
    std::shared_ptr<deepsuki::qqnt::session::BotSession> session;
    std::shared_ptr<deepsuki::qqnt::runtime::BotClient> client;
    std::unique_ptr<deepsuki::qqnt::onebot11::OneBot11Server> ob11;
    std::unique_ptr<deepsuki::qqnt::milky::MilkyServer> milky;

    ds_qqnt_event_cb eventCb{nullptr};
    void* userData{nullptr};
    std::mutex errorMutex;
    std::string lastError;
    uint64_t listenerId{0};
    bool reportSelfMessage{false};
};

namespace {

thread_local std::string gCreateError;

void setError(ds_qqnt_handle_t handle, std::string msg) {
    if (!handle) {
        gCreateError = std::move(msg);
        return;
    }
    std::lock_guard lock(handle->errorMutex);
    handle->lastError = std::move(msg);
}

void emitEvent(ds_qqnt_handle_t handle, const char* type, const nlohmann::json& j) {
    if (!handle || !handle->eventCb) {
        return;
    }
    const std::string dumped = j.dump();
    handle->eventCb(type, dumped.c_str(), handle->userData);
}

}  // namespace

extern "C" {

uint32_t ds_qqnt_abi_version(void) {
    return DS_QQNT_ABI_VERSION;
}

ds_qqnt_handle_t ds_qqnt_create(
    const char* config_json,
    ds_qqnt_event_cb event_cb,
    void* user_data) {
    nlohmann::json cfgJson = nlohmann::json::object();
    if (config_json && config_json[0] != '\0') {
        cfgJson = nlohmann::json::parse(config_json, nullptr, false);
        if (cfgJson.is_discarded() || !cfgJson.is_object()) {
            gCreateError = "Invalid config_json";
            return nullptr;
        }
    }

    deepsuki::qqnt::session::BotSessionConfig sessCfg;
    if (cfgJson.contains("msf_host") && cfgJson["msf_host"].is_string()) {
        sessCfg.transport.msf.host = cfgJson["msf_host"].get<std::string>();
    }
    if (cfgJson.contains("msf_port") && cfgJson["msf_port"].is_number_unsigned()) {
        sessCfg.transport.msf.port = cfgJson["msf_port"].get<uint16_t>();
    }
    if (cfgJson.contains("sign_url") && cfgJson["sign_url"].is_string()) {
        sessCfg.transport.signUrl = cfgJson["sign_url"].get<std::string>();
    }
    if (cfgJson.contains("sign_api_key") && cfgJson["sign_api_key"].is_string()) {
        sessCfg.transport.signApiKey = cfgJson["sign_api_key"].get<std::string>();
    }
    if (cfgJson.contains("device_name") && cfgJson["device_name"].is_string()) {
        sessCfg.deviceName = cfgJson["device_name"].get<std::string>();
    }
    if (cfgJson.contains("protocol") && cfgJson["protocol"].is_string()) {
        const auto proto = cfgJson["protocol"].get<std::string>();
        if (proto == "linux") {
            sessCfg.transport.profile = deepsuki::qqnt::platform::ClientProfile::linux();
        } else if (proto == "macos") {
            sessCfg.transport.profile = deepsuki::qqnt::platform::ClientProfile::macos();
        } else {
            sessCfg.transport.profile = deepsuki::qqnt::platform::ClientProfile::windows();
        }
    }
    bool sukiCommand = true;
    if (cfgJson.contains("suki_command")) {
        if (!cfgJson["suki_command"].is_boolean()) {
            gCreateError = "suki_command must be a boolean";
            return nullptr;
        }
        sukiCommand = cfgJson["suki_command"].get<bool>();
    }
    bool reportSelfMessage = false;
    if (cfgJson.contains("report_self_message")) {
        if (!cfgJson["report_self_message"].is_boolean()) {
            gCreateError = "report_self_message must be a boolean";
            return nullptr;
        }
        reportSelfMessage = cfgJson["report_self_message"].get<bool>();
    }

    auto inst = std::make_unique<ds_qqnt_instance>();
    inst->reportSelfMessage = reportSelfMessage;
    inst->eventCb = event_cb;
    inst->userData = user_data;
    inst->loopThread = std::make_unique<trantor::EventLoopThread>("ds-qqnt-native");
    inst->loopThread->run();
    trantor::EventLoop* loop = inst->loopThread->getLoop();

    std::promise<void> initPromise;
    auto initFuture = initPromise.get_future();
    ds_qqnt_instance* rawPtr = inst.get();
    loop->runInLoop([rawPtr, &sessCfg, sukiCommand, &initPromise]() {
        rawPtr->session = std::make_shared<deepsuki::qqnt::session::BotSession>(
            rawPtr->loopThread->getLoop(), sessCfg);
        rawPtr->client = std::make_shared<deepsuki::qqnt::runtime::BotClient>(rawPtr->session);
        rawPtr->client->setSukiCommandEnabled(sukiCommand);

        deepsuki::qqnt::runtime::BotClientCallbacks cbs;
        cbs.onQrCode = [rawPtr](std::vector<uint8_t> png, std::string url) {
            emitEvent(
                rawPtr,
                "qr_code",
                {{"png_base64", deepsuki::qqnt::net::base64Encode(png)}, {"has_url", !url.empty()}});
        };
        cbs.onStateChanged = [rawPtr](deepsuki::qqnt::session::QrLoginState st) {
            emitEvent(rawPtr, "state_changed", {{"state", static_cast<int>(st)}});
        };
        cbs.onLoginResult = [rawPtr](bool ok, int rc, std::string msg) {
            emitEvent(rawPtr, "login_result", {{"success", ok}, {"retcode", rc}, {"message", msg}});
        };
        cbs.onOnline = [rawPtr]() {
            emitEvent(rawPtr, "online", {{"uin", rawPtr->session ? rawPtr->session->uin() : 0}});
        };
        cbs.onOffline = [rawPtr](std::string reason, std::string title, std::string msg) {
            emitEvent(rawPtr, "offline", {{"reason", reason}, {"title", title}, {"message", msg}});
        };
        cbs.onMessage = [rawPtr](const deepsuki::qqnt::protocol::BotMessage& msg, int64_t id) {
            if (msg.isOutgoing && !rawPtr->reportSelfMessage) {
                return;
            }
            emitEvent(rawPtr, "message", {
                {"message_id", id},
                {"chat_type", static_cast<int>(msg.chatType)},
                {"peer_uin", msg.peerUin},
                {"sender_uin", msg.senderUin},
                {"sequence", msg.sequence},
            });
        };
        rawPtr->listenerId = rawPtr->client->addListener(std::move(cbs));
        initPromise.set_value();
    });
    initFuture.wait();
    return inst.release();
}

void ds_qqnt_destroy(ds_qqnt_handle_t handle) {
    if (!handle) {
        return;
    }
    trantor::EventLoop* loop = handle->loopThread ? handle->loopThread->getLoop() : nullptr;
    if (loop) {
        std::promise<void> stopPromise;
        auto stopFuture = stopPromise.get_future();
        loop->runInLoop([handle, &stopPromise]() {
            if (handle->ob11) {
                handle->ob11->stop();
                handle->ob11.reset();
            }
            if (handle->milky) {
                handle->milky->stop();
                handle->milky.reset();
            }
            if (handle->client && handle->listenerId != 0) {
                handle->client->removeListener(handle->listenerId);
                handle->listenerId = 0;
            }
            handle->client.reset();
            handle->session.reset();
            stopPromise.set_value();
        });
        stopFuture.wait();
    }
    handle->loopThread.reset();
    delete handle;
}

int32_t ds_qqnt_start_qr_login(ds_qqnt_handle_t handle) {
    if (!handle || !handle->session) {
        setError(handle, "Invalid handle");
        return -1;
    }
    handle->session->startQrLogin();
    return 0;
}

int32_t ds_qqnt_logout(ds_qqnt_handle_t handle) {
    if (!handle || !handle->session) {
        setError(handle, "Invalid handle");
        return -1;
    }
    handle->session->logout();
    return 0;
}

int32_t ds_qqnt_is_online(ds_qqnt_handle_t handle) {
    return (handle && handle->session && handle->session->isOnline()) ? 1 : 0;
}

uint64_t ds_qqnt_get_uin(ds_qqnt_handle_t handle) {
    return (handle && handle->session) ? handle->session->uin() : 0;
}

int32_t ds_qqnt_send_group_text(
    ds_qqnt_handle_t handle,
    uint64_t group_uin,
    const char* text_utf8,
    ds_qqnt_result_cb cb,
    void* user_data) {
    if (!handle || !handle->client || !text_utf8) {
        setError(handle, "Invalid argument");
        return -1;
    }
    std::vector<deepsuki::qqnt::protocol::MessageSegment> segs = {
        deepsuki::qqnt::protocol::MessageSegment::makeText(text_utf8),
    };
    handle->client->sendGroupMessage(
        group_uin,
        std::move(segs),
        [cb, user_data](std::expected<deepsuki::qqnt::runtime::SentMessageInfo, std::string> res) {
            if (!cb) return;
            if (!res.has_value()) {
                cb(-1, res.error().c_str(), user_data);
                return;
            }
            const std::string out = nlohmann::json{{"message_id", res->messageId}}.dump();
            cb(0, out.c_str(), user_data);
        });
    return 0;
}

int32_t ds_qqnt_send_private_text(
    ds_qqnt_handle_t handle,
    uint64_t user_uin,
    const char* text_utf8,
    ds_qqnt_result_cb cb,
    void* user_data) {
    if (!handle || !handle->client || !text_utf8) {
        setError(handle, "Invalid argument");
        return -1;
    }
    std::vector<deepsuki::qqnt::protocol::MessageSegment> segs = {
        deepsuki::qqnt::protocol::MessageSegment::makeText(text_utf8),
    };
    handle->client->sendPrivateMessage(
        user_uin,
        std::move(segs),
        [cb, user_data](std::expected<deepsuki::qqnt::runtime::SentMessageInfo, std::string> res) {
            if (!cb) return;
            if (!res.has_value()) {
                cb(-1, res.error().c_str(), user_data);
                return;
            }
            const std::string out = nlohmann::json{{"message_id", res->messageId}}.dump();
            cb(0, out.c_str(), user_data);
        });
    return 0;
}

int32_t ds_qqnt_invoke_onebot11(
    ds_qqnt_handle_t handle,
    const char* action,
    const char* params_json,
    ds_qqnt_result_cb cb,
    void* user_data) {
    if (!handle || !handle->client || !action) {
        setError(handle, "Invalid argument");
        return -1;
    }
    nlohmann::json params = nlohmann::json::object();
    if (params_json && params_json[0] != '\0') {
        params = nlohmann::json::parse(params_json, nullptr, false);
        if (params.is_discarded() || !params.is_object()) {
            setError(handle, "Invalid params_json");
            return -1;
        }
    }
    deepsuki::qqnt::onebot11::OneBot11Config cfg;
    cfg.enableHttp = false;
    cfg.enableWs = false;
    cfg.enableHeartbeats = false;
    auto runner = std::make_shared<deepsuki::qqnt::onebot11::OneBot11Server>(
        handle->loopThread->getLoop(), handle->client, cfg);
    runner->invokeAction(action, params, [runner, cb, user_data](nlohmann::json resp) {
        if (!cb) return;
        const int32_t rc = resp.contains("retcode") ? resp["retcode"].get<int32_t>() : 0;
        const std::string dumped = resp.dump();
        cb(rc, dumped.c_str(), user_data);
    });
    return 0;
}

int32_t ds_qqnt_start_onebot11(ds_qqnt_handle_t handle, const char* config_json) {
    if (!handle || !handle->client) {
        setError(handle, "Invalid handle");
        return -1;
    }
    nlohmann::json cfgJson = nlohmann::json::object();
    if (config_json && config_json[0] != '\0') {
        cfgJson = nlohmann::json::parse(config_json, nullptr, false);
        if (cfgJson.is_discarded() || !cfgJson.is_object()) {
            setError(handle, "Invalid OneBot11 config_json");
            return -1;
        }
    }
    deepsuki::qqnt::onebot11::OneBot11Config cfg;
    if (cfgJson.contains("host") && cfgJson["host"].is_string()) cfg.host = cfgJson["host"].get<std::string>();
    if (cfgJson.contains("http_port") && cfgJson["http_port"].is_number_unsigned()) cfg.httpPort = cfgJson["http_port"].get<uint16_t>();
    if (cfgJson.contains("ws_port") && cfgJson["ws_port"].is_number_unsigned()) cfg.wsPort = cfgJson["ws_port"].get<uint16_t>();
    if (cfgJson.contains("share_port") && cfgJson["share_port"].is_boolean()) cfg.sharePort = cfgJson["share_port"].get<bool>();
    if (cfgJson.contains("access_token") && cfgJson["access_token"].is_string()) cfg.accessToken = cfgJson["access_token"].get<std::string>();
    if (cfgJson.contains("report_self_message")) {
        if (!cfgJson["report_self_message"].is_boolean()) {
            setError(handle, "report_self_message must be a boolean");
            return -1;
        }
        cfg.reportSelfMessage = cfgJson["report_self_message"].get<bool>();
    }

    std::promise<void> p;
    auto f = p.get_future();
    handle->loopThread->getLoop()->runInLoop([handle, cfg = std::move(cfg), &p]() mutable {
        if (handle->ob11) {
            handle->ob11->stop();
            handle->ob11.reset();
        }
        handle->ob11 = std::make_unique<deepsuki::qqnt::onebot11::OneBot11Server>(
            handle->loopThread->getLoop(), handle->client, std::move(cfg));
        handle->ob11->start();
        p.set_value();
    });
    f.wait();
    return 0;
}

void ds_qqnt_stop_onebot11(ds_qqnt_handle_t handle) {
    if (!handle || !handle->loopThread) return;
    std::promise<void> p;
    auto f = p.get_future();
    handle->loopThread->getLoop()->runInLoop([handle, &p]() {
        if (handle->ob11) {
            handle->ob11->stop();
            handle->ob11.reset();
        }
        p.set_value();
    });
    f.wait();
}

int32_t ds_qqnt_start_milky(ds_qqnt_handle_t handle, const char* config_json) {
    if (!handle || !handle->client) {
        setError(handle, "Invalid handle");
        return -1;
    }
    nlohmann::json cfgJson = nlohmann::json::object();
    if (config_json && config_json[0] != '\0') {
        cfgJson = nlohmann::json::parse(config_json, nullptr, false);
        if (cfgJson.is_discarded() || !cfgJson.is_object()) {
            setError(handle, "Invalid Milky config_json");
            return -1;
        }
    }
    deepsuki::qqnt::milky::MilkyConfig cfg;
    if (cfgJson.contains("host") && cfgJson["host"].is_string()) cfg.host = cfgJson["host"].get<std::string>();
    if (cfgJson.contains("port") && cfgJson["port"].is_number_unsigned()) cfg.port = cfgJson["port"].get<uint16_t>();
    if (cfgJson.contains("access_token") && cfgJson["access_token"].is_string()) cfg.accessToken = cfgJson["access_token"].get<std::string>();
    if (cfgJson.contains("report_self_message")) {
        if (!cfgJson["report_self_message"].is_boolean()) {
            setError(handle, "report_self_message must be a boolean");
            return -1;
        }
        cfg.reportSelfMessage = cfgJson["report_self_message"].get<bool>();
    }

    std::promise<void> p;
    auto f = p.get_future();
    handle->loopThread->getLoop()->runInLoop([handle, cfg = std::move(cfg), &p]() mutable {
        if (handle->milky) {
            handle->milky->stop();
            handle->milky.reset();
        }
        handle->milky = std::make_unique<deepsuki::qqnt::milky::MilkyServer>(
            handle->loopThread->getLoop(), handle->client, std::move(cfg));
        handle->milky->start();
        p.set_value();
    });
    f.wait();
    return 0;
}

void ds_qqnt_stop_milky(ds_qqnt_handle_t handle) {
    if (!handle || !handle->loopThread) return;
    std::promise<void> p;
    auto f = p.get_future();
    handle->loopThread->getLoop()->runInLoop([handle, &p]() {
        if (handle->milky) {
            handle->milky->stop();
            handle->milky.reset();
        }
        p.set_value();
    });
    f.wait();
}

const char* ds_qqnt_last_error(ds_qqnt_handle_t handle) {
    if (!handle) {
        return gCreateError.c_str();
    }
    std::lock_guard lock(handle->errorMutex);
    return handle->lastError.c_str();
}

}  // extern "C"
