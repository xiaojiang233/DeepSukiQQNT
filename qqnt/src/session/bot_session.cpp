#include "deepsuki/qqnt/session/bot_session.hpp"

#include "deepsuki/qqnt/session/keystore_file.hpp"
#include "deepsuki/qqnt/highway/frame.hpp"
#include "deepsuki/qqnt/highway/uploader.hpp"
#include "deepsuki/qqnt/net/http_ws_util.hpp"
#include "deepsuki/qqnt/protocol/group_operations.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"
#include "deepsuki/qqnt/wtlogin/login_reply.hpp"
#include "deepsuki/qqnt/wtlogin/trans_emp.hpp"

#include <openssl/crypto.h>
#include <trantor/net/EventLoop.h>

#include <algorithm>
#include <atomic>
#include <future>
#include <mutex>
#include <string_view>
#include <unordered_set>

namespace deepsuki::qqnt::session {
namespace {

bool isSecurityKeyEstablishment(std::string_view command) {
    return command == "trpc.o3.ecdh_access.EcdhAccess.SsoSecureA2Establish" ||
           command == "trpc.o3.ecdh_access.EcdhAccess.SsoEstablishShareKey" ||
           command == "trpc.o3.ecdh_access.EcdhAccess.SsoSecureAccess" ||
           command == "trpc.o3.ecdh_access.EcdhAccess.SsoSecureA2Access";
}

void cleanseBytes(std::vector<std::uint8_t>& v) noexcept {
    if (!v.empty()) {
        OPENSSL_cleanse(v.data(), v.size());
        v.clear();
    }
}

struct SensitiveAttempt {
    wtlogin::TransEmp31Request req;
    std::vector<std::uint8_t> qrSessionSig;

    ~SensitiveAttempt() { clear(); }

    void clear() noexcept {
        cleanseBytes(req.packet);
        OPENSSL_cleanse(req.shareKey.data(), req.shareKey.size());
        OPENSSL_cleanse(req.clientPrivate.data(), req.clientPrivate.size());
        OPENSSL_cleanse(req.randomKey.data(), req.randomKey.size());
        cleanseBytes(qrSessionSig);
    }
};

} // namespace

struct BotSession::Impl : std::enable_shared_from_this<BotSession::Impl> {
    Impl(trantor::EventLoop* loop, BotSessionConfig cfg)
        : loop(loop), config(std::move(cfg)) {
        if (std::ranges::all_of(config.transport.guid, [](std::uint8_t b) { return b == 0; })) {
            if (auto dev = DeviceIdentity::generateRandom(config.deviceName)) {
                store.setDeviceIdentity(*dev);
                config.transport.guid = dev->guid;
            }
        } else {
            DeviceIdentity dev;
            dev.guid = config.transport.guid;
            dev.deviceName = config.deviceName;
            store.setDeviceIdentity(std::move(dev));
        }
        config.transport.profile.deviceName = config.deviceName;
    }

    ~Impl() {
        clearEphemeral();
    }

    trantor::EventLoop* loop;
    BotSessionConfig config;
    BotSessionCallbacks callbacks;

    QrLoginFlow flow;
    SessionStore store;
    mutable std::mutex transportMutex;
    std::shared_ptr<msf::SsoTransport> transport;
    std::unique_ptr<SensitiveAttempt> attempt;

    std::uint64_t generation{0};
    // Generation of the SSO connect currently in flight; 0 means none.
    std::uint64_t loginStartPending{0};
    msf::SsoRequestId activeLoginReqId{0};
    bool hasPollTimer{false};
    trantor::TimerId pollTimer{0};
    bool hasDeadlineTimer{false};
    trantor::TimerId deadlineTimer{0};
    bool hasSsoHeartbeatTimer{false};
    trantor::TimerId ssoHeartbeatTimer{0};
    std::uint64_t activeSsoHeartbeatSec{0};
    bool ssoHeartbeatPending{false};
    unsigned ssoHeartbeatFailures{0};
    bool channelSupported{true};
    bool hasChannelPollTimer{false};
    trantor::TimerId channelPollTimer{0};
    bool channelPollPending{false};
    bool channelPollFailed{false};
    std::unordered_set<std::uint64_t> activeChannelRequestIds;
    std::vector<sign::SecurityChannelRequest> deferredAuthenticatedChannelRequests;
    bool registerWaitingForChannel{false};
    bool registerTriggeredByUser{false};
    bool reconnecting{false};
    std::atomic<bool> reconnectingAtomic{false};
    bool hasReconnectTimer{false};
    trantor::TimerId reconnectTimer{0};
    unsigned reconnectAttempts{0};

    std::atomic<QrLoginState> atomicState{QrLoginState::Idle};
    std::atomic<std::uint64_t> atomicUin{0};
    mutable std::mutex identityMutex;
    std::string cachedUid;
    std::optional<AccountProfile> cachedProfile;

    void clearEphemeral() noexcept {
        if (attempt) {
            attempt->clear();
            attempt.reset();
        }
    }

    void stopLoginTimers() {
        if (hasPollTimer) {
            loop->invalidateTimer(pollTimer);
            hasPollTimer = false;
        }
        if (hasDeadlineTimer) {
            loop->invalidateTimer(deadlineTimer);
            hasDeadlineTimer = false;
        }
    }

    void stopChannelPoll() {
        if (hasChannelPollTimer) {
            loop->invalidateTimer(channelPollTimer);
            hasChannelPollTimer = false;
        }
        channelPollPending = false;
        channelPollFailed = false;
    }

    void stopSsoHeartbeat() {
        if (hasSsoHeartbeatTimer) {
            loop->invalidateTimer(ssoHeartbeatTimer);
            hasSsoHeartbeatTimer = false;
        }
        activeSsoHeartbeatSec = 0;
        ssoHeartbeatPending = false;
        ssoHeartbeatFailures = 0;
        stopChannelPoll();
    }

    void setReconnecting(bool value) {
        reconnecting = value;
        reconnectingAtomic.store(value, std::memory_order_relaxed);
    }

    void stopReconnect() {
        if (hasReconnectTimer) {
            loop->invalidateTimer(reconnectTimer);
            hasReconnectTimer = false;
        }
        setReconnecting(false);
        reconnectAttempts = 0;
    }

    void scheduleReconnect(std::uint64_t gen, const std::string& reason) {
        if (!reconnecting || hasReconnectTimer || gen != generation || !transport ||
            !store.hasCredentials()) return;
        const auto initial = std::max(config.reconnectInitialDelay, std::chrono::milliseconds{1});
        const auto maximum = std::max(config.reconnectMaxDelay, initial);
        auto delay = initial;
        for (unsigned i = 0; i < reconnectAttempts && delay < maximum; ++i) {
            delay = delay > maximum / 2 ? maximum : delay * 2;
        }
        if (reconnectAttempts < 32) ++reconnectAttempts;
        if (callbacks.onReconnect) {
            callbacks.onReconnect(reconnectAttempts, delay, reason);
        }
        const std::weak_ptr<Impl> weak = shared_from_this();
        hasReconnectTimer = true;
        reconnectTimer = loop->runAfter(static_cast<double>(delay.count()) / 1000.0, [weak, gen] {
            auto self = weak.lock();
            if (!self || gen != self->generation || !self->reconnecting) return;
            self->hasReconnectTimer = false;
            self->transport->connect([weak, gen](std::string error) {
                auto current = weak.lock();
                if (!current || gen != current->generation || !current->reconnecting) return;
                // The transport disconnect callback schedules the next attempt on failure.
                if (error.empty()) current->registerSession(gen);
            });
        });
    }

