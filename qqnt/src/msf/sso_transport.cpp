#include "deepsuki/qqnt/msf/sso_transport.hpp"

#include "deepsuki/qqnt/crypto/tea.hpp"
#include "deepsuki/qqnt/sign/whitelist.hpp"

#include <openssl/crypto.h>
#include <trantor/net/EventLoop.h>

#include <atomic>
#include <future>
#include <optional>
#include <random>
#include <unordered_map>

namespace deepsuki::qqnt::msf {
namespace {

std::string toHex(std::span<const std::uint8_t> data) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(data.size() * 2);
    for (const std::uint8_t b : data) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

void cleanseVector(std::vector<std::uint8_t>& v) noexcept {
    if (!v.empty()) {
        OPENSSL_cleanse(v.data(), v.size());
        v.clear();
    }
}

std::int32_t initialSequenceSeed() {
    std::random_device rd;
    return static_cast<std::int32_t>(5000000u + (rd() % 2000000u));
}

} // namespace

struct SsoTransport::Impl : std::enable_shared_from_this<SsoTransport::Impl> {
    Impl(trantor::EventLoop* loop, SsoTransportConfig cfg)
        : loop(loop),
          config(std::move(cfg)),
          guidHex(toHex(config.guid)),
          sequence(initialSequenceSeed()) {}

    ~Impl() {
        clearSecrets();
    }

    trantor::EventLoop* loop;
    SsoTransportConfig config;
    std::string guidHex;

    std::unique_ptr<MsfClient> msf;
    std::unique_ptr<sign::QSignClient> qsign;

    enum class State { Idle, Connecting, Connected, Disconnected };
    State state{State::Idle};
    bool hasHeartbeatTimer{false};
    trantor::TimerId heartbeatTimer{0};
    bool hasHeartbeatAckTimer{false};
    trantor::TimerId heartbeatAckTimer{0};
    std::optional<std::int32_t> pendingHeartbeatSeq;
    bool hasConnectTimer{false};
    trantor::TimerId connectTimer{0};
    std::uint64_t connectEpoch{0};

    std::uint64_t uin{0};
    std::string uinString{"0"};
    std::string uid;
    std::string qimei;
    std::vector<std::uint8_t> a2;
    std::vector<std::uint8_t> d2;
    std::array<std::uint8_t, 16> d2Key{};
    bool hasCredentials{false};

    std::atomic<std::int32_t> sequence;
    std::atomic<SsoRequestId> nextRequestId{1};

    struct PendingRequest {
        SsoRequestId id{0};
        std::int32_t seq{0};
        std::string command;
        bool hasTimer{false};
        trantor::TimerId timerId{0};
        sign::SignRequestId signId{0};
        SsoResponseCallback callback;
    };

    std::unordered_map<std::int32_t, PendingRequest> pendingBySeq;
    std::unordered_map<SsoRequestId, std::int32_t> seqByRequestId;

    SsoConnectCallback connectCallback;
    SsoPushCallback pushCallback;
    SsoDisconnectCallback disconnectCallback;
    SsoChannelRequestsCallback channelRequestsCallback;

    sign::QSignClient* ensureQSign() {
        if (!qsign) {
            qsign = std::make_unique<sign::QSignClient>(loop, config.signApiKey);
        }
        return qsign.get();
    }

    void clearSecrets() noexcept {
        cleanseVector(a2);
        cleanseVector(d2);
        OPENSSL_cleanse(d2Key.data(), d2Key.size());
        hasCredentials = false;
    }

    std::int32_t nextSeq() {
        std::int32_t cur = sequence.fetch_add(1, std::memory_order_relaxed);
        if (cur >= 9900000 || cur < 1) {
            std::int32_t expected = cur + 1;
            sequence.compare_exchange_strong(expected, 5000000, std::memory_order_relaxed);
        }
        return cur > 0 ? cur : 5000000;
    }

    void stopHeartbeat() {
        if (hasHeartbeatTimer) {
            loop->invalidateTimer(heartbeatTimer);
            hasHeartbeatTimer = false;
        }
        if (hasHeartbeatAckTimer) {
            loop->invalidateTimer(heartbeatAckTimer);
            hasHeartbeatAckTimer = false;
        }
        pendingHeartbeatSeq.reset();
    }

    void stopConnectTimer() {
        if (hasConnectTimer) {
            loop->invalidateTimer(connectTimer);
            hasConnectTimer = false;
        }
    }