    void cancelActiveLoginRequest() {
        if (activeLoginReqId != 0 && transport) {
            const auto id = activeLoginReqId;
            activeLoginReqId = 0;
            transport->cancelRequest(id);
        }
    }

    void syncSnapshot() {
        atomicState.store(flow.state(), std::memory_order_relaxed);
        atomicUin.store(store.uin(), std::memory_order_relaxed);
        std::lock_guard lock(identityMutex);
        cachedUid = store.uid();
        cachedProfile = store.accountProfile();
    }

    void notifyState(QrLoginState prev) {
        const auto cur = flow.state();
        syncSnapshot();
        if (cur != prev && callbacks.onStateChanged) {
            callbacks.onStateChanged(cur);
        }
    }

    void failLogin(int retcode, std::string message, bool markFlowFailed) {
        deferredAuthenticatedChannelRequests.clear();
        stopLoginTimers();
        cancelActiveLoginRequest();
        clearEphemeral();
        const auto prev = flow.state();
        if (markFlowFailed) {
            if (flow.state() == QrLoginState::Confirmed) {
                (void)flow.loginFailed();
            } else if (flow.state() == QrLoginState::WaitingForScan ||
                       flow.state() == QrLoginState::WaitingForConfirmation) {
                (void)flow.cancel();
            }
        }
        if (transport && !store.hasCredentials()) {
            transport->clearCredentials();
        }
        notifyState(prev);
        if (callbacks.onLoginResult) {
            callbacks.onLoginResult(false, retcode, std::move(message));
        }
    }

    void ensureTransport() {
        std::shared_ptr<msf::SsoTransport> created;
        {
            std::lock_guard lock(transportMutex);
            if (transport) return;
            created = std::make_shared<msf::SsoTransport>(loop, config.transport);
            transport = created;
        }
        const std::weak_ptr<Impl> weak = shared_from_this();
        created->setPushCallback([weak](codec::SsoResponse pkt) {
            if (auto self = weak.lock()) {
                self->handlePush(std::move(pkt));
            }
        });
        created->setDisconnectCallback([weak](std::string reason) {
            if (auto self = weak.lock()) {
                self->handleTransportDisconnect(std::move(reason));
            }
        });
        created->setChannelRequestsCallback([weak](std::vector<sign::SecurityChannelRequest> reqs) {
            if (auto self = weak.lock()) {
                self->relayChannelRequests(self->generation, std::move(reqs));
            }
        });
    }

    void diagnostic(std::string level, std::string message) {
        if (callbacks.onDiagnostic) callbacks.onDiagnostic(std::move(level), std::move(message));
    }

    void relayChannelRequests(std::uint64_t gen, std::vector<sign::SecurityChannelRequest> requests) {
        if (gen != generation || !transport || !channelSupported ||
            config.transport.signUrl.empty()) {
            return;
        }
        const auto state = flow.state();
        const bool authenticated =
            (state == QrLoginState::Authenticated || state == QrLoginState::Online) &&
            store.hasCredentials();
        // The worker can return its key exchange and the associated report together
        // while signing wtlogin.login. Both belong to the authenticated session.
        const bool waitForTickets = !authenticated && std::ranges::any_of(requests, [](const auto& req) {
            return req.id != 0 && isSecurityKeyEstablishment(req.command);
        });
        for (auto& req : requests) {
            if (req.id == 0 || req.command.empty()) {
                continue;
            }
            if (waitForTickets) {
                const auto duplicate = std::find_if(deferredAuthenticatedChannelRequests.begin(),
                    deferredAuthenticatedChannelRequests.end(), [&req](const auto& entry) { return entry.id == req.id; });
                if (duplicate == deferredAuthenticatedChannelRequests.end()) {
                    if (deferredAuthenticatedChannelRequests.size() >= 32) {
                        diagnostic("warn", "待认证安全通道请求过多");
                    } else {
                        deferredAuthenticatedChannelRequests.push_back(std::move(req));
                        diagnostic("info", "安全通道请求等待登录票据");
                    }
                }
                continue;
            }
            if (activeChannelRequestIds.size() >= 256) {
                activeChannelRequestIds.clear();
            }
            if (!activeChannelRequestIds.insert(req.id).second) {
                continue;
            }

            msf::SsoRequestOptions opts;
            opts.command = req.command;
            opts.payload = std::move(req.payload);
            if (authenticated) {
                opts.protocol = codec::ServiceProtocol::Protocol12;
                opts.encrypt = codec::EncryptType::D2Key;
            } else {
                opts.protocol = codec::ServiceProtocol::Protocol13;
                opts.encrypt = codec::EncryptType::Empty;
            }
            opts.signIfWhitelisted = true;

            const std::weak_ptr<Impl> weak = shared_from_this();
            const std::uint64_t reqId = req.id;
            std::string cmd = req.command;
            transport->sendRequest(
                std::move(opts),
                [weak, gen, reqId, cmd = std::move(cmd)](
                    std::expected<codec::SsoResponse, msf::SsoError> resp) mutable {
                    auto self = weak.lock();
                    if (!self || gen != self->generation || !self->transport) {
                        return;
                    }
                    if (!self->channelSupported) {
                        self->activeChannelRequestIds.erase(reqId);
                        self->maybeResumeDeferredRegistration(gen);
                        return;
                    }
                    const bool ok = resp.has_value() && resp->retcode == 0;
                    const bool securityEstablish = isSecurityKeyEstablishment(cmd);
                    const bool securityReport = cmd == "trpc.o3.report.Report.SsoReport";
                    if (securityEstablish || securityReport) {
                        const std::string name = securityEstablish ? "安全通道密钥建立" : "安全通道上报";
                        self->diagnostic(ok ? "info" : "warn", name + (ok ? "请求已响应" : "请求失败"));
                    }
                    std::string label = cmd;
                    if (!ok) {
                        label = resp ? ("sso_ret_" + std::to_string(resp->retcode))
                                     : resp.error().message;
                    }
                    const std::span<const std::uint8_t> payload =
                        ok ? std::span<const std::uint8_t>(resp->payload)
                           : std::span<const std::uint8_t>{};
                    self->transport->completeSecurityChannelRequest(
                        reqId, ok, std::move(label), payload,
                        [weak, gen, reqId](std::expected<sign::SecurityChannelBatch, std::string> next) {
                            auto inner = weak.lock();
                            if (!inner || gen != inner->generation) {
                                return;
                            }
                            inner->activeChannelRequestIds.erase(reqId);
                            if (!next) {
                                inner->diagnostic("warn", "安全通道响应回传失败");
                            } else if (!next->supported) {
                                inner->diagnostic("warn", "签名服务不支持安全通道响应回传");
                                inner->channelSupported = false;
                                inner->stopChannelPoll();
                            } else if (!next->requests.empty()) {
                                inner->relayChannelRequests(gen, std::move(next->requests));
                            }
                            inner->maybeResumeDeferredRegistration(gen);
                        });
                });
        }
    }

    void maybeResumeDeferredRegistration(std::uint64_t gen) {
        if (gen != generation) return;
        if (!registerWaitingForChannel || !activeChannelRequestIds.empty()) return;
        registerWaitingForChannel = false;
        sendRegisterSessionRequest(gen);
    }