    void startHeartbeat() {
        stopHeartbeat();
        if (config.heartbeatInterval.count() <= 0) {
            return;
        }
        const double seconds = static_cast<double>(config.heartbeatInterval.count()) / 1000.0;
        const std::weak_ptr<Impl> weak = shared_from_this();
        hasHeartbeatTimer = true;
        heartbeatTimer = loop->runEvery(seconds, [weak] {
            if (auto self = weak.lock()) {
                self->sendHeartbeatAlive();
            }
        });
    }

    void sendHeartbeatAlive() {
        if (state != State::Connected || !msf) return;
        const std::int32_t hbSeq = nextSeq();
        if (!pendingHeartbeatSeq && config.heartbeatTimeout.count() > 0) {
            pendingHeartbeatSeq = hbSeq;
            const double timeoutSec = static_cast<double>(config.heartbeatTimeout.count()) / 1000.0;
            const std::weak_ptr<Impl> weak = shared_from_this();
            hasHeartbeatAckTimer = true;
            heartbeatAckTimer = loop->runAfter(timeoutSec, [weak, hbSeq] {
                auto self = weak.lock();
                if (!self || self->state != State::Connected) return;
                if (self->pendingHeartbeatSeq && *self->pendingHeartbeatSeq == hbSeq) {
                    self->hasHeartbeatAckTimer = false;
                    self->pendingHeartbeatSeq.reset();
                    self->handleDisconnect("msf: heartbeat timeout");
                }
            });
        }
        const std::array<std::uint8_t, 4> body{0x00, 0x00, 0x00, 0x04};
        const auto inner = codec::buildSsoFrame(
            codec::buildSso13Head("Heartbeat.Alive", {}, {}, guidHex, uid), body);
        auto frame = codec::buildServiceFrame(
            codec::ServiceProtocol::Protocol13, codec::EncryptType::None,
            uinString, hbSeq, inner);
        msf->send(std::move(frame));
    }

    void failAllPending(SsoError::Kind kind, const std::string& reason) {
        auto items = std::move(pendingBySeq);
        pendingBySeq.clear();
        seqByRequestId.clear();
        for (auto& [seq, req] : items) {
            if (req.hasTimer) {
                loop->invalidateTimer(req.timerId);
            }
            if (req.signId != 0 && qsign) {
                qsign->cancel(req.signId);
            }
            if (req.callback) {
                req.callback(std::unexpected(SsoError{kind, reason}));
            }
        }
    }

    void handleDisconnect(const std::string& reason) {
        if (state == State::Disconnected || state == State::Idle) {
            return;
        }
        const bool wasConnecting = (state == State::Connecting);
        state = State::Disconnected;
        stopConnectTimer();
        stopHeartbeat();
        if (msf) {
            msf->stop();
        }
        if (qsign) {
            qsign->cancelAll();
        }
        if (wasConnecting && connectCallback) {
            auto cb = std::move(connectCallback);
            connectCallback = {};
            cb(reason);
        }
        failAllPending(SsoError::Kind::Transport, reason);
        if (disconnectCallback) {
            disconnectCallback(reason);
        }
    }

    void shutdown() {
        state = State::Disconnected;
        stopConnectTimer();
        stopHeartbeat();
        connectCallback = {};
        pushCallback = {};
        disconnectCallback = {};
        channelRequestsCallback = {};
        for (auto& [seq, req] : pendingBySeq) {
            if (req.hasTimer) {
                loop->invalidateTimer(req.timerId);
            }
            req.callback = {};
        }
        pendingBySeq.clear();
        seqByRequestId.clear();
        if (qsign) {
            qsign->cancelAll();
            qsign.reset();
        }
        if (msf) {
            msf->stop();
            msf.reset();
        }
        clearSecrets();
    }