    template <typename Fn>
    void syncSecurityChannelThen(std::uint64_t gen, std::string uinOverride, Fn&& onDone) {
        if (!transport || !channelSupported || config.transport.signUrl.empty()) {
            onDone();
            return;
        }
        const std::weak_ptr<Impl> weak = shared_from_this();
        transport->updateSecurityChannelSession(
            std::move(uinOverride), std::chrono::milliseconds{100},
            [weak, gen, onDone = std::forward<Fn>(onDone)](
                std::expected<sign::SecurityChannelBatch, std::string> batch) mutable {
                auto self = weak.lock();
                if (!self || gen != self->generation) {
                    return;
                }
                if (!batch) {
                    self->diagnostic("warn", "安全通道初始化失败，登录流程继续");
                } else if (!batch->supported) {
                    self->diagnostic("warn", "签名服务未提供安全通道接口");
                    self->channelSupported = false;
                    self->stopChannelPoll();
                } else {
                    self->diagnostic("info", "安全通道初始化完成，待处理请求数：" + std::to_string(batch->requests.size()));
                    if (!batch->requests.empty()) self->relayChannelRequests(gen, std::move(batch->requests));
                }
                onDone();
            });
    }

    void startChannelPoll(std::uint64_t gen) {
        stopChannelPoll();
        if (!transport || !channelSupported || config.transport.signUrl.empty()) {
            return;
        }
        const std::weak_ptr<Impl> weak = shared_from_this();
        hasChannelPollTimer = true;
        channelPollTimer = loop->runEvery(15.0, [weak, gen] {
            auto self = weak.lock();
            if (!self || gen != self->generation ||
                self->flow.state() != QrLoginState::Online ||
                !self->transport || !self->channelSupported ||
                self->channelPollPending) {
                return;
            }
            self->channelPollPending = true;
            self->transport->pollSecurityChannelRequests(
                std::chrono::milliseconds{0},
                [weak, gen](std::expected<sign::SecurityChannelBatch, std::string> batch) {
                    auto inner = weak.lock();
                    if (!inner || gen != inner->generation) {
                        return;
                    }
                    inner->channelPollPending = false;
                    if (!batch) {
                        if (!inner->channelPollFailed) inner->diagnostic("warn", "安全通道轮询失败，正在重试");
                        inner->channelPollFailed = true;
                        return;
                    }
                    if (inner->channelPollFailed) inner->diagnostic("info", "安全通道轮询已恢复");
                    inner->channelPollFailed = false;
                    if (!batch->supported) {
                        inner->diagnostic("warn", "签名服务未提供安全通道轮询");
                        inner->channelSupported = false;
                        inner->stopChannelPoll();
                        return;
                    }
                    if (batch && !batch->requests.empty()) {
                        inner->relayChannelRequests(gen, std::move(batch->requests));
                    }
                });
        });
    }

    void handlePush(codec::SsoResponse pkt) {
        if (pkt.command == "trpc.qq_new_tech.status_svc.StatusService.KickNT") {
            auto kick = protocol::parseKickNtNotice(pkt.payload);
            const std::string title = kick ? kick->tipsTitle : "Kicked";
            const std::string info = kick ? kick->tipsInfo : "Session kicked by server";
            if (kick) {
                diagnostic("warn", kick->isSameDevice ? "下线通知的同设备标记：是" : "下线通知的同设备标记：否");
            }
            stopSsoHeartbeat();
            stopReconnect();
            stopLoginTimers();
            clearEphemeral();
            activeChannelRequestIds.clear();
            deferredAuthenticatedChannelRequests.clear();
            ++generation;
            const auto prev = flow.state();
            if (prev == QrLoginState::Online || prev == QrLoginState::Authenticated) {
                if (transport) {
                    transport->sendOneWay({
                        .command = "trpc.qq_new_tech.status_svc.StatusService.UnRegister",
                        .payload = protocol::buildSsoUnregisterRequest(),
                        .protocol = codec::ServiceProtocol::Protocol12,
                        .encrypt = codec::EncryptType::D2Key,
                    });
                }
            }
            flow.reset();
            store.clear();
            if (transport) {
                transport->closeSecurityChannelSession();
                transport->clearCredentials();
            }
            notifyState(prev);
            if (callbacks.onOffline) {
                callbacks.onOffline("kicked", title, info);
            }
            return;
        }
        if (callbacks.onPushPacket) {
            callbacks.onPushPacket(std::move(pkt));
        }
    }

    void handleTransportDisconnect(std::string reason) {
        stopLoginTimers();
        stopSsoHeartbeat();
        clearEphemeral();
        activeLoginReqId = 0;
        activeChannelRequestIds.clear();
        deferredAuthenticatedChannelRequests.clear();
        const auto cur = flow.state();
        if (config.autoReconnect && store.hasCredentials() &&
            (cur == QrLoginState::Online || cur == QrLoginState::Authenticated || reconnecting)) {
            if (hasReconnectTimer) {
                loop->invalidateTimer(reconnectTimer);
                hasReconnectTimer = false;
            }
            ++generation;
            const auto gen = generation;
            flow.reset();
            const auto& creds = store.credentials();
            if (!flow.restoreAuthenticated(creds.a2(), creds.d2(), creds.d2Key())) {
                stopReconnect();
                store.clear();
                if (transport) transport->clearCredentials();
                notifyState(cur);
                if (callbacks.onOffline) callbacks.onOffline("disconnected", "Disconnected", reason);
                return;
            }
            setReconnecting(true);
            notifyState(cur);
            if (cur == QrLoginState::Online && callbacks.onOffline) {
                callbacks.onOffline("disconnected", "Disconnected", reason);
            }
            scheduleReconnect(gen, reason);
            return;
        }
        if (cur == QrLoginState::Online) {
            ++generation;
            flow.reset();
            notifyState(cur);
            if (callbacks.onOffline) {
                callbacks.onOffline("disconnected", "Disconnected", reason);
            }
        } else if (cur == QrLoginState::WaitingForScan ||
                   cur == QrLoginState::WaitingForConfirmation ||
                   cur == QrLoginState::Confirmed ||
                   cur == QrLoginState::Authenticated) {
            ++generation;
            if (cur == QrLoginState::Confirmed) {
                (void)flow.loginFailed();
            } else if (cur == QrLoginState::WaitingForScan ||
                       cur == QrLoginState::WaitingForConfirmation) {
                (void)flow.cancel();
            } else {
                flow.reset();
            }
            notifyState(cur);
            if (callbacks.onLoginResult) {
                callbacks.onLoginResult(false, -1, std::move(reason));
            }
        }
    }

    void startQrLogin() {
        const auto st = flow.state();
        if (loginStartPending != 0 && loginStartPending == generation) {
            // A second click or tab must not abort the SSO connect already in
            // flight; the first attempt will report its own result.
            return;
        }
        if (st == QrLoginState::WaitingForScan || st == QrLoginState::WaitingForConfirmation ||
            st == QrLoginState::Confirmed || st == QrLoginState::Authenticated ||
            st == QrLoginState::Online) {
            if (callbacks.onLoginResult) {
                callbacks.onLoginResult(false, -1, "session: login already active");
            }
            return;
        }
        stopReconnect();
        if (st != QrLoginState::Idle) {
            flow.reset();
        }
        stopLoginTimers();
        stopSsoHeartbeat();
        clearEphemeral();
        store.clear();
        activeChannelRequestIds.clear();
        deferredAuthenticatedChannelRequests.clear();
        channelSupported = true;
        registerTriggeredByUser = true;
        const std::uint64_t gen = ++generation;
        loginStartPending = gen;
        ensureTransport();
        transport->clearCredentials();

        const std::weak_ptr<Impl> weak = shared_from_this();
        transport->connect([weak, gen](std::string err) {
            auto self = weak.lock();
            if (!self || gen != self->generation) return;
            self->loginStartPending = 0;
            if (!err.empty()) {
                self->failLogin(-1, "msf connect failed: " + err, false);
                return;
            }
            self->syncSecurityChannelThen(gen, "0", [weak, gen] {
                if (auto ready = weak.lock()) {
                    ready->requestQrCode(gen);
                }
            });
        });
    }

    void requestQrCode(std::uint64_t gen) {
        if (gen != generation) return;
        auto req = wtlogin::buildTransEmp31(config.transport.profile, store.device().guid);
        if (!req) {
            failLogin(-1, req.error(), false);
            return;
        }
        attempt = std::make_unique<SensitiveAttempt>();
        attempt->req = std::move(*req);

        msf::SsoRequestOptions opts;
        opts.command = "wtlogin.trans_emp";
        opts.payload = attempt->req.packet;
        opts.protocol = codec::ServiceProtocol::Protocol12;
        opts.encrypt = codec::EncryptType::Empty;

        const std::weak_ptr<Impl> weak = shared_from_this();
        activeLoginReqId = transport->sendRequest(
            std::move(opts),
            [weak, gen](std::expected<codec::SsoResponse, msf::SsoError> resp) {
                auto self = weak.lock();
                if (!self || gen != self->generation) return;
                self->activeLoginReqId = 0;
                if (!resp) {
                    self->failLogin(-1, resp.error().message, false);
                    return;
                }
                if (resp->retcode != 0) {
                    self->failLogin(resp->retcode,
                                    "trans_emp 0x31 rejected: " + resp->extra, false);
                    return;
                }
                auto qr = wtlogin::parseTransEmpReply(
                    resp->payload, self->attempt->req.clientPrivate,
                    self->config.transport.profile.wtloginServerPublicKey);
                if (!qr) {
                    self->failLogin(-1, qr.error(), false);
                    return;
                }
                if (qr->command != 0x31 || qr->retcode != 0 ||
                    qr->qrUrl.empty() || qr->sig.empty()) {
                    self->failLogin(qr->retcode, "trans_emp 0x31 invalid QR response", false);
                    return;
                }
                std::vector<std::uint8_t> pngImage;
                for (const auto& tlv : qr->tlvs) {
                    if (tlv.tag == 0x17) {
                        pngImage = tlv.value;
                        break;
                    }
                }
                self->attempt->qrSessionSig = std::move(qr->sig);

                const auto prev = self->flow.state();
                const auto now = QrLoginFlow::Clock::now();
                auto started = self->flow.start(now, self->config.qrLifetime,
                                                self->config.qrPollInterval);
                if (!started) {
                    self->failLogin(-1, "session: invalid QR flow configuration", false);
                    return;
                }
                self->notifyState(prev);
                self->armDeadlineWatchdog(gen);
                if (self->callbacks.onQrCode) {
                    self->callbacks.onQrCode(std::move(pngImage), std::move(qr->qrUrl));
                }
                self->scheduleNextPoll(gen);
            });
    }

    void armDeadlineWatchdog(std::uint64_t gen) {
        if (hasDeadlineTimer) {
            loop->invalidateTimer(deadlineTimer);
            hasDeadlineTimer = false;
        }
        const auto dl = flow.deadline();
        if (!dl) return;
        const auto now = QrLoginFlow::Clock::now();
        const double delaySec = std::max(
            0.01,
            std::chrono::duration<double>(*dl - now).count() + 0.01);
        const std::weak_ptr<Impl> weak = shared_from_this();
        hasDeadlineTimer = true;
        deadlineTimer = loop->runAfter(delaySec, [weak, gen] {
            auto self = weak.lock();
            if (!self || gen != self->generation) return;
            self->hasDeadlineTimer = false;
            const auto prev = self->flow.state();
            self->flow.advance(QrLoginFlow::Clock::now());
            if (self->flow.state() == QrLoginState::Expired) {
                self->stopLoginTimers();
                self->cancelActiveLoginRequest();
                self->clearEphemeral();
                self->notifyState(prev);
                if (self->callbacks.onLoginResult) {
                    self->callbacks.onLoginResult(false, -1, "QR code expired");
                }
            }
        });
    }

    void scheduleNextPoll(std::uint64_t gen) {
        if (gen != generation) return;
        if (hasPollTimer) {
            loop->invalidateTimer(pollTimer);
            hasPollTimer = false;
        }
        const auto nextAt = flow.nextPollAt();
        if (!nextAt) return;
        const auto now = QrLoginFlow::Clock::now();
        const double delaySec = *nextAt <= now
                                    ? 0.0
                                    : std::chrono::duration<double>(*nextAt - now).count();
        const std::weak_ptr<Impl> weak = shared_from_this();
        hasPollTimer = true;
        pollTimer = loop->runAfter(delaySec, [weak, gen] {
            auto self = weak.lock();
            if (!self || gen != self->generation) return;
            self->hasPollTimer = false;
            self->executePoll(gen);
        });
    }

    void executePoll(std::uint64_t gen) {
        if (gen != generation || !attempt) return;
        const auto prev = flow.state();
        const auto now = QrLoginFlow::Clock::now();
        flow.advance(now);
        if (flow.state() == QrLoginState::Expired) {
            failLogin(-1, "QR code expired", false);
            return;
        }
        const auto token = flow.beginPoll(now);
        if (!token) {
            if (flow.nextPollAt()) {
                scheduleNextPoll(gen);
            }
            return;
        }
        auto pollPkt = wtlogin::buildTransEmp12(
            config.transport.profile, attempt->req, attempt->qrSessionSig);
        if (!pollPkt) {
            failLogin(-1, pollPkt.error(), true);
            return;
        }

        msf::SsoRequestOptions opts;
        opts.command = "wtlogin.trans_emp";
        opts.payload = std::move(*pollPkt);
        opts.protocol = codec::ServiceProtocol::Protocol12;
        opts.encrypt = codec::EncryptType::Empty;

        const std::weak_ptr<Impl> weak = shared_from_this();
        const auto pollToken = *token;
        activeLoginReqId = transport->sendRequest(
            std::move(opts),
            [weak, gen, pollToken, prev](
                std::expected<codec::SsoResponse, msf::SsoError> resp) {
                auto self = weak.lock();
                if (!self || gen != self->generation || !self->attempt) return;
                self->activeLoginReqId = 0;
                const bool timedOut = !resp && resp.error().kind == msf::SsoError::Kind::Timeout;
                if (!resp && !timedOut) {
                    if (resp.error().kind == msf::SsoError::Kind::Cancelled) return;
                    self->failLogin(-1, resp.error().message, true);
                    return;
                }
                wtlogin::QrPollResult pollResult;
                if (resp) {
                    if (resp->retcode != 0) {
                        self->failLogin(resp->retcode,
                                        "trans_emp 0x12 rejected: " + resp->extra, true);
                        return;
                    }
                    auto code2d = wtlogin::decryptTransEmpCode2d(
                        resp->payload, self->attempt->req.clientPrivate,
                        self->config.transport.profile.wtloginServerPublicKey);
                    if (!code2d) {
                        self->failLogin(-1, code2d.error(), true);
                        return;
                    }
                    auto parsed = wtlogin::parseTransEmp12Code2d(
                        *code2d, self->config.transport.profile.appId);
                    cleanseBytes(*code2d);
                    if (!parsed) {
                        self->failLogin(-1, parsed.error(), true);
                        return;
                    }
                    pollResult = std::move(*parsed);
                }

                const auto stateBeforeComplete = self->flow.state();
                const auto completedAt = QrLoginFlow::Clock::now();
                auto completed = timedOut
                    ? self->flow.completePoll(pollToken, QrPollStatus::NoResponse, completedAt)
                    : self->flow.completePoll(pollToken, pollResult, completedAt);
                if (!completed) {
                    if (completed.error() == QrLoginError::Expired) {
                        self->stopLoginTimers();
                        self->clearEphemeral();
                        self->notifyState(stateBeforeComplete);
                        if (self->callbacks.onLoginResult) {
                            self->callbacks.onLoginResult(false, -1, "QR code expired");
                        }
                    } else if (completed.error() != QrLoginError::StalePoll) {
                        self->failLogin(-1, "QR poll status invalid", true);
                    }
                    return;
                }

                self->notifyState(stateBeforeComplete);
                switch (self->flow.state()) {
                    case QrLoginState::WaitingForScan:
                    case QrLoginState::WaitingForConfirmation:
                        if (timedOut) self->diagnostic("warn", "二维码状态查询超时，将继续轮询同一张二维码");
                        self->scheduleNextPoll(gen);
                        break;
                    case QrLoginState::Confirmed:
                        self->stopLoginTimers();
                        if (pollResult.confirmation) {
                            self->exchangeTickets(gen, *pollResult.confirmation);
                        } else {
                            self->failLogin(-1, "missing QR confirmation payload", true);
                        }
                        break;
                    case QrLoginState::Expired:
                        self->stopLoginTimers();
                        self->clearEphemeral();
                        if (self->callbacks.onLoginResult) {
                            self->callbacks.onLoginResult(false, -1, "QR code expired");
                        }
                        break;
                    case QrLoginState::Cancelled:
                        self->stopLoginTimers();
                        self->clearEphemeral();
                        if (self->callbacks.onLoginResult) {
                            self->callbacks.onLoginResult(false, -1, "QR code cancelled");
                        }
                        break;
                    case QrLoginState::Failed:
                        self->stopLoginTimers();
                        self->clearEphemeral();
                        if (self->callbacks.onLoginResult) {
                            self->callbacks.onLoginResult(false, -1, "QR code rejected");
                        }
                        break;
                    default:
                        break;
                }
            });
        (void)prev;
    }