    void handleFrame(std::vector<std::uint8_t> frame) {
        if (state != State::Connected) {
            return;
        }
        auto svc = codec::parseServiceFrame(frame);
        if (!svc) {
            return;
        }
        std::expected<std::vector<std::uint8_t>, std::string> plain;
        switch (svc->encrypt) {
            case codec::EncryptType::None:
                plain = svc->cipher;
                break;
            case codec::EncryptType::Empty:
                plain = codec::decryptServicePayload(*svc, crypto::kZeroTeaKey);
                break;
            case codec::EncryptType::D2Key:
                if (!hasCredentials) {
                    return;
                }
                plain = codec::decryptServicePayload(*svc, d2Key);
                break;
        }
        if (!plain) {
            return;
        }
        auto sso = codec::parseSsoResponse(*plain);
        if (!plain->empty()) {
            OPENSSL_cleanse(plain->data(), plain->size());
        }
        if (!sso) {
            return;
        }

        if (auto it = pendingBySeq.find(sso->sequence); it != pendingBySeq.end()) {
            PendingRequest req = std::move(it->second);
            seqByRequestId.erase(req.id);
            pendingBySeq.erase(it);
            if (req.hasTimer) {
                loop->invalidateTimer(req.timerId);
            }
            if (req.callback) {
                req.callback(std::move(*sso));
            }
            return;
        }

        if (sso->command == "Heartbeat.Alive") {
            pendingHeartbeatSeq.reset();
            if (hasHeartbeatAckTimer) {
                loop->invalidateTimer(heartbeatAckTimer);
                hasHeartbeatAckTimer = false;
            }
            if (sso->retcode != 0) {
                handleDisconnect("msf: heartbeat rejected (retcode=" +
                                 std::to_string(sso->retcode) + ")");
            }
            return;
        }
        if (pushCallback) {
            pushCallback(std::move(*sso));
        }
    }

    void transmit(const SsoRequestOptions& options, std::int32_t seq, const codec::SecInfo& secInfo) {
        if (state != State::Connected || !msf) {
            return;
        }
        if (options.encrypt == codec::EncryptType::D2Key && !hasCredentials) {
            if (auto it = pendingBySeq.find(seq); it != pendingBySeq.end()) {
                auto req = std::move(it->second);
                seqByRequestId.erase(req.id);
                pendingBySeq.erase(it);
                if (req.hasTimer) loop->invalidateTimer(req.timerId);
                if (req.callback) {
                    req.callback(std::unexpected(SsoError{
                        SsoError::Kind::MissingCredentials,
                        "sso: credentials cleared before transmit"}));
                }
            }
            return;
        }
        std::vector<std::uint8_t> head;
        if (options.protocol == codec::ServiceProtocol::Protocol12) {
            codec::Sso12Options ssoOpts;
            ssoOpts.sequence = seq;
            ssoOpts.subAppId = config.profile.subAppId;
            ssoOpts.command = options.command;
            ssoOpts.guidHex = guidHex;
            ssoOpts.version = config.profile.version;
            ssoOpts.traceParent = codec::makeTraceParent();
            ssoOpts.uid = uid;
            ssoOpts.secInfo = secInfo;
            if (options.encrypt == codec::EncryptType::D2Key) {
                ssoOpts.tgt = a2;
            }
            head = codec::buildSso12Head(ssoOpts);
        } else {
            head = codec::buildSso13Head(options.command, {}, secInfo, guidHex, uid);
        }
        const auto ssoFrame = codec::buildSsoFrame(head, options.payload);
        std::vector<std::uint8_t> outer;
        if (options.encrypt == codec::EncryptType::D2Key) {
            outer = codec::buildServiceFrame(
                options.protocol, options.encrypt, uinString, seq,
                ssoFrame, d2Key,
                options.protocol == codec::ServiceProtocol::Protocol12
                    ? std::span<const std::uint8_t>(d2)
                    : std::span<const std::uint8_t>{});
        } else {
            outer = codec::buildServiceFrame(
                options.protocol, options.encrypt, uinString, seq, ssoFrame);
        }
        if (outer.empty()) {
            if (auto it = pendingBySeq.find(seq); it != pendingBySeq.end()) {
                auto req = std::move(it->second);
                seqByRequestId.erase(req.id);
                pendingBySeq.erase(it);
                if (req.hasTimer) loop->invalidateTimer(req.timerId);
                if (req.callback) {
                    req.callback(std::unexpected(SsoError{SsoError::Kind::InvalidRequest,
                                                          "sso: failed to build service frame"}));
                }
            }
            return;
        }
        msf->send(std::move(outer));
    }

    void dispatchRequest(SsoRequestId id, SsoRequestOptions options, SsoResponseCallback callback) {
        if (options.command.empty()) {
            if (callback) {
                callback(std::unexpected(SsoError{SsoError::Kind::InvalidRequest,
                                                  "sso: empty command"}));
            }
            return;
        }
        if (state != State::Connected || !msf) {
            if (callback) {
                callback(std::unexpected(SsoError{SsoError::Kind::NotConnected,
                                                  "sso: MSF transport not connected"}));
            }
            return;
        }
        if (options.encrypt == codec::EncryptType::D2Key && !hasCredentials) {
            if (callback) {
                callback(std::unexpected(SsoError{SsoError::Kind::MissingCredentials,
                                                  "sso: credentials required for D2Key request"}));
            }
            return;
        }

        const std::int32_t seq = options.explicitSequence.value_or(nextSeq());
        const bool isOneWay = !callback;
        const bool needsSign = options.signIfWhitelisted &&
                               sign::isWhitelistedCommand(options.command) &&
                               !config.signUrl.empty();

        if (!isOneWay) {
            if (pendingBySeq.contains(seq)) {
                callback(std::unexpected(SsoError{SsoError::Kind::InvalidRequest,
                                                  "sso: duplicate in-flight sequence"}));
                return;
            }
            PendingRequest entry;
            entry.id = id;
            entry.seq = seq;
            entry.command = options.command;
            entry.callback = std::move(callback);

            const auto timeout = options.timeout.count() > 0
                                     ? options.timeout
                                     : config.defaultRequestTimeout;
            if (timeout.count() > 0) {
                const double seconds = static_cast<double>(timeout.count()) / 1000.0;
                const std::weak_ptr<Impl> weak = shared_from_this();
                entry.hasTimer = true;
                entry.timerId = loop->runAfter(seconds, [weak, seq] {
                    auto self = weak.lock();
                    if (!self) return;
                    auto it = self->pendingBySeq.find(seq);
                    if (it == self->pendingBySeq.end()) return;
                    PendingRequest expired = std::move(it->second);
                    self->seqByRequestId.erase(expired.id);
                    self->pendingBySeq.erase(it);
                    if (expired.signId != 0 && self->qsign) {
                        self->qsign->cancel(expired.signId);
                    }
                    if (expired.callback) {
                        expired.callback(std::unexpected(
                            SsoError{SsoError::Kind::Timeout,
                                     "sso: request timed out (" + expired.command + ")"}));
                    }
                });
            }
            seqByRequestId[id] = seq;
            pendingBySeq.emplace(seq, std::move(entry));
        }

        if (!needsSign) {
            transmit(options, seq, {});
            return;
        }

        ensureQSign();
        const std::weak_ptr<Impl> weak = shared_from_this();
        auto signId = qsign->signWithTimeout(
            config.signUrl, options.command, seq, options.payload, config.signTimeout,
            [weak, seq, isOneWay, options](
                std::expected<sign::QSignResult, std::string> signedRes) {
                auto self = weak.lock();
                if (!self || self->state != State::Connected) return;
                if (!isOneWay) {
                    auto it = self->pendingBySeq.find(seq);
                    if (it == self->pendingBySeq.end()) {
                        return;
                    }
                    it->second.signId = 0;
                    if (!signedRes) {
                        PendingRequest failed = std::move(it->second);
                        self->seqByRequestId.erase(failed.id);
                        self->pendingBySeq.erase(it);
                        if (failed.hasTimer) {
                            self->loop->invalidateTimer(failed.timerId);
                        }
                        if (failed.callback) {
                            failed.callback(std::unexpected(
                                SsoError{SsoError::Kind::Signing, signedRes.error()}));
                        }
                        return;
                    }
                } else if (!signedRes) {
                    return;
                }
                if (!signedRes->channelRequests.empty() && self->channelRequestsCallback) {
                    self->channelRequestsCallback(std::move(signedRes->channelRequests));
                }
                codec::SecInfo sec;
                sec.sign = std::move(signedRes->sign);
                sec.token = std::move(signedRes->token);
                sec.extra = std::move(signedRes->extra);
                self->transmit(options, seq, sec);
            }, uinString, guidHex, qimei);
        if (!isOneWay) {
            if (auto it = pendingBySeq.find(seq); it != pendingBySeq.end()) {
                it->second.signId = signId;
            }
        }
    }
};

SsoTransport::SsoTransport(trantor::EventLoop* loop, SsoTransportConfig config)
    : impl_(std::make_shared<Impl>(loop, std::move(config))) {}

SsoTransport::~SsoTransport() {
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

void SsoTransport::setPushCallback(SsoPushCallback cb) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, cb = std::move(cb)]() mutable {
        impl->pushCallback = std::move(cb);
    });
}

void SsoTransport::setDisconnectCallback(SsoDisconnectCallback cb) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, cb = std::move(cb)]() mutable {
        impl->disconnectCallback = std::move(cb);
    });
}

void SsoTransport::setChannelRequestsCallback(SsoChannelRequestsCallback cb) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, cb = std::move(cb)]() mutable {
        impl->channelRequestsCallback = std::move(cb);
    });
}