    void exchangeTickets(std::uint64_t gen, const wtlogin::QrPollResult::Confirmation& conf) {
        if (gen != generation || !attempt || conf.tlv1e.size() != 16) {
            failLogin(-1, "invalid confirmation state", true);
            return;
        }
        std::array<std::uint8_t, 16> tgtgtKey{};
        std::copy_n(conf.tlv1e.data(), 16, tgtgtKey.begin());
        const std::uint64_t confirmedUin = conf.uin;

        auto login09 = wtlogin::buildQrLogin09FromConfirmation(
            config.transport.profile, attempt->req, store.device().guid, conf);
        if (!login09) {
            OPENSSL_cleanse(tgtgtKey.data(), tgtgtKey.size());
            failLogin(-1, login09.error(), true);
            return;
        }

        // The outer ServiceFrame carries the confirmed UIN even though EncryptEmpty is used.
        transport->setIdentity(confirmedUin, "");

        msf::SsoRequestOptions opts;
        opts.command = "wtlogin.login";
        opts.payload = std::move(*login09);
        opts.protocol = codec::ServiceProtocol::Protocol12;
        opts.encrypt = codec::EncryptType::Empty;

        const std::weak_ptr<Impl> weak = shared_from_this();
        activeLoginReqId = transport->sendRequest(
            std::move(opts),
            [weak, gen, confirmedUin, tgtgtKey](
                std::expected<codec::SsoResponse, msf::SsoError> resp) mutable {
                struct KeyGuard {
                    std::array<std::uint8_t, 16>& k;
                    ~KeyGuard() { OPENSSL_cleanse(k.data(), k.size()); }
                } guard{tgtgtKey};

                auto self = weak.lock();
                if (!self || gen != self->generation || !self->attempt) return;
                self->activeLoginReqId = 0;

                if (!resp) {
                    if (resp.error().kind == msf::SsoError::Kind::Cancelled) return;
                    self->failLogin(-1, resp.error().message, true);
                    return;
                }
                if (resp->retcode != 0) {
                    self->failLogin(resp->retcode,
                                    "wtlogin.login SSO error: " + resp->extra, true);
                    return;
                }

                auto plain = wtlogin::decryptLogin09Reply(resp->payload, self->attempt->req);
                if (!plain) {
                    self->failLogin(-1, plain.error(), true);
                    return;
                }
                struct PlainGuard {
                    std::vector<std::uint8_t>& buf;
                    ~PlainGuard() { cleanseBytes(buf); }
                } plainGuard{*plain};

                auto parsed = wtlogin::parseLogin09Payload(*plain);
                if (!parsed) {
                    self->failLogin(-1, parsed.error(), true);
                    return;
                }
                if (parsed->retcode != 0) {
                    std::string errMsg = "wtlogin.login failed (code " +
                                         std::to_string(parsed->retcode) + ")";
                    if (auto failure = wtlogin::parseLogin09Failure(*plain);
                        failure && failure->errorInfo) {
                        errMsg = failure->errorInfo->title + ": " +
                                 failure->errorInfo->message;
                    }
                    self->failLogin(parsed->retcode, std::move(errMsg), true);
                    return;
                }

                const auto prev = self->flow.state();
                if (!importLogin09Session(*parsed, confirmedUin, self->store, tgtgtKey)) {
                    self->failLogin(-1, "incomplete or invalid ticket bundle", true);
                    return;
                }
                const auto& creds = self->store.credentials();
                if (!self->flow.loginSucceeded(creds.a2(), creds.d2(), creds.d2Key())) {
                    self->store.clear();
                    self->failLogin(-1, "failed to commit credentials into flow", true);
                    return;
                }

                self->clearEphemeral();
                std::array<std::uint8_t, 16> d2KeyArr{};
                std::copy_n(creds.d2Key().data(), 16, d2KeyArr.begin());
                self->transport->setCredentials(
                    self->store.uin(), self->store.uid(),
                    creds.a2(), creds.d2(), d2KeyArr);
                OPENSSL_cleanse(d2KeyArr.data(), d2KeyArr.size());

                self->notifyState(prev);
                self->registerSession(gen);
            });
    }

    void startWithCredentials(std::uint64_t uin, std::string uid,
                              std::span<const std::uint8_t> a2,
                              std::span<const std::uint8_t> d2,
                              std::span<const std::uint8_t, 16> d2Key) {
        const auto st = flow.state();
        if (st == QrLoginState::WaitingForScan || st == QrLoginState::WaitingForConfirmation ||
            st == QrLoginState::Confirmed || st == QrLoginState::Authenticated ||
            st == QrLoginState::Online) {
            if (callbacks.onLoginResult) {
                callbacks.onLoginResult(false, -1, "session: already active");
            }
            return;
        }
        if (uin == 0) {
            if (callbacks.onLoginResult) {
                callbacks.onLoginResult(false, -1, "session: invalid UIN");
            }
            return;
        }
        stopReconnect();
        if (st != QrLoginState::Idle) {
            flow.reset();
        }
        stopLoginTimers();
        stopSsoHeartbeat();
        clearEphemeral();
        store.clear();
        activeChannelRequestIds.clear();
        deferredAuthenticatedChannelRequests.clear();
        channelSupported = true;
        registerTriggeredByUser = false;

        if (!store.replaceCoreTickets(a2, d2, d2Key)) {
            if (callbacks.onLoginResult) {
                callbacks.onLoginResult(false, -1, "session: invalid tickets");
            }
            return;
        }
        store.setIdentity(uin, std::move(uid));
        const auto prev = flow.state();
        if (!flow.restoreAuthenticated(a2, d2, d2Key)) {
            store.clear();
            if (callbacks.onLoginResult) {
                callbacks.onLoginResult(false, -1, "session: could not enter Authenticated");
            }
            return;
        }

        const std::uint64_t gen = ++generation;
        ensureTransport();
        const auto& creds = store.credentials();
        std::array<std::uint8_t, 16> d2KeyArr{};
        std::copy_n(creds.d2Key().data(), 16, d2KeyArr.begin());
        transport->setCredentials(store.uin(), store.uid(), creds.a2(), creds.d2(), d2KeyArr);
        OPENSSL_cleanse(d2KeyArr.data(), d2KeyArr.size());

        notifyState(prev);

        const std::weak_ptr<Impl> weak = shared_from_this();
        transport->connect([weak, gen](std::string err) {
            auto self = weak.lock();
            if (!self || gen != self->generation) return;
            if (!err.empty()) {
                self->handleTransportDisconnect("msf connect failed: " + err);
                return;
            }
            self->registerSession(gen);
        });
    }

    void registerSession(std::uint64_t gen) {
        if (gen != generation || flow.state() != QrLoginState::Authenticated || !transport) {
            return;
        }
        registerWaitingForChannel = false;
        if (!deferredAuthenticatedChannelRequests.empty()) {
            auto pending = std::move(deferredAuthenticatedChannelRequests);
            deferredAuthenticatedChannelRequests.clear();
            relayChannelRequests(gen, std::move(pending));
        }
        const std::weak_ptr<Impl> weak = shared_from_this();
        syncSecurityChannelThen(gen, std::to_string(store.uin()), [weak, gen] {
            if (auto self = weak.lock()) {
                self->sendRegisterSessionRequest(gen);
            }
        });
    }

    void sendRegisterSessionRequest(std::uint64_t gen) {
        if (gen != generation || flow.state() != QrLoginState::Authenticated || !transport) {
            return;
        }
        if (channelSupported && !activeChannelRequestIds.empty()) {
            if (!registerWaitingForChannel) {
                registerWaitingForChannel = true;
                diagnostic("info", "等待安全通道建立完成后再注册上线");
            }
            return;
        }
        registerWaitingForChannel = false;
        msf::SsoRequestOptions opts;
        opts.command = "trpc.msg.register_proxy.RegisterProxy.SsoInfoSync";
        opts.payload = protocol::buildSsoInfoSyncRequest(
            config.transport.profile, store.device(), 0, registerTriggeredByUser && !reconnecting);
        opts.protocol = codec::ServiceProtocol::Protocol12;
        opts.encrypt = codec::EncryptType::D2Key;

        const std::weak_ptr<Impl> weak = shared_from_this();
        activeLoginReqId = transport->sendRequest(
            std::move(opts),
            [weak, gen](std::expected<codec::SsoResponse, msf::SsoError> resp) {
                auto self = weak.lock();
                if (!self || gen != self->generation) return;
                self->activeLoginReqId = 0;
                if (!resp && self->config.autoReconnect && self->store.hasCredentials() &&
                    (resp.error().kind == msf::SsoError::Kind::Transport ||
                     resp.error().kind == msf::SsoError::Kind::NotConnected ||
                     resp.error().kind == msf::SsoError::Kind::Timeout)) {
                    self->setReconnecting(true);
                    if (resp.error().kind == msf::SsoError::Kind::NotConnected) {
                        self->handleTransportDisconnect(resp.error().message);
                    } else {
                        self->transport->disconnect();
                    }
                    return;
                }
                if (self->reconnecting &&
                    (!resp || resp->retcode != 0 ||
                     !protocol::parseSsoInfoSyncResponse(resp->payload).value_or(
                         protocol::SsoInfoSyncResult{}).registered)) {
                    if (!resp && resp.error().kind == msf::SsoError::Kind::Cancelled) return;
                    if (!resp && resp.error().kind == msf::SsoError::Kind::NotConnected) {
                        self->handleTransportDisconnect(resp.error().message);
                    } else {
                        self->transport->disconnect();
                    }
                    return;
                }
                // Must remain in Authenticated (never Online) if registration fails.
                if (!resp) {
                    if (resp.error().kind == msf::SsoError::Kind::Cancelled) return;
                    if (self->callbacks.onLoginResult) {
                        self->callbacks.onLoginResult(false, -1,
                                                      "registration failed: " + resp.error().message);
                    }
                    return;
                }
                if (resp->retcode != 0) {
                    if (self->callbacks.onLoginResult) {
                        self->callbacks.onLoginResult(false, resp->retcode,
                                                      "registration SSO error: " + resp->extra);
                    }
                    return;
                }
                auto parsed = protocol::parseSsoInfoSyncResponse(resp->payload);
                if (!parsed) {
                    if (self->callbacks.onLoginResult) {
                        self->callbacks.onLoginResult(false, -1, parsed.error());
                    }
                    return;
                }
                if (!parsed->registered) {
                    if (self->callbacks.onLoginResult) {
                        self->callbacks.onLoginResult(
                            false, -1, "registration rejected: " + parsed->message);
                    }
                    return;
                }

                const auto prev = self->flow.state();
                if (!self->flow.registrationSucceeded()) {
                    return;
                }
                self->registerTriggeredByUser = false;
                self->stopReconnect();
                self->notifyState(prev);
                self->startSsoHeartbeat(gen);
                if (self->callbacks.onLoginResult) {
                    self->callbacks.onLoginResult(true, 0, parsed->message);
                }
                if (self->callbacks.onOnline) {
                    self->callbacks.onOnline();
                }
            });
    }

    void scheduleSsoHeartbeatTimer(std::uint64_t gen, std::uint64_t intervalSec) {
        if (hasSsoHeartbeatTimer) {
            loop->invalidateTimer(ssoHeartbeatTimer);
            hasSsoHeartbeatTimer = false;
        }
        activeSsoHeartbeatSec = intervalSec;
        if (intervalSec == 0) {
            return;
        }
        const std::weak_ptr<Impl> weak = shared_from_this();
        hasSsoHeartbeatTimer = true;
        ssoHeartbeatTimer = loop->runEvery(static_cast<double>(intervalSec), [weak, gen] {
            auto self = weak.lock();
            if (!self || gen != self->generation ||
                self->flow.state() != QrLoginState::Online) {
                return;
            }
            self->sendSsoHeartbeatOnce();
        });
    }

    void startSsoHeartbeat(std::uint64_t gen) {
        stopSsoHeartbeat();
        startChannelPoll(gen);
        if (!config.transport.profile.usesSsoHeartbeat) return;
        sendSsoHeartbeatOnce();
        if (config.ssoHeartbeatInterval.count() <= 0) {
            return;
        }
        scheduleSsoHeartbeatTimer(
            gen, static_cast<std::uint64_t>(config.ssoHeartbeatInterval.count()));
    }