void SsoTransport::connect(SsoConnectCallback onConnected) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, onConnected = std::move(onConnected)]() mutable {
        using State = Impl::State;
        if (impl->state == State::Connected) {
            if (onConnected) onConnected({});
            return;
        }
        if (impl->state == State::Connecting) {
            if (onConnected) onConnected("sso: connect already in progress");
            return;
        }
        impl->state = State::Connecting;
        const auto epoch = ++impl->connectEpoch;
        impl->connectCallback = std::move(onConnected);
        const auto timeout = impl->config.defaultRequestTimeout.count() > 0
                                 ? impl->config.defaultRequestTimeout
                                 : std::chrono::seconds{15};
        const std::weak_ptr<Impl> timeoutWeak = impl;
        impl->hasConnectTimer = true;
        impl->connectTimer = impl->loop->runAfter(
            static_cast<double>(timeout.count()) / 1000.0, [timeoutWeak, epoch] {
                if (auto self = timeoutWeak.lock(); self && self->state == State::Connecting &&
                    self->connectEpoch == epoch) {
                    self->handleDisconnect("msf: connection timeout");
                }
            });
        if (!impl->qsign) {
            impl->qsign = std::make_unique<sign::QSignClient>(impl->loop, impl->config.signApiKey);
        }
        impl->msf = std::make_unique<MsfClient>(impl->loop);
        const std::weak_ptr<Impl> weak = impl;
        impl->msf->setFrameCallback([weak](std::vector<std::uint8_t> frame) {
            if (auto self = weak.lock()) {
                self->handleFrame(std::move(frame));
            }
        });
        impl->msf->setErrorCallback([weak](std::string err) {
            if (auto self = weak.lock()) {
                self->handleDisconnect(err);
            }
        });
        impl->msf->start(impl->config.msf, [weak](std::string error) {
            using State = Impl::State;
            auto self = weak.lock();
            if (!self) return;
            if (!error.empty()) {
                self->handleDisconnect(error);
                return;
            }
            if (self->state != State::Connecting) return;
            self->stopConnectTimer();
            self->state = State::Connected;
            self->startHeartbeat();
            if (self->connectCallback) {
                auto cb = std::move(self->connectCallback);
                self->connectCallback = {};
                cb({});
            }
        });
    });
}

void SsoTransport::disconnect() {
    auto impl = impl_;
    impl->loop->runInLoop([impl] {
        impl->handleDisconnect("sso: disconnected");
    });
}

void SsoTransport::setCredentials(std::uint64_t uin, std::string uid,
                                  std::span<const std::uint8_t> a2,
                                  std::span<const std::uint8_t> d2,
                                  std::span<const std::uint8_t, 16> d2Key) {
    std::vector<std::uint8_t> a2Copy(a2.begin(), a2.end());
    std::vector<std::uint8_t> d2Copy(d2.begin(), d2.end());
    std::array<std::uint8_t, 16> d2KeyCopy{};
    std::copy(d2Key.begin(), d2Key.end(), d2KeyCopy.begin());

    auto impl = impl_;
    impl->loop->runInLoop([impl, uin, uid = std::move(uid),
                           a2Copy = std::move(a2Copy),
                           d2Copy = std::move(d2Copy),
                           d2KeyCopy]() mutable {
        impl->uin = uin;
        impl->uinString = std::to_string(uin);
        impl->uid = std::move(uid);
        impl->clearSecrets();
        impl->a2 = std::move(a2Copy);
        impl->d2 = std::move(d2Copy);
        impl->d2Key = d2KeyCopy;
        OPENSSL_cleanse(d2KeyCopy.data(), d2KeyCopy.size());
        impl->hasCredentials = !impl->a2.empty() && !impl->d2.empty();
    });
}

void SsoTransport::setIdentity(std::uint64_t uin, std::string uid) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, uin, uid = std::move(uid)]() mutable {
        impl->uin = uin;
        impl->uinString = std::to_string(uin);
        impl->uid = std::move(uid);
    });
}

void SsoTransport::setDeviceGuid(std::array<std::uint8_t, 16> guid) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, guid] {
        impl->config.guid = guid;
        impl->guidHex = toHex(impl->config.guid);
    });
}

void SsoTransport::setQimei(std::string qimei) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, qimei = std::move(qimei)]() mutable {
        impl->qimei = std::move(qimei);
    });
}