    void sendSsoHeartbeatOnce() {
        if (!transport || flow.state() != QrLoginState::Online || ssoHeartbeatPending) return;
        msf::SsoRequestOptions opts;
        opts.command = "trpc.qq_new_tech.status_svc.StatusService.SsoHeartBeat";
        opts.payload = protocol::buildSsoHeartBeatRequest();
        opts.protocol = codec::ServiceProtocol::Protocol12;
        opts.encrypt = codec::EncryptType::D2Key;
        ssoHeartbeatPending = true;
        const auto gen = generation;
        const std::weak_ptr<Impl> weak = shared_from_this();
        transport->sendRequest(std::move(opts), [weak, gen](auto resp) {
            auto self = weak.lock();
            if (!self || gen != self->generation || self->flow.state() != QrLoginState::Online) return;
            self->ssoHeartbeatPending = false;
            if (resp && resp->retcode == 0) {
                if (auto hbInterval = protocol::parseSsoHeartBeatResponse(resp->payload)) {
                    self->ssoHeartbeatFailures = 0;
                    if (*hbInterval > 0 && self->config.ssoHeartbeatInterval.count() > 0) {
                        const auto adapted = std::clamp<std::uint64_t>(*hbInterval, 15, 600);
                        if (adapted != self->activeSsoHeartbeatSec) {
                            self->scheduleSsoHeartbeatTimer(gen, adapted);
                        }
                    }
                    return;
                }
            }
            if (!resp && resp.error().kind == msf::SsoError::Kind::Cancelled) return;
            ++self->ssoHeartbeatFailures;
            self->diagnostic("warn", "会话心跳失败，连续次数：" + std::to_string(self->ssoHeartbeatFailures));
            if (self->ssoHeartbeatFailures >= 2) self->transport->disconnect();
        });
    }

    void cancel() {
        deferredAuthenticatedChannelRequests.clear();
        const bool wasReconnecting = reconnecting;
        stopReconnect();
        ++generation;
        stopLoginTimers();
        cancelActiveLoginRequest();
        clearEphemeral();
        const auto prev = flow.state();
        if (wasReconnecting) {
            flow.reset();
            store.clear();
            if (transport) {
                transport->clearCredentials();
                transport->disconnect();
            }
            notifyState(prev);
            return;
        }
        if (prev == QrLoginState::WaitingForScan ||
            prev == QrLoginState::WaitingForConfirmation ||
            prev == QrLoginState::Confirmed) {
            (void)flow.cancel();
            if (transport && !store.hasCredentials()) {
                transport->clearCredentials();
            }
            notifyState(prev);
            if (callbacks.onLoginResult) {
                callbacks.onLoginResult(false, -1, "login cancelled");
            }
        }
    }

    void logout(std::function<void()> after) {
        stopReconnect();
        ++generation;
        stopLoginTimers();
        stopSsoHeartbeat();
        cancelActiveLoginRequest();
        clearEphemeral();
        activeChannelRequestIds.clear();
        deferredAuthenticatedChannelRequests.clear();
        const auto prev = flow.state();
        auto done = std::make_shared<std::function<void()>>(std::move(after));
        auto finish = [done] {
            if (!done || !*done) return;
            auto fn = std::move(*done);
            *done = nullptr;
            fn();
        };

        auto finishLogout = [this, prev, finish](std::string msg) {
            flow.reset();
            store.clear();
            if (transport) {
                transport->clearCredentials();
                transport->disconnect();
                transport->closeSecurityChannelSession();
            }
            notifyState(prev);
            if (prev == QrLoginState::Online && callbacks.onOffline) {
                callbacks.onOffline("logout", "Logout", std::move(msg));
            }
            finish();
        };

        if (prev == QrLoginState::Online && transport) {
            const std::weak_ptr<Impl> weak = shared_from_this();
            const std::uint64_t logoutGen = generation;
            msf::SsoRequestOptions opts;
            opts.command = "trpc.qq_new_tech.status_svc.StatusService.UnRegister";
            opts.payload = protocol::buildSsoUnregisterRequest();
            opts.protocol = codec::ServiceProtocol::Protocol12;
            opts.encrypt = codec::EncryptType::D2Key;
            opts.timeout = std::chrono::seconds{5};
            transport->sendRequest(
                std::move(opts),
                [weak, logoutGen, prev, finish](std::expected<codec::SsoResponse, msf::SsoError> resp) {
                    auto self = weak.lock();
                    if (!self || self->generation != logoutGen) return;
                    std::string msg = "logout";
                    if (resp && resp->retcode == 0) {
                        if (auto r = protocol::parseSsoUnregisterResponse(resp->payload)) {
                            msg = *r;
                        }
                    }
                    self->flow.reset();
                    self->store.clear();
                    if (self->transport) {
                        self->transport->clearCredentials();
                        self->transport->disconnect();
                        self->transport->closeSecurityChannelSession();
                    }
                    self->notifyState(prev);
                    if (self->callbacks.onOffline) {
                        self->callbacks.onOffline("logout", "Logout", std::move(msg));
                    }
                    finish();
                });
            return;
        }
        finishLogout("disconnected");
    }

    void shutdown() {
        stopReconnect();
        ++generation;
        stopLoginTimers();
        stopSsoHeartbeat();
        activeLoginReqId = 0;
        activeChannelRequestIds.clear();
        callbacks = {};
        clearEphemeral();
        flow.reset();
        store.clear();
        std::shared_ptr<msf::SsoTransport> tp;
        {
            std::lock_guard lock(transportMutex);
            tp = std::move(transport);
        }
        if (tp) {
            tp->disconnect();
            tp.reset();
        }
        syncSnapshot();
    }
};

BotSession::BotSession(trantor::EventLoop* loop, BotSessionConfig config)
    : impl_(std::make_shared<Impl>(loop, std::move(config))) {
    impl_->ensureTransport();
}

BotSession::~BotSession() {
    auto impl = std::move(impl_);
    if (impl->loop->isInLoopThread()) {
        impl->shutdown();
        return;
    }
    std::promise<void> finished;
    auto done = finished.get_future();
    impl->loop->runInLoop([impl, &finished] {
        impl->shutdown();
        impl->loop->queueInLoop([impl, &finished] { finished.set_value(); });
    });
    done.wait();
}

void BotSession::setCallbacks(BotSessionCallbacks callbacks) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, callbacks = std::move(callbacks)]() mutable {
        impl->callbacks = std::move(callbacks);
    });
}

void BotSession::setDeviceIdentity(DeviceIdentity device) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, device = std::move(device)]() mutable {
        impl->config.transport.guid = device.guid;
        impl->config.transport.profile.deviceName = device.deviceName;
        if (impl->transport) {
            impl->transport->setDeviceGuid(impl->config.transport.guid);
        }
        impl->store.setDeviceIdentity(std::move(device));
    });
}

void BotSession::startQrLogin() {
    auto impl = impl_;
    impl->loop->runInLoop([impl] { impl->startQrLogin(); });
}

void BotSession::startWithCredentials(std::uint64_t uin, std::string uid,
                                      std::span<const std::uint8_t> a2,
                                      std::span<const std::uint8_t> d2,
                                      std::span<const std::uint8_t, 16> d2Key) {
    std::vector<std::uint8_t> a2Copy(a2.begin(), a2.end());
    std::vector<std::uint8_t> d2Copy(d2.begin(), d2.end());
    std::array<std::uint8_t, 16> keyCopy{};
    std::copy(d2Key.begin(), d2Key.end(), keyCopy.begin());

    auto impl = impl_;
    impl->loop->runInLoop([impl, uin, uid = std::move(uid),
                           a2Copy = std::move(a2Copy),
                           d2Copy = std::move(d2Copy),
                           keyCopy]() mutable {
        impl->startWithCredentials(uin, std::move(uid), a2Copy, d2Copy, keyCopy);
        if (!a2Copy.empty()) OPENSSL_cleanse(a2Copy.data(), a2Copy.size());
        if (!d2Copy.empty()) OPENSSL_cleanse(d2Copy.data(), d2Copy.size());
        OPENSSL_cleanse(keyCopy.data(), keyCopy.size());
    });
}

void BotSession::retryRegistration() {
    auto impl = impl_;
    impl->loop->runInLoop([impl] {
        impl->registerSession(impl->generation);
    });
}

void BotSession::cancel() {
    auto impl = impl_;
    impl->loop->runInLoop([impl] { impl->cancel(); });
}

void BotSession::logout(std::function<void()> after) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, after = std::move(after)]() mutable { impl->logout(std::move(after)); });
}

msf::SsoRequestId BotSession::sendSsoRequest(msf::SsoRequestOptions options,
                                             msf::SsoResponseCallback callback) {
    auto impl = impl_;
    std::shared_ptr<msf::SsoTransport> tp;
    {
        std::lock_guard lock(impl->transportMutex);
        tp = impl->transport;
    }
    if (!tp) {
        if (callback) {
            impl->loop->runInLoop([cb = std::move(callback)]() mutable {
                cb(std::unexpected(msf::SsoError{
                    msf::SsoError::Kind::NotConnected, "session: not connected"}));
            });
        }
        return 0;
    }
    return tp->sendRequest(std::move(options), std::move(callback));
}

void BotSession::sendSsoOneWay(msf::SsoRequestOptions options) {
    auto impl = impl_;
    std::shared_ptr<msf::SsoTransport> tp;
    {
        std::lock_guard lock(impl->transportMutex);
        tp = impl->transport;
    }
    if (tp) {
        tp->sendOneWay(std::move(options));
    }
}

void BotSession::cancelSsoRequest(msf::SsoRequestId id) {
    if (id == 0) return;
    auto impl = impl_;
    std::shared_ptr<msf::SsoTransport> tp;
    {
        std::lock_guard lock(impl->transportMutex);
        tp = impl->transport;
    }
    if (tp) {
        tp->cancelRequest(id);
    }
}

void BotSession::sendHighwaySessionRequest(msf::SsoResponseCallback callback) {
    auto impl = impl_;
    auto invokeOnLoop = [impl, cb = std::move(callback)]() mutable {
        if (impl->atomicState.load(std::memory_order_relaxed) != QrLoginState::Online ||
            !impl->store.hasCredentials()) {
            if (cb) {
                cb(std::unexpected(msf::SsoError{
                    msf::SsoError::Kind::MissingCredentials, "session: not online or missing A2"}));
            }
            return;
        }
        std::shared_ptr<msf::SsoTransport> tp;
        {
            std::lock_guard lock(impl->transportMutex);
            tp = impl->transport;
        }
        if (!tp) {
            if (cb) {
                cb(std::unexpected(msf::SsoError{
                    msf::SsoError::Kind::NotConnected, "session: not connected"}));
            }
            return;
        }
        msf::SsoRequestOptions opts;
        opts.command = "HttpConn.0x6ff_501";
        opts.payload = protocol::buildHighwaySessionReq(impl->store.credentials().a2());
        opts.protocol = codec::ServiceProtocol::Protocol12;
        opts.encrypt = codec::EncryptType::D2Key;
        opts.signIfWhitelisted = false;
        (void)tp->sendRequest(std::move(opts), std::move(cb));
    };

    if (impl->loop->isInLoopThread()) {
        invokeOnLoop();
    } else {
        impl->loop->runInLoop(std::move(invokeOnLoop));
    }
}

QrLoginState BotSession::state() const noexcept {
    return impl_->atomicState.load(std::memory_order_relaxed);
}

bool BotSession::isAuthenticated() const noexcept {
    const auto s = state();
    return s == QrLoginState::Authenticated || s == QrLoginState::Online;
}

bool BotSession::isOnline() const noexcept {
    return state() == QrLoginState::Online;
}

bool BotSession::isReconnecting() const noexcept {
    return impl_->reconnectingAtomic.load(std::memory_order_relaxed);
}

std::uint64_t BotSession::uin() const noexcept {
    return impl_->atomicUin.load(std::memory_order_relaxed);
}

std::string BotSession::uid() const {
    std::lock_guard lock(impl_->identityMutex);
    return impl_->cachedUid;
}

std::optional<AccountProfile> BotSession::accountProfile() const {
    std::lock_guard lock(impl_->identityMutex);
    return impl_->cachedProfile;
}

void BotSession::setAccountProfile(AccountProfile profile) {
    auto impl = impl_;
    auto apply = [impl, profile = std::move(profile)]() mutable {
        impl->store.setAccountProfile(std::move(profile));
        std::lock_guard lock(impl->identityMutex);
        impl->cachedProfile = impl->store.accountProfile();
    };
    if (impl->loop->isInLoopThread()) {
        apply();
    } else {
        impl->loop->runInLoop(std::move(apply));
    }
}

const platform::ClientProfile& BotSession::clientProfile() const noexcept {
    return impl_->config.transport.profile;
}

trantor::EventLoop* BotSession::eventLoop() const noexcept {
    return impl_->loop;
}

void BotSession::saveKeystore(
    std::string path,
    std::function<void(std::expected<void, std::string>)> callback) {
    auto impl = impl_;
    auto run = [impl, path = std::move(path), callback = std::move(callback)]() mutable {
        std::expected<void, std::string> result = std::unexpected(std::string("no credentials to save"));
        if (impl->store.hasCredentials() && impl->store.uin() != 0 && !impl->store.uid().empty()) {
            KeystoreSnapshot snap;
            snap.uin = impl->store.uin();
            snap.uid = impl->store.uid();
            snap.deviceName = impl->store.device().deviceName;
            snap.guid = impl->store.device().guid;
            const auto& creds = impl->store.credentials();
            snap.a2.assign(creds.a2().begin(), creds.a2().end());
            snap.d2.assign(creds.d2().begin(), creds.d2().end());
            if (creds.d2Key().size() == 16) {
                std::copy(creds.d2Key().begin(), creds.d2Key().end(), snap.d2Key.begin());
            }
            result = saveKeystoreFile(path, snap);
        }
        if (callback) {
            callback(std::move(result));
        }
    };
    if (impl->loop->isInLoopThread()) {
        run();
    } else {
        impl->loop->runInLoop(std::move(run));
    }
}

void BotSession::uploadHighway(
    HighwayUploadRequest request,
    std::function<void(std::expected<void, std::string>)> callback) {
    auto impl = impl_;
    auto run = [impl, request = std::move(request), callback = std::move(callback)]() mutable {
        if (impl->atomicState.load(std::memory_order_relaxed) != QrLoginState::Online ||
            !impl->store.hasCredentials()) {
            if (callback) {
                callback(std::unexpected(std::string("session: not online or missing credentials")));
            }
            return;
        }
        std::string url = request.url;
        if (url.find("://") == std::string::npos) {
            url.insert(0, "http://");
        }
        auto endpoint = net::parseSimpleUrl(url);
        if (!endpoint.has_value()) {
            if (callback) {
                callback(std::unexpected(std::string("Highway URL is invalid")));
            }
            return;
        }
        std::vector<std::uint8_t> loginSig(
            impl->store.credentials().a2().begin(),
            impl->store.credentials().a2().end());
        const auto appId = static_cast<std::uint32_t>(impl->config.transport.profile.appId);
        auto frames = highway::buildUploadFrames(
            std::to_string(impl->atomicUin.load(std::memory_order_relaxed)),
            appId,
            request.commandId,
            request.serviceTicket,
            request.extendInfo,
            loginSig,
            request.file,
            request.chunkSize);
        cleanseBytes(loginSig);
        cleanseBytes(request.file);
        highway::uploadHighwayFrames(
            impl->loop,
            *endpoint,
            std::move(frames),
            std::move(callback));
    };
    if (impl->loop->isInLoopThread()) {
        run();
    } else {
        impl->loop->runInLoop(std::move(run));
    }
}

} // namespace deepsuki::qqnt::session