void SsoTransport::clearCredentials() {
    auto impl = impl_;
    impl->loop->runInLoop([impl] {
        impl->uin = 0;
        impl->uinString = "0";
        impl->uid.clear();
        impl->clearSecrets();
    });
}

void SsoTransport::updateSecurityChannelSession(std::string uinOverride,
                                                std::chrono::milliseconds wait,
                                                sign::SecurityChannelCallback callback) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, uinOverride = std::move(uinOverride), wait,
                           callback = std::move(callback)]() mutable {
        if (impl->config.signUrl.empty()) {
            if (callback) callback(sign::SecurityChannelBatch{false, {}});
            return;
        }
        const std::string effectiveUin = uinOverride.empty() ? impl->uinString : uinOverride;
        (void)impl->ensureQSign()->updateChannelSession(
            impl->config.signUrl, effectiveUin, impl->guidHex, impl->qimei,
            impl->config.signTimeout, std::move(callback), wait);
    });
}

void SsoTransport::completeSecurityChannelRequest(std::uint64_t requestId,
                                                  bool ok,
                                                  std::string cmdOrError,
                                                  std::span<const std::uint8_t> responsePayload,
                                                  sign::SecurityChannelCallback callback) {
    std::vector<std::uint8_t> copy(responsePayload.begin(), responsePayload.end());
    auto impl = impl_;
    impl->loop->runInLoop([impl, requestId, ok, cmdOrError = std::move(cmdOrError),
                           copy = std::move(copy), callback = std::move(callback)]() mutable {
        if (impl->config.signUrl.empty()) {
            if (callback) callback(sign::SecurityChannelBatch{false, {}});
            return;
        }
        (void)impl->ensureQSign()->completeChannelRequest(
            impl->config.signUrl, impl->guidHex, requestId, ok, cmdOrError, copy,
            impl->config.signTimeout, std::move(callback));
    });
}

void SsoTransport::pollSecurityChannelRequests(std::chrono::milliseconds wait,
                                               sign::SecurityChannelCallback callback) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, wait, callback = std::move(callback)]() mutable {
        if (impl->config.signUrl.empty()) {
            if (callback) callback(sign::SecurityChannelBatch{false, {}});
            return;
        }
        (void)impl->ensureQSign()->pollChannelRequests(
            impl->config.signUrl, impl->guidHex, wait, impl->config.signTimeout,
            std::move(callback));
    });
}

void SsoTransport::closeSecurityChannelSession() {
    auto impl = impl_;
    impl->loop->runInLoop([impl] {
        if (impl->qsign && !impl->config.signUrl.empty()) {
            impl->qsign->closeChannelSession(impl->config.signUrl, impl->guidHex);
        }
    });
}

SsoRequestId SsoTransport::sendRequest(SsoRequestOptions options, SsoResponseCallback callback) {
    auto impl = impl_;
    const SsoRequestId id = impl->nextRequestId.fetch_add(1, std::memory_order_relaxed);
    impl->loop->runInLoop([impl, id, options = std::move(options),
                           callback = std::move(callback)]() mutable {
        impl->dispatchRequest(id, std::move(options), std::move(callback));
    });
    return id;
}

void SsoTransport::sendOneWay(SsoRequestOptions options) {
    auto impl = impl_;
    impl->loop->runInLoop([impl, options = std::move(options)]() mutable {
        impl->dispatchRequest(0, std::move(options), {});
    });
}

void SsoTransport::cancelRequest(SsoRequestId id) {
    if (id == 0) return;
    auto impl = impl_;
    impl->loop->runInLoop([impl, id] {
        auto seqIt = impl->seqByRequestId.find(id);
        if (seqIt == impl->seqByRequestId.end()) return;
        const std::int32_t seq = seqIt->second;
        impl->seqByRequestId.erase(seqIt);
        auto reqIt = impl->pendingBySeq.find(seq);
        if (reqIt == impl->pendingBySeq.end()) return;
        auto req = std::move(reqIt->second);
        impl->pendingBySeq.erase(reqIt);
        if (req.hasTimer) {
            impl->loop->invalidateTimer(req.timerId);
        }
        if (req.signId != 0 && impl->qsign) {
            impl->qsign->cancel(req.signId);
        }
        if (req.callback) {
            req.callback(std::unexpected(SsoError{SsoError::Kind::Cancelled, "sso: cancelled"}));
        }
    });
}

std::int32_t SsoTransport::allocateSequence() {
    return impl_->nextSeq();
}

} // namespace deepsuki::qqnt::msf
