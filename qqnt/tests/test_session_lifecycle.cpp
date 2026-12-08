#ifdef _WIN32
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/logging/event_log.hpp"
#include "deepsuki/qqnt/codec/service_frame.hpp"
#include "deepsuki/qqnt/codec/sso.hpp"
#include "deepsuki/qqnt/codec/tlv.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/crypto/secp192k1.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"
#include "deepsuki/qqnt/session/bot_session.hpp"
#include "deepsuki/qqnt/wtlogin/login_reply.hpp"

#include <nlohmann/json.hpp>
#include <trantor/net/EventLoop.h>
#include <trantor/net/EventLoopThread.h>
#include <trantor/net/TcpConnection.h>
#include <trantor/net/TcpServer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace deepsuki::qqnt;
using namespace std::chrono_literals;

namespace {

std::vector<std::uint8_t> buildSsoReplyFrame(
    std::int32_t seq, std::string_view cmd, std::int32_t retcode, std::string_view extra,
    std::span<const std::uint8_t> body, codec::EncryptType enc,
    std::span<const std::uint8_t, 16> d2Key, std::string_view uin = "10001") {
    codec::Writer head;
    head.i32(seq);
    head.i32(retcode);
    head.pref32Incl(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(extra.data()), extra.size()));
    head.pref32Incl(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(cmd.data()), cmd.size()));
    head.pref32Incl({}); // cookies
    head.i32(0);         // dataFlag = 0
    head.pref32Incl({}); // reserve

    const auto sso = codec::buildSsoFrame(head.data(), body);
    return codec::buildServiceFrame(
        codec::ServiceProtocol::Protocol12, enc, uin, seq, sso, d2Key, {});
}

// Builds a loopback mock MSF + QSign pair for testing BotSession end-to-end.
class LoopbackMockServer {
public:
    explicit LoopbackMockServer(trantor::EventLoop* loop)
        : loop_(loop),
          msfServer_(loop, trantor::InetAddress("127.0.0.1", 0), "MockMSF", true, false),
          signServer_(loop, trantor::InetAddress("127.0.0.1", 0), "MockQSign", true, false) {
        auto kp = crypto::Secp192K1::generate();
        REQUIRE(kp);
        serverKeys_ = *kp;
    }

    ~LoopbackMockServer() { stop(); }

    void start() {
        msfServer_.setConnectionCallback([this](const trantor::TcpConnectionPtr& conn) {
            std::lock_guard lock(mutex_);
            if (conn->connected()) {
                msfConn_ = conn;
            } else if (msfConn_ == conn) {
                msfConn_.reset();
            }
        });
        msfServer_.setRecvMessageCallback(
            [this](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
                msfBuf_.append(buf->peek(), buf->readableBytes());
                buf->retrieveAll();
                while (msfBuf_.size() >= 4) {
                    const auto total = codec::loadBe32(
                        reinterpret_cast<const std::uint8_t*>(msfBuf_.data()));
                    if (total < 4 || msfBuf_.size() < total) break;
                    std::vector<std::uint8_t> frame(msfBuf_.begin(), msfBuf_.begin() + total);
                    msfBuf_.erase(0, total);
                    handleMsfFrame(conn, frame);
                }
            });

        signServer_.setRecvMessageCallback(
            [this](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
                if (hangSign_.load(std::memory_order_relaxed)) {
                    buf->retrieveAll();
                    return;
                }
                const auto s = std::string(buf->peek(), buf->readableBytes());
                buf->retrieveAll();
                if (requireSignKey_.load(std::memory_order_relaxed) &&
                    s.find("Authorization: Bearer session-fixture-key\r\n") == std::string::npos) {
                    const std::string body = R"({"error":"unauthorized"})";
                    conn->send("HTTP/1.1 401 Unauthorized\r\nContent-Length: " + std::to_string(body.size()) +
                               "\r\nConnection: close\r\n\r\n" + body);
                    conn->shutdown();
                    return;
                }
                const auto headerEnd = s.find("\r\n\r\n");
                const auto firstCrLf = s.find("\r\n");
                const std::string requestLine = firstCrLf == std::string::npos ? "" : s.substr(0, firstCrLf);
                const nlohmann::json request =
                    headerEnd != std::string::npos
                        ? nlohmann::json::parse(s.substr(headerEnd + 4), nullptr, false)
                        : nlohmann::json();

                if (requestLine.rfind("POST /channel/", 0) == 0) {
                    if (!mockChannelEnabled_.load(std::memory_order_relaxed)) {
                        const std::string body = R"({"error":"unsupported"})";
                        conn->send("HTTP/1.1 404 Not Found\r\nContent-Type: application/json\r\n"
                                   "Content-Length: " + std::to_string(body.size()) +
                                   "\r\nConnection: close\r\n\r\n" + body);
                        conn->shutdown();
                        return;
                    }
                    std::string body = R"({"ok":true,"requests":[]})";
                    if (requestLine.rfind("POST /channel/session ", 0) == 0 && request.is_object()) {
                        const std::string uin = request.value("uin", "0");
                        if (uin == "0" && !sentPreChannelReq_.exchange(true)) {
                            body = R"({"ok":true,"requests":[{"id":101,"cmd":"trpc.o3.report.Report.SsoReport","data":"0102"}]})";
                        } else if (uin != "0" && !sentPostChannelReq_.exchange(true)) {
                            postChannelUinMatched_.store(uin == std::to_string(mockUin_), std::memory_order_relaxed);
                            body = R"({"ok":true,"requests":[{"id":102,"cmd":"trpc.o3.ecdh_access.EcdhAccess.SsoEstablishShareKey","data":"0304"}]})";
                        }
                    } else if (requestLine.rfind("POST /channel/complete ", 0) == 0 && request.is_object()) {
                        const auto reqId = request.value<std::uint64_t>("id", 0);
                        const bool ok = request.value("ok", false);
                        if (reqId == 101 && ok) preChannelCompleted_.store(true, std::memory_order_relaxed);
                        if (reqId == 102 && ok) {
                            body = R"({"ok":true,"requests":[{"id":105,"cmd":"trpc.o3.ecdh_access.EcdhAccess.SsoSecureAccess","data":"0506"}]})";
                        }
                        if (reqId == 105 && ok) postChannelCompleted_.store(true, std::memory_order_relaxed);
                        if (reqId == 103 && ok) earlyA2Completed_.store(true, std::memory_order_relaxed);
                        if (reqId == 104 && ok) {
                            auto reply = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                                         "Content-Length: " + std::to_string(body.size()) +
                                         "\r\nConnection: close\r\n\r\n" + body;
                            loop_->runAfter(0.2, [completed = earlyReportCompleted_, conn, reply = std::move(reply)] {
                                completed->store(true, std::memory_order_relaxed);
                                conn->send(reply);
                                conn->shutdown();
                            });
                            return;
                        }
                        cv_.notify_all();
                    } else if (requestLine.rfind("POST /channel/close ", 0) == 0) {
                        channelClosed_.store(true, std::memory_order_relaxed);
                        cv_.notify_all();
                    }
                    conn->send("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                               "Content-Length: " + std::to_string(body.size()) +
                               "\r\nConnection: close\r\n\r\n" + body);
                    conn->shutdown();
                    return;
                }

                if (request.is_object() && request.value("cmd", "") == "wtlogin.trans_emp" &&
                    request.value("uin", "") == "0" &&
                    request.value("machine_id", "") == "000102030405060708090a0b0c0d0e0f" &&
                    request.contains("src") && request["src"].is_string() &&
                    !request["src"].get<std::string>().empty()) {
                    validQrSign_.store(true, std::memory_order_relaxed);
                }
                const bool earlyA2 = earlyA2Enabled_.load(std::memory_order_relaxed) &&
                    request.is_object() && request.value("cmd", "") == "wtlogin.login";
                const std::string body = earlyA2
                    ? R"({"value":{"sign":"aabb","token":"","extra":"5a5a"},"channel_requests":[{"id":103,"cmd":"trpc.o3.ecdh_access.EcdhAccess.SsoSecureA2Establish","data":"0102"},{"id":104,"cmd":"trpc.o3.report.Report.SsoReport","data":"aa55"}]})"
                    : mockChannelEnabled_.load(std::memory_order_relaxed)
                    ? R"({"value":{"sign":"aabb","token":"","extra":"5a5a"},"channel_requests":[]})"
                    : R"({"value":{"sign":"","token":"","extra":"5a5a"}})";
                conn->send("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                           "Content-Length: " + std::to_string(body.size()) +
                           "\r\nConnection: close\r\n\r\n" + body);
                conn->shutdown();
            });

        std::promise<void> p;
        auto f = p.get_future();
        loop_->runInLoop([this, &p] {
            msfServer_.start();
            signServer_.start();
            msfPort_ = msfServer_.address().toPort();
            signPort_ = signServer_.address().toPort();
            p.set_value();
        });
        f.wait();
    }

    void stop() {
        if (stopped_.exchange(true)) return;
        std::promise<void> p;
        auto f = p.get_future();
        loop_->runInLoop([this, &p] {
            msfServer_.stop();
            signServer_.stop();
            msfConn_.reset();
            p.set_value();
        });
        f.wait();
    }

    std::uint16_t msfPort() const noexcept { return msfPort_; }
    std::uint16_t signPort() const noexcept { return signPort_; }
    const crypto::Secp192K1::KeyPair& serverKeys() const noexcept { return serverKeys_; }

    void setRegisterMessage(std::string msg) {
        std::lock_guard lock(mutex_);
        registerMessage_ = std::move(msg);
    }
    void setHangSign(bool hang) { hangSign_.store(hang, std::memory_order_relaxed); }
    void dropFirstConfirmationPoll() { dropConfirmationPoll_.store(true, std::memory_order_relaxed); }
    void ignoreSsoHeartbeat(bool ignore) { ignoreHeartbeat_.store(ignore, std::memory_order_relaxed); }
    void ignoreHeartbeatAlive(bool ignore) { ignoreHeartbeatAlive_.store(ignore, std::memory_order_relaxed); }
    void setSsoHeartbeatInterval(std::uint64_t sec) { ssoHeartbeatIntervalResp_.store(sec, std::memory_order_relaxed); }
    void enableMockChannel(bool enabled) { mockChannelEnabled_.store(enabled, std::memory_order_relaxed); }
    void enableEarlyA2() { earlyA2Enabled_.store(true, std::memory_order_relaxed); }
    bool earlyA2Authenticated() const { return earlyA2Authenticated_.load(std::memory_order_relaxed); }
    bool earlyReportAuthenticated() const { return earlyReportAuthenticated_.load(std::memory_order_relaxed); }
    bool registeredBeforeSecurityCompletion() const {
        return registerBeforeSecurityComplete_.load(std::memory_order_relaxed);
    }
    bool waitForEarlyA2Completion(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] { return earlyA2Completed_.load(std::memory_order_relaxed); });
    }
    void requireSignKey(bool required) { requireSignKey_.store(required, std::memory_order_relaxed); }
    void closeFirstRegistration() { closeFirstRegistration_.store(true, std::memory_order_relaxed); }
    void usePlaceholderUin() { mockUin_ = 0; }
    void closeMsfConnection() {
        loop_->runInLoop([this] {
            trantor::TcpConnectionPtr conn;
            { std::lock_guard lock(mutex_); conn = msfConn_; }
            if (conn && conn->connected()) conn->forceClose();
        });
    }
    bool sawQrSignInput() const noexcept { return validQrSign_.load(std::memory_order_relaxed); }
    bool sawHeartbeatDevice() const noexcept { return validHeartbeatDevice_.load(std::memory_order_relaxed); }
    bool sawPreChannelSso() const noexcept { return preChannelSsoOk_.load(std::memory_order_relaxed); }
    bool sawPostChannelSso() const noexcept { return postChannelSsoOk_.load(std::memory_order_relaxed); }
    bool preChannelCompleted() const noexcept { return preChannelCompleted_.load(std::memory_order_relaxed); }
    bool postChannelCompleted() const noexcept { return postChannelCompleted_.load(std::memory_order_relaxed); }
    bool postChannelUinMatched() const noexcept { return postChannelUinMatched_.load(std::memory_order_relaxed); }
    bool channelClosed() const noexcept { return channelClosed_.load(std::memory_order_relaxed); }
    bool waitForChannelClose(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] {
            return channelClosed_.load(std::memory_order_relaxed);
        });
    }
    bool waitForChannelCompletions(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] {
            return preChannelCompleted_.load(std::memory_order_relaxed) &&
                   postChannelCompleted_.load(std::memory_order_relaxed);
        });
    }

    void sendKickNt(std::int64_t uin, std::string title, std::string info) {
        codec::ProtoWriter w;
        w.signedVarintField(1, uin);
        w.boolField(2, false);
        w.stringFieldAlways(3, info);
        w.stringFieldAlways(4, title);
        auto frame = buildSsoReplyFrame(
            0, "trpc.qq_new_tech.status_svc.StatusService.KickNT", 0, "",
            w.data(), codec::EncryptType::D2Key, issuedD2Key_, std::to_string(uin));
        loop_->runInLoop([this, frame = std::move(frame)]() {
            std::lock_guard lock(mutex_);
            if (msfConn_ && msfConn_->connected()) {
                msfConn_->send(reinterpret_cast<const char*>(frame.data()), frame.size());
            }
        });
    }

    int pollCount() const noexcept { return pollCount_.load(std::memory_order_relaxed); }
    int infoSyncCount() const noexcept { return infoSyncCount_.load(std::memory_order_relaxed); }
    int ssoHeartbeatCount() const noexcept { return ssoHeartbeatCount_.load(std::memory_order_relaxed); }
    int unregisterCount() const noexcept { return unregisterCount_.load(std::memory_order_relaxed); }
    bool waitForSsoHeartbeat(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] {
            return ssoHeartbeatCount_.load(std::memory_order_relaxed) >= 1;
        });
    }
    bool waitForRejectedRegistration(std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        return cv_.wait_for(lock, timeout, [&] {
            return rejectedRegistrations_.load(std::memory_order_relaxed) > 0;
        });
    }
    std::array<std::uint8_t, 16> issuedD2Key() const noexcept { return issuedD2Key_; }

private:
    void handleMsfFrame(const trantor::TcpConnectionPtr& conn, std::span<const std::uint8_t> frame) {
        auto svc = codec::parseServiceFrame(frame);
        REQUIRE(svc);
        std::vector<std::uint8_t> plain;
        if (svc->encrypt == codec::EncryptType::None) {
            plain = svc->cipher;
        } else if (svc->encrypt == codec::EncryptType::Empty) {
            plain = crypto::teaDecrypt(svc->cipher, crypto::kZeroTeaKey);
        } else {
            plain = crypto::teaDecrypt(svc->cipher, issuedD2Key_);
        }
        REQUIRE_FALSE(plain.empty());

        codec::Reader outer(plain);
        std::span<const std::uint8_t> headSpan;
        std::span<const std::uint8_t> bodySpan;
        REQUIRE(outer.pref32Incl(headSpan));
        REQUIRE(outer.pref32Incl(bodySpan));

        std::int32_t seq = 0;
        std::string cmd;
        if (svc->protocol == codec::ServiceProtocol::Protocol12) {
            codec::Reader hr(headSpan);
            std::int32_t subApp = 0;
            std::int32_t loc = 0;
            std::uint8_t b = 0;
            std::span<const std::uint8_t> zeros;
            std::string tgt;
            REQUIRE(hr.i32(seq));
            REQUIRE(hr.i32(subApp));
            REQUIRE(hr.i32(loc));
            REQUIRE(hr.u8(b));
            REQUIRE(hr.raw(11, zeros));
            REQUIRE(hr.pref32Incl(tgt));
            REQUIRE(hr.pref32Incl(cmd));
        } else {
            seq = svc->sequence;
            codec::Reader hr(headSpan);
            REQUIRE(hr.pref32Incl(cmd));
            if (cmd == "Heartbeat.Alive") {
                std::span<const std::uint8_t> cookie, reserve;
                if (hr.pref32Incl(cookie) && hr.pref32Incl(reserve)) {
                    codec::ProtoReader fields(reserve);
                    std::uint32_t field = 0, wire = 0;
                    while (fields.nextField(field, wire)) {
                        if (field == 12 && wire == 2) {
                            std::span<const std::uint8_t> device;
                            if (fields.readBytes(device) && device.size() == 32) {
                                validHeartbeatDevice_.store(true, std::memory_order_relaxed);
                            }
                        } else if (!fields.skipField(wire)) break;
                    }
                }
            }
        }

        if (cmd == "Heartbeat.Alive") {
            if (!ignoreHeartbeatAlive_.load(std::memory_order_relaxed)) {
                auto out = buildSsoReplyFrame(seq, cmd, 0, "", bodySpan,
                                              codec::EncryptType::None, issuedD2Key_, "0");
                conn->send(reinterpret_cast<const char*>(out.data()), out.size());
            }
            return;
        }
        if (cmd == "trpc.o3.report.Report.SsoReport" ||
            cmd == "trpc.o3.ecdh_access.EcdhAccess.SsoEstablishShareKey" ||
            cmd == "trpc.o3.ecdh_access.EcdhAccess.SsoSecureA2Establish" ||
            cmd == "trpc.o3.ecdh_access.EcdhAccess.SsoSecureAccess") {
            if (cmd == "trpc.o3.report.Report.SsoReport" &&
                svc->protocol == codec::ServiceProtocol::Protocol13 &&
                svc->encrypt == codec::EncryptType::Empty) {
                preChannelSsoOk_.store(true, std::memory_order_relaxed);
            } else if (cmd == "trpc.o3.ecdh_access.EcdhAccess.SsoEstablishShareKey" &&
                       svc->protocol == codec::ServiceProtocol::Protocol12 &&
                       svc->encrypt == codec::EncryptType::D2Key) {
                postChannelSsoOk_.store(true, std::memory_order_relaxed);
            }
            if (cmd == "trpc.o3.ecdh_access.EcdhAccess.SsoSecureA2Establish") {
                earlyA2Authenticated_.store(loginResponseSent_.load(std::memory_order_relaxed) &&
                    svc->protocol == codec::ServiceProtocol::Protocol12 &&
                    svc->encrypt == codec::EncryptType::D2Key, std::memory_order_relaxed);
            }
            if (cmd == "trpc.o3.report.Report.SsoReport" && bodySpan.size() == 2 &&
                bodySpan[0] == 0xaa && bodySpan[1] == 0x55) {
                earlyReportAuthenticated_.store(loginResponseSent_.load(std::memory_order_relaxed) &&
                    svc->protocol == codec::ServiceProtocol::Protocol12 &&
                    svc->encrypt == codec::EncryptType::D2Key, std::memory_order_relaxed);
            }
            const auto replyEnc = svc->protocol == codec::ServiceProtocol::Protocol12
                                      ? codec::EncryptType::D2Key
                                      : codec::EncryptType::Empty;
            const std::array<std::uint8_t, 2> okBody{0x55, 0x66};
            auto out = buildSsoReplyFrame(seq, cmd, 0, "", okBody,
                                          replyEnc, issuedD2Key_,
                                          svc->protocol == codec::ServiceProtocol::Protocol12 ? std::to_string(mockUin_) : "0");
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
            return;
        }
        if (cmd == "wtlogin.trans_emp") {
            handleTransEmp(conn, seq, bodySpan);
        } else if (cmd == "wtlogin.login") {
            handleWtLogin09(conn, seq, bodySpan);
        } else if (cmd == "trpc.msg.register_proxy.RegisterProxy.SsoInfoSync") {
            const bool earlyPending = earlyA2Enabled_.load(std::memory_order_relaxed) &&
                (!earlyA2Completed_.load(std::memory_order_relaxed) ||
                 !earlyReportCompleted_->load(std::memory_order_relaxed));
            const bool secureAccessPending = sentPostChannelReq_.load(std::memory_order_relaxed) &&
                !postChannelCompleted_.load(std::memory_order_relaxed);
            if (earlyPending || secureAccessPending) {
                registerBeforeSecurityComplete_.store(true, std::memory_order_relaxed);
            }
            ++infoSyncCount_;
            cv_.notify_all();
            if (closeFirstRegistration_.exchange(false, std::memory_order_relaxed)) {
                conn->forceClose();
                return;
            }
            std::string regMsg;
            {
                std::lock_guard lock(mutex_);
                regMsg = registerMessage_;
            }
            if (regMsg != "register success") {
                ++rejectedRegistrations_;
                cv_.notify_all();
            }
            codec::ProtoWriter resp;
            resp.nestedField(7, [&](codec::ProtoWriter& reg) {
                reg.stringFieldAlways(2, regMsg);
            }, true);
            auto out = buildSsoReplyFrame(seq, cmd, 0, "", resp.data(),
                                          codec::EncryptType::D2Key, issuedD2Key_, std::to_string(mockUin_));
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        } else if (cmd == "trpc.qq_new_tech.status_svc.StatusService.SsoHeartBeat") {
            ++ssoHeartbeatCount_;
            cv_.notify_all();
            if (ignoreHeartbeat_.load(std::memory_order_relaxed)) return;
            codec::ProtoWriter resp;
            resp.varintField(3, ssoHeartbeatIntervalResp_.load(std::memory_order_relaxed));
            auto out = buildSsoReplyFrame(seq, cmd, 0, "", resp.data(),
                                          codec::EncryptType::D2Key, issuedD2Key_, std::to_string(mockUin_));
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        } else if (cmd == "trpc.qq_new_tech.status_svc.StatusService.UnRegister") {
            ++unregisterCount_;
            codec::ProtoWriter resp;
            resp.stringFieldAlways(2, "unregister success");
            auto out = buildSsoReplyFrame(seq, cmd, 0, "", resp.data(),
                                          codec::EncryptType::D2Key, issuedD2Key_, std::to_string(mockUin_));
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        }
    }

    void handleTransEmp(const trantor::TcpConnectionPtr& conn, std::int32_t seq,
                        std::span<const std::uint8_t> wtPacket) {
        // client public key is at [50..75), cipher at [75..size-1)
        REQUIRE(wtPacket.size() > 76);
        auto clientPub = wtPacket.subspan(50, 25);
        auto share = crypto::Secp192K1::sharedKey(serverKeys_.privateKey, clientPub);
        REQUIRE(share);
        auto cipher = wtPacket.subspan(75, wtPacket.size() - 76);
        auto plain = crypto::teaDecrypt(cipher, *share);
        REQUIRE(plain.size() > 23);
        const std::int32_t reqAppId = static_cast<std::int32_t>(codec::loadBe32(plain.data() + 3));
        const std::uint16_t subCmd = codec::loadBe16(plain.data() + 21);

        auto wrapCode2dReply = [&](std::span<const std::uint8_t> body) {
            codec::Writer wrapper;
            wrapper.u8(0);
            wrapper.u8(0);
            wrapper.u16(static_cast<std::uint16_t>(body.size()));
            wrapper.u8(0);
            wrapper.raw(body);

            auto ephem = crypto::Secp192K1::generate();
            REQUIRE(ephem);
            auto layer2Key = crypto::Secp192K1::sharedKey(ephem->privateKey, clientPub);
            REQUIRE(layer2Key);
            auto l2 = crypto::teaEncrypt(wrapper.data(), *layer2Key);

            codec::Writer l1Plain;
            l1Plain.u16(static_cast<std::uint16_t>(ephem->publicKeyCompressed.size()));
            l1Plain.raw(ephem->publicKeyCompressed);
            l1Plain.raw(l2);
            auto l1 = crypto::teaEncrypt(l1Plain.data(), *share);

            codec::Writer pkt;
            pkt.u8(2);
            pkt.u16(static_cast<std::uint16_t>(17 + l1.size()));
            pkt.u16(8001);
            pkt.u16(0x812);
            pkt.u16(0);
            pkt.u32(0);
            pkt.u8(0);
            pkt.u8(4); // ECDH 2-layer
            pkt.u8(0);
            pkt.raw(l1);
            pkt.u8(3);
            return pkt.take();
        };

        if (subCmd == 0x31) {
            codec::ProtoWriter qrExt;
            qrExt.stringField(2, "https://qr.example.invalid/?k=synthetic");
            qrExt.stringField(3, "synthetic");
            const std::array<std::uint8_t, 4> fakePng{0x89, 0x50, 0x4E, 0x47};
            const std::array<codec::TlvView, 2> tlvs{{{0x17, fakePng}, {0xD1, qrExt.data()}}};
            auto encodedTlvs = codec::encodeTlvList(tlvs);
            REQUIRE(encodedTlvs);

            codec::Writer body;
            body.u8(2);
            body.u16(0);
            body.u16(0x31);
            while (body.size() < 43) body.u8(0);
            body.u16(0);
            body.i32(reqAppId);
            body.u8(0);
            const std::array<std::uint8_t, 4> sig{9, 8, 7, 6};
            body.u16(static_cast<std::uint16_t>(sig.size()));
            body.raw(sig);
            body.raw(*encodedTlvs);
            body.u8(3);
            auto bodyBytes = body.take();
            bodyBytes[1] = static_cast<std::uint8_t>(bodyBytes.size() >> 8);
            bodyBytes[2] = static_cast<std::uint8_t>(bodyBytes.size());

            auto wtReply = wrapCode2dReply(bodyBytes);
            auto out = buildSsoReplyFrame(seq, "wtlogin.trans_emp", 0, "", wtReply,
                                          codec::EncryptType::Empty, crypto::kZeroTeaKey, "0");
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        } else if (subCmd == 0x12) {
            const int n = ++pollCount_;
            const bool dropConfirmation = dropConfirmationPoll_.load(std::memory_order_relaxed);
            if (dropConfirmation && n == 3) return;
            std::uint8_t status = 0x30;
            if (n == 2) status = 0x35;
            else if (n >= (dropConfirmation ? 4 : 3)) status = 0x00;

            codec::Writer body;
            body.u8(2);
            body.u16(0);
            body.u16(0x12);
            while (body.size() < 43) body.u8(0);
            body.u16(0);
            body.i32(reqAppId);
            body.u8(status);
            if (status == 0x00) {
                body.i64(mockUin_);
                body.u32(0);
                const std::array<codec::TlvView, 3> tlvs{{
                    {0x1e, tgtgtKey_}, {0x19, noPicSig_}, {0x18, tempA1_}}};
                auto enc = codec::encodeTlvList(tlvs);
                REQUIRE(enc);
                body.raw(*enc);
            }
            body.u8(3);
            auto bodyBytes = body.take();
            bodyBytes[1] = static_cast<std::uint8_t>(bodyBytes.size() >> 8);
            bodyBytes[2] = static_cast<std::uint8_t>(bodyBytes.size());

            auto wtReply = wrapCode2dReply(bodyBytes);
            auto out = buildSsoReplyFrame(seq, "wtlogin.trans_emp", 0, "", wtReply,
                                          codec::EncryptType::Empty, crypto::kZeroTeaKey, "0");
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        }
    }

    void handleWtLogin09(const trantor::TcpConnectionPtr& conn, std::int32_t seq,
                         std::span<const std::uint8_t> wtPacket) {
        REQUIRE(wtPacket.size() > 76);
        auto clientPub = wtPacket.subspan(50, 25);
        auto share = crypto::Secp192K1::sharedKey(serverKeys_.privateKey, clientPub);
        REQUIRE(share);

        codec::ProtoWriter t543;
        t543.nestedField(9, [](codec::ProtoWriter& common) {
            common.nestedField(11, [](codec::ProtoWriter& rspNt) {
                rspNt.stringFieldAlways(1, "u_synthetic_10001");
            }, true);
        }, true);

        codec::Writer t11a;
        t11a.u16(1);
        t11a.u8(20);
        t11a.u8(1);
        const std::string nick = "SukiTest";
        t11a.u8(static_cast<std::uint8_t>(nick.size()));
        t11a.raw(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(nick.data()), nick.size()));

        const std::array<std::uint8_t, 4> a2{0xA2, 1, 2, 3};
        const std::array<std::uint8_t, 4> d2{0xD2, 4, 5, 6};
        const std::array<codec::TlvView, 5> inner{{
            {0x10a, a2},
            {0x143, d2},
            {0x305, issuedD2Key_},
            {0x11a, t11a.data()},
            {0x543, t543.data()},
        }};
        auto innerBytes = codec::encodeTlvList(inner);
        REQUIRE(innerBytes);
        auto t119 = crypto::teaEncrypt(*innerBytes, tgtgtKey_);
        const std::array<codec::TlvView, 1> outer{{{0x119, t119}}};
        auto outerBytes = codec::encodeTlvList(outer);
        REQUIRE(outerBytes);

        codec::Writer plain;
        plain.u16(9);
        plain.u8(0);
        plain.raw(*outerBytes);
        auto cipher = crypto::teaEncrypt(plain.data(), *share);

        codec::Writer pkt;
        pkt.u8(2);
        pkt.u16(static_cast<std::uint16_t>(17 + cipher.size()));
        pkt.u16(8001);
        pkt.u16(0x810);
        pkt.u16(0);
        pkt.u32(10001);
        pkt.u8(0);
        pkt.u8(0);
        pkt.u8(0);
        pkt.raw(cipher);
        pkt.u8(3);

        loginResponseSent_.store(true, std::memory_order_relaxed);
        auto out = buildSsoReplyFrame(seq, "wtlogin.login", 0, "", pkt.data(),
                                      codec::EncryptType::Empty, crypto::kZeroTeaKey, std::to_string(mockUin_));
        conn->send(reinterpret_cast<const char*>(out.data()), out.size());
    }

    trantor::EventLoop* loop_;
    trantor::TcpServer msfServer_;
    trantor::TcpServer signServer_;
    std::uint16_t msfPort_{0};
    std::uint16_t signPort_{0};
    std::uint64_t mockUin_{10001};
    crypto::Secp192K1::KeyPair serverKeys_;
    std::mutex mutex_;
    std::condition_variable cv_;
    trantor::TcpConnectionPtr msfConn_;
    std::string msfBuf_;
    std::atomic<bool> stopped_{false};
    std::atomic<bool> hangSign_{false};
    std::atomic<bool> ignoreHeartbeat_{false};
    std::atomic<bool> ignoreHeartbeatAlive_{false};
    std::atomic<std::uint64_t> ssoHeartbeatIntervalResp_{270};
    std::atomic<bool> mockChannelEnabled_{false};
    std::atomic<bool> earlyA2Enabled_{false};
    std::atomic<bool> earlyA2Authenticated_{false};
    std::atomic<bool> earlyA2Completed_{false};
    std::shared_ptr<std::atomic<bool>> earlyReportCompleted_{std::make_shared<std::atomic<bool>>(false)};
    std::atomic<bool> earlyReportAuthenticated_{false};
    std::atomic<bool> registerBeforeSecurityComplete_{false};
    std::atomic<bool> loginResponseSent_{false};
    std::atomic<bool> requireSignKey_{false};
    std::atomic<bool> sentPreChannelReq_{false};
    std::atomic<bool> sentPostChannelReq_{false};
    std::atomic<bool> preChannelSsoOk_{false};
    std::atomic<bool> postChannelSsoOk_{false};
    std::atomic<bool> preChannelCompleted_{false};
    std::atomic<bool> postChannelCompleted_{false};
    std::atomic<bool> postChannelUinMatched_{false};
    std::atomic<bool> channelClosed_{false};
    std::atomic<bool> closeFirstRegistration_{false};
    std::atomic<bool> validQrSign_{false};
    std::atomic<bool> validHeartbeatDevice_{false};
    std::atomic<bool> dropConfirmationPoll_{false};
    std::atomic<int> pollCount_{0};
    std::atomic<int> infoSyncCount_{0};
    std::atomic<int> rejectedRegistrations_{0};
    std::atomic<int> ssoHeartbeatCount_{0};
    std::atomic<int> unregisterCount_{0};
    std::string registerMessage_{"register success"};

    const std::array<std::uint8_t, 16> tgtgtKey_{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    const std::array<std::uint8_t, 8> noPicSig_{1,1,2,2,3,3,4,4};
    const std::array<std::uint8_t, 8> tempA1_{5,5,6,6,7,7,8,8};
    const std::array<std::uint8_t, 16> issuedD2Key_{9,9,8,8,7,7,6,6,5,5,4,4,3,3,2,2};
};

} // namespace

TEST_CASE("Event log keeps a bounded ordered snapshot and reports dropped entries", "[logging]") {
    logging::EventLog log(2);
    log.append("info", "first", "session");
    log.append("warn", "second", "security");
    log.append("error", "third", "session");
    const auto snapshot = log.snapshot();
    REQUIRE(snapshot["capacity"] == 2);
    REQUIRE(snapshot["dropped"] == 1);
    REQUIRE(snapshot["items"].size() == 2);
    CHECK(snapshot["items"][0]["message"] == "second");
    CHECK(snapshot["items"][0]["category"] == "security");
    CHECK(snapshot["items"][1]["sequence"] == 3);
    CHECK(snapshot["items"][1]["time_ms"].is_number_integer());
}

TEST_CASE("system service protobuf codecs and extended login session import", "[protocol][session]") {
    platform::ClientProfile profile;
    session::DeviceIdentity dev;
    dev.guid = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
    dev.deviceName = "UnitDevice";

    const auto syncReq = protocol::buildSsoInfoSyncRequest(profile, dev, 42);
    REQUIRE_FALSE(syncReq.empty());

    codec::ProtoWriter syncResp;
    syncResp.nestedField(7, [](codec::ProtoWriter& r) { r.stringFieldAlways(2, "register success"); }, true);
    auto parsedSync = protocol::parseSsoInfoSyncResponse(syncResp.data());
    REQUIRE(parsedSync);
    REQUIRE(parsedSync->registered);

    codec::ProtoWriter failSync;
    failSync.nestedField(7, [](codec::ProtoWriter& r) { r.stringFieldAlways(2, "denied"); }, true);
    auto parsedFail = protocol::parseSsoInfoSyncResponse(failSync.data());
    REQUIRE(parsedFail);
    REQUIRE_FALSE(parsedFail->registered);
    REQUIRE(parsedFail->message == "denied");

    // Login09 TLV 0x146 failure error info
    codec::Writer err146;
    err146.u32(1024);
    err146.u16(5);
    err146.raw(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>("Title"), 5));
    err146.u16(3);
    err146.raw(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>("Msg"), 3));
    const std::array<codec::TlvView, 1> errTlvs{{{0x146, err146.data()}}};
    auto encErr = codec::encodeTlvList(errTlvs);
    REQUIRE(encErr);
    codec::Writer failPayload;
    failPayload.u16(9);
    failPayload.u8(2);
    failPayload.raw(*encErr);
    auto failure = wtlogin::parseLogin09Failure(failPayload.data());
    REQUIRE(failure);
    REQUIRE(failure->retcode == 2);
    REQUIRE(failure->errorInfo);
    REQUIRE(failure->errorInfo->title == "Title");
    REQUIRE(failure->errorInfo->message == "Msg");
}

TEST_CASE("55173 SsoInfoSync encodes user and automatic registration", "[protocol][session]") {
    const bool userTriggered = GENERATE(false, true);
    session::DeviceIdentity device;
    const auto request = protocol::buildSsoInfoSyncRequest(
        platform::ClientProfile::linuxLatest(), device, 42, userTriggered);
    codec::ProtoReader root(request);
    std::uint32_t field = 0, wire = 0, syncFlag = 0;
    std::span<const std::uint8_t> registerInfo;
    while (root.nextField(field, wire)) {
        if (field == 1) {
            REQUIRE(wire == 0);
            REQUIRE(root.readU32(syncFlag));
        } else if (field == 9) {
            REQUIRE(wire == 2);
            REQUIRE(root.readBytes(registerInfo));
        } else {
            REQUIRE(root.skipField(wire));
        }
    }
    REQUIRE(root.done());
    CHECK(syncFlag == 1759);
    REQUIRE_FALSE(registerInfo.empty());

    codec::ProtoReader reg(registerInfo);
    std::array<std::int64_t, 19> values;
    values.fill(-1);
    std::span<const std::uint8_t> silentInfo;
    while (reg.nextField(field, wire)) {
        if (wire == 0 && field < values.size()) {
            std::uint32_t value = 0;
            REQUIRE(reg.readU32(value));
            values[field] = value;
        } else if (field == 14) {
            REQUIRE(wire == 2);
            REQUIRE(reg.readBytes(silentInfo));
        } else {
            REQUIRE(reg.skipField(wire));
        }
    }
    REQUIRE(reg.done());
    CHECK(values[4] == (userTriggered ? 0 : 1));
    CHECK(values[9] == (userTriggered ? 1 : 0));
    CHECK(values[16] == 0);
    CHECK(values[17] == 0);
    CHECK(values[18] == 0);
    const std::array<std::uint8_t, 4> silentDefaults{8, 0, 16, 0};
    CHECK(std::ranges::equal(silentInfo, silentDefaults));
}

TEST_CASE("SSO connection times out when a proxy never responds", "[session][reconnect]") {
    trantor::EventLoopThread thread("qqnt-connect-timeout-test");
    thread.run();
    auto* loop = thread.getLoop();
    {
        trantor::TcpServer proxy(loop, trantor::InetAddress("127.0.0.1", 0), "SilentProxy", true, false);
        proxy.setRecvMessageCallback([](const trantor::TcpConnectionPtr&, trantor::MsgBuffer* buf) {
            buf->retrieveAll();
        });
        std::promise<std::uint16_t> portPromise;
        auto portFuture = portPromise.get_future();
        loop->runInLoop([&] { proxy.start(); portPromise.set_value(proxy.address().toPort()); });
        const auto port = portFuture.get();
        msf::SsoTransportConfig cfg;
        cfg.msf.host = "127.0.0.1";
        cfg.msf.port = 1;
        cfg.msf.proxyHost = "127.0.0.1";
        cfg.msf.proxyPort = port;
        cfg.defaultRequestTimeout = 100ms;
        cfg.signUrl.clear();
        std::promise<std::string> outcome;
        auto result = outcome.get_future();
        msf::SsoTransport transport(loop, cfg);
        transport.connect([&](std::string error) { outcome.set_value(std::move(error)); });
        REQUIRE(result.wait_for(5s) == std::future_status::ready);
        REQUIRE(result.get() == "msf: connection timeout");
        transport.disconnect();
        std::promise<void> stopped;
        auto stoppedFuture = stopped.get_future();
        loop->runInLoop([&] { proxy.stop(); stopped.set_value(); });
        stoppedFuture.wait();
    }
    loop->quit();
    thread.wait();
}

TEST_CASE("BotSession reconnects a placeholder session after transport closure", "[session][reconnect]") {
    trantor::EventLoopThread thread("qqnt-reconnect-test");
    thread.run();
    auto* loop = thread.getLoop();
    {
        LoopbackMockServer server(loop);
        server.usePlaceholderUin();
        server.closeFirstRegistration();
        // Keep the configured 1-second cadence while testing missed heartbeats.
        server.setSsoHeartbeatInterval(0);
        server.start();
        session::BotSessionConfig cfg;
        cfg.transport.msf.host = "127.0.0.1";
        cfg.transport.msf.port = server.msfPort();
        cfg.transport.signUrl = "http://127.0.0.1:" + std::to_string(server.signPort()) + "/sign";
        cfg.transport.profile.wtloginServerPublicKey.assign(
            server.serverKeys().publicKeyUncompressed.begin(), server.serverKeys().publicKeyUncompressed.end());
        cfg.qrPollInterval = 1s;
        cfg.qrLifetime = 15s;
        cfg.reconnectInitialDelay = 50ms;
        cfg.reconnectMaxDelay = 200ms;
        cfg.ssoHeartbeatInterval = 1s;
        cfg.transport.defaultRequestTimeout = 500ms;
        std::mutex mutex;
        std::condition_variable cv;
        int onlineCount = 0, offlineCount = 0;
        std::atomic<bool> cancelOnDisconnect{false};
        session::BotSession bot(loop, cfg);
        bot.setCallbacks({
            .onOnline = [&] { std::lock_guard lock(mutex); ++onlineCount; cv.notify_all(); },
            .onOffline = [&](std::string reason, std::string, std::string) {
                const bool disconnect = reason == "disconnected";
                {
                    std::lock_guard lock(mutex);
                    if (disconnect) ++offlineCount;
                    cv.notify_all();
                }
                if (disconnect && cancelOnDisconnect.load(std::memory_order_relaxed)) bot.cancel();
            },
        });
        bot.startQrLogin();
        {
            std::unique_lock lock(mutex);
            REQUIRE(cv.wait_for(lock, 10s, [&] { return onlineCount == 1; }));
        }
        REQUIRE(bot.uin() == 0);
        REQUIRE(server.infoSyncCount() >= 2);
        server.setRegisterMessage("retry");
        server.closeMsfConnection();
        REQUIRE(server.waitForRejectedRegistration(5s));
        server.setRegisterMessage("register success");
        {
            std::unique_lock lock(mutex);
            REQUIRE(cv.wait_for(lock, 8s, [&] { return onlineCount >= 2; }));
            REQUIRE(offlineCount == 1);
        }
        REQUIRE(bot.isOnline());
        REQUIRE(server.infoSyncCount() >= 4);
        server.ignoreSsoHeartbeat(true);
        {
            std::unique_lock lock(mutex);
            REQUIRE(cv.wait_for(lock, 8s, [&] { return offlineCount >= 2; }));
        }
        server.ignoreSsoHeartbeat(false);
        {
            std::unique_lock lock(mutex);
            REQUIRE(cv.wait_for(lock, 8s, [&] { return onlineCount >= 3; }));
        }
        REQUIRE(bot.isOnline());
        cancelOnDisconnect.store(true, std::memory_order_relaxed);
        server.closeMsfConnection();
        {
            std::unique_lock lock(mutex);
            REQUIRE(cv.wait_for(lock, 5s, [&] { return offlineCount >= 3; }));
            REQUIRE_FALSE(cv.wait_for(lock, 500ms, [&] { return onlineCount >= 4; }));
        }
        REQUIRE(bot.state() == session::QrLoginState::Idle);
        server.stop();
    }
    thread.getLoop()->quit();
    thread.wait();
}

TEST_CASE("Linux profile completes QR login, SsoHeartBeat and logout", "[session][integration]") {
    const bool dropConfirmation = GENERATE(false, true);
    trantor::EventLoopThread thread("qqnt-session-test");
    thread.run();
    auto* loop = thread.getLoop();

    {
        LoopbackMockServer server(loop);
        server.start();
        if (dropConfirmation) server.dropFirstConfirmationPoll();

        session::BotSessionConfig cfg;
        cfg.transport.guid = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
        cfg.transport.profile = platform::ClientProfile::linuxLatest();
        cfg.transport.msf.host = "127.0.0.1";
        cfg.transport.msf.port = server.msfPort();
        cfg.transport.signUrl = "http://127.0.0.1:" + std::to_string(server.signPort()) + "/sign";
        cfg.transport.profile.wtloginServerPublicKey.assign(
            server.serverKeys().publicKeyUncompressed.begin(),
            server.serverKeys().publicKeyUncompressed.end());
        cfg.qrLifetime = std::chrono::seconds{15};
        cfg.qrPollInterval = std::chrono::seconds{1};
        cfg.ssoHeartbeatInterval = std::chrono::seconds{1};
        cfg.transport.heartbeatInterval = std::chrono::milliseconds{100};
        cfg.transport.defaultRequestTimeout = std::chrono::seconds{1};

        std::mutex m;
        std::condition_variable cv;
        std::vector<session::QrLoginState> states;
        bool gotQr = false;
        bool online = false;
        bool offline = false;

        session::BotSession bot(loop, cfg);
        bot.setCallbacks({
            .onQrCode = [&](std::vector<std::uint8_t> png, std::string url) {
                std::lock_guard lock(m);
                gotQr = !png.empty() && !url.empty();
                cv.notify_all();
            },
            .onStateChanged = [&](session::QrLoginState s) {
                std::lock_guard lock(m);
                states.push_back(s);
                cv.notify_all();
            },
            .onOnline = [&]() {
                std::lock_guard lock(m);
                online = true;
                cv.notify_all();
            },
            .onOffline = [&](std::string reason, std::string, std::string) {
                std::lock_guard lock(m);
                if (reason == "logout") offline = true;
                cv.notify_all();
            },
        });

        bot.startQrLogin();
        {
            std::unique_lock lock(m);
            REQUIRE(cv.wait_for(lock, 10s, [&] { return online; }));
        }
        REQUIRE(gotQr);
        REQUIRE(server.sawQrSignInput());
        REQUIRE(server.sawHeartbeatDevice());
        REQUIRE(bot.isOnline());
        REQUIRE(bot.uin() == 10001);
        REQUIRE(bot.uid() == "u_synthetic_10001");
        REQUIRE(bot.accountProfile().has_value());
        REQUIRE(bot.accountProfile()->nickname == "SukiTest");
        REQUIRE(server.pollCount() == (dropConfirmation ? 4 : 3));
        REQUIRE(server.infoSyncCount() == 1);
        REQUIRE(server.waitForSsoHeartbeat(3s));
        REQUIRE(server.ssoHeartbeatCount() >= 1);

        // Verify state progression included Authenticated BEFORE Online
        REQUIRE(std::count(states.begin(), states.end(), session::QrLoginState::WaitingForScan) == 1);
        REQUIRE(std::count(states.begin(), states.end(), session::QrLoginState::WaitingForConfirmation) == 1);
        auto authIt = std::find(states.begin(), states.end(), session::QrLoginState::Authenticated);
        auto onlIt = std::find(states.begin(), states.end(), session::QrLoginState::Online);
        REQUIRE(authIt != states.end());
        REQUIRE(onlIt != states.end());
        REQUIRE(authIt < onlIt);

        bot.logout();
        {
            std::unique_lock lock(m);
            REQUIRE(cv.wait_for(lock, 5s, [&] { return offline; }));
        }
        REQUIRE_FALSE(bot.isOnline());
        REQUIRE(server.unregisterCount() == 1);
        server.stop();
    }

    loop->quit();
    thread.wait();
}

TEST_CASE("Rejected restored session can safely fall back to QR login", "[session][recovery]") {
    trantor::EventLoopThread thread("fast-login-fallback");
    thread.run();
    auto* loop = thread.getLoop();
    {
        LoopbackMockServer server(loop);
        server.setRegisterMessage("server denied");
        server.start();
        session::BotSessionConfig cfg;
        cfg.transport.msf.host = "127.0.0.1";
        cfg.transport.msf.port = server.msfPort();
        cfg.transport.signUrl = "http://127.0.0.1:" + std::to_string(server.signPort()) + "/sign";
        cfg.transport.profile.wtloginServerPublicKey.assign(
            server.serverKeys().publicKeyUncompressed.begin(), server.serverKeys().publicKeyUncompressed.end());
        cfg.qrLifetime = 15s;
        cfg.qrPollInterval = 1s;
        std::mutex mutex;
        std::condition_variable cv;
        bool attemptedFallback = false;
        bool gotQr = false;
        session::BotSession bot(loop, cfg);
        bot.setCallbacks({
            .onQrCode = [&](std::vector<std::uint8_t> png, std::string) {
                std::lock_guard lock(mutex);
                gotQr = !png.empty();
                cv.notify_all();
            },
            .onLoginResult = [&](bool ok, int, std::string) {
                if (!ok && !attemptedFallback) {
                    attemptedFallback = true;
                    bot.logout([&] { bot.startQrLogin(); });
                }
            },
        });
        const std::array<std::uint8_t, 4> a2{1, 2, 3, 4};
        const std::array<std::uint8_t, 4> d2{5, 6, 7, 8};
        bot.startWithCredentials(10001, "u_synthetic_10001", a2, d2, server.issuedD2Key());
        {
            std::unique_lock lock(mutex);
            REQUIRE(cv.wait_for(lock, 8s, [&] { return gotQr; }));
        }
        CHECK(attemptedFallback);
        CHECK(bot.state() == session::QrLoginState::WaitingForScan);
        bot.cancel();
        server.stop();
    }
    loop->quit();
    thread.wait();
}

TEST_CASE("BotSession gates Online on registration success and handles KickNT and cancel", "[session][integration]") {
    trantor::EventLoopThread thread("qqnt-session-gate-test");
    thread.run();
    auto* loop = thread.getLoop();

    {
        LoopbackMockServer server(loop);
        server.setRegisterMessage("server denied");
        server.start();

        session::BotSessionConfig cfg;
        cfg.transport.msf.host = "127.0.0.1";
        cfg.transport.msf.port = server.msfPort();
        cfg.transport.signUrl = "http://127.0.0.1:" + std::to_string(server.signPort()) + "/sign";
        cfg.qrLifetime = std::chrono::seconds{10};
        cfg.qrPollInterval = std::chrono::seconds{1};

        std::mutex m;
        std::condition_variable cv;
        bool loginDone = false;
        bool loginSuccess = false;
        bool kicked = false;
        bool online = false;
        std::string kickTitle;
        std::string kickReason;

        session::BotSession bot(loop, cfg);
        bot.setCallbacks({
            .onLoginResult = [&](bool ok, int, std::string) {
                std::lock_guard lock(m);
                loginDone = true;
                loginSuccess = ok;
                cv.notify_all();
            },
            .onOnline = [&]() {
                std::lock_guard lock(m);
                online = true;
                cv.notify_all();
            },
            .onOffline = [&](std::string reason, std::string title, std::string message) {
                std::lock_guard lock(m);
                if (reason == "kicked") {
                    kicked = true;
                    kickTitle = std::move(title);
                    kickReason = std::move(message);
                }
                cv.notify_all();
            },
        });

        const std::array<std::uint8_t, 4> a2{1, 2, 3, 4};
        const std::array<std::uint8_t, 4> d2{5, 6, 7, 8};
        bot.startWithCredentials(10001, "u_synthetic_10001", a2, d2, server.issuedD2Key());
        {
            std::unique_lock lock(m);
            REQUIRE(cv.wait_for(lock, 5s, [&] { return loginDone; }));
        }
        REQUIRE_FALSE(loginSuccess);
        REQUIRE_FALSE(online);
        REQUIRE(bot.state() == session::QrLoginState::Authenticated);

        // Retry with "register success" -> transitions to Online
        {
            std::lock_guard lock(m);
            loginDone = false;
        }
        server.setRegisterMessage("register success");
        bot.retryRegistration();
        {
            std::unique_lock lock(m);
            REQUIRE(cv.wait_for(lock, 5s, [&] { return online; }));
        }
        REQUIRE(bot.isOnline());

        // KickNT drops back offline
        server.sendKickNt(10001, "Notice", "Logged in elsewhere");
        {
            std::unique_lock lock(m);
            REQUIRE(cv.wait_for(lock, 5s, [&] { return kicked; }));
        }
        REQUIRE_FALSE(bot.isOnline());
        REQUIRE(bot.state() == session::QrLoginState::Idle);
        CHECK(kickTitle == "Notice");
        CHECK(kickReason == "Logged in elsewhere");

        // Cancel during stalled sign request cleanly transitions to Cancelled
        server.setHangSign(true);
        {
            std::lock_guard lock(m);
            loginDone = false;
        }
        bot.startQrLogin();
        std::this_thread::sleep_for(50ms);
        bot.cancel();
        bot.logout();
        server.stop();
    }

    loop->quit();
    thread.wait();
}

TEST_CASE("Heartbeat.Alive timeout disconnects and BotSession auto-reconnects cleanly",
          "[session][heartbeat][recovery]") {
    trantor::EventLoopThread thread("hb-alive-recovery");
    thread.run();
    auto* loop = thread.getLoop();

    {
        LoopbackMockServer server(loop);
        server.ignoreHeartbeatAlive(true);
        server.start();

        session::BotSessionConfig cfg;
        cfg.transport.msf.host = "127.0.0.1";
        cfg.transport.msf.port = server.msfPort();
        cfg.transport.signUrl =
            "http://127.0.0.1:" + std::to_string(server.signPort()) + "/sign";
        cfg.transport.heartbeatInterval = 120ms;
        cfg.transport.heartbeatTimeout = 180ms;
        cfg.ssoHeartbeatInterval = 300s;
        cfg.autoReconnect = true;
        cfg.reconnectInitialDelay = 50ms;
        cfg.reconnectMaxDelay = 100ms;

        std::mutex m;
        std::condition_variable cv;
        int onlineCount = 0;
        int offlineCount = 0;
        std::string lastOfflineMsg;

        session::BotSession bot(loop, cfg);
        bot.setCallbacks({
            .onOnline = [&]() {
                std::lock_guard lock(m);
                ++onlineCount;
                cv.notify_all();
            },
            .onOffline = [&](std::string reason, std::string, std::string msg) {
                std::lock_guard lock(m);
                if (reason == "disconnected") {
                    ++offlineCount;
                    lastOfflineMsg = std::move(msg);
                    server.ignoreHeartbeatAlive(false);
                }
                cv.notify_all();
            },
        });

        const std::array<std::uint8_t, 4> a2{1, 2, 3, 4};
        const std::array<std::uint8_t, 4> d2{5, 6, 7, 8};
        bot.startWithCredentials(10001, "u_hb_10001", a2, d2, server.issuedD2Key());

        {
            std::unique_lock lock(m);
            REQUIRE(cv.wait_for(lock, 5s, [&] { return onlineCount >= 1; }));
            REQUIRE(cv.wait_for(lock, 5s, [&] { return offlineCount >= 1 && onlineCount >= 2; }));
            CHECK(lastOfflineMsg.find("heartbeat timeout") != std::string::npos);
        }
        REQUIRE(bot.isOnline());

        bot.logout();
        server.stop();
    }

    loop->quit();
    thread.wait();
}

TEST_CASE("SsoHeartBeat server response interval adapts polling cadence",
          "[session][heartbeat][interval]") {
    trantor::EventLoopThread thread("sso-hb-interval");
    thread.run();
    auto* loop = thread.getLoop();

    {
        LoopbackMockServer server(loop);
        server.setSsoHeartbeatInterval(30);
        server.start();

        session::BotSessionConfig cfg;
        cfg.transport.msf.host = "127.0.0.1";
        cfg.transport.msf.port = server.msfPort();
        cfg.transport.signUrl =
            "http://127.0.0.1:" + std::to_string(server.signPort()) + "/sign";
        cfg.transport.heartbeatInterval = 10s;
        cfg.ssoHeartbeatInterval = 1s;
        cfg.autoReconnect = false;

        std::mutex m;
        std::condition_variable cv;
        bool online = false;

        session::BotSession bot(loop, cfg);
        bot.setCallbacks({
            .onOnline = [&]() {
                std::lock_guard lock(m);
                online = true;
                cv.notify_all();
            },
        });

        const std::array<std::uint8_t, 4> a2{1, 2, 3, 4};
        const std::array<std::uint8_t, 4> d2{5, 6, 7, 8};
        bot.startWithCredentials(10001, "u_interval_10001", a2, d2, server.issuedD2Key());
        {
            std::unique_lock lock(m);
            REQUIRE(cv.wait_for(lock, 5s, [&] { return online; }));
        }
        REQUIRE(server.waitForSsoHeartbeat(2s));
        // If adaptation to 30s did not reschedule away from 1s, another tick would fire within 1.4s.
        std::this_thread::sleep_for(1400ms);
        CHECK(server.ssoHeartbeatCount() == 1);

        bot.logout();
        server.stop();
    }

    loop->quit();
    thread.wait();
}

TEST_CASE("The security handshake and its report wait for login tickets", "[session][channel]") {
    trantor::EventLoopThread thread("early-security-request");
    thread.run();
    auto* loop = thread.getLoop();
    {
        LoopbackMockServer server(loop);
        server.enableMockChannel(true);
        server.enableEarlyA2();
        server.start();
        session::BotSessionConfig cfg;
        cfg.transport.msf.host = "127.0.0.1";
        cfg.transport.msf.port = server.msfPort();
        cfg.transport.signUrl = "http://127.0.0.1:" + std::to_string(server.signPort()) + "/sign";
        cfg.transport.profile.wtloginServerPublicKey.assign(
            server.serverKeys().publicKeyUncompressed.begin(), server.serverKeys().publicKeyUncompressed.end());
        cfg.qrLifetime = 15s;
        cfg.qrPollInterval = 1s;
        std::mutex mutex;
        std::condition_variable cv;
        bool online = false;
        session::BotSession bot(loop, cfg);
        bot.setCallbacks({.onOnline = [&] { std::lock_guard lock(mutex); online = true; cv.notify_all(); }});
        bot.startQrLogin();
        {
            std::unique_lock lock(mutex);
            REQUIRE(cv.wait_for(lock, 10s, [&] { return online; }));
        }
        REQUIRE(server.waitForEarlyA2Completion(5s));
        CHECK(server.earlyA2Authenticated());
        CHECK(server.earlyReportAuthenticated());
        CHECK_FALSE(server.registeredBeforeSecurityCompletion());
        bot.logout();
        server.stop();
    }
    loop->quit();
    thread.wait();
}

TEST_CASE("SecurityChannelProxy relays pre-login and post-login O3 requests and closes on logout",
          "[session][channel]") {
    trantor::EventLoopThread thread("sec-channel-flow");
    thread.run();
    auto* loop = thread.getLoop();

    {
        LoopbackMockServer server(loop);
        server.enableMockChannel(true);
        server.requireSignKey(true);
        server.start();

        session::BotSessionConfig cfg;
        cfg.transport.msf.host = "127.0.0.1";
        cfg.transport.msf.port = server.msfPort();
        cfg.transport.signUrl =
            "http://127.0.0.1:" + std::to_string(server.signPort()) + "/sign";
        cfg.transport.signApiKey = "session-fixture-key";
        cfg.transport.profile.wtloginServerPublicKey.assign(
            server.serverKeys().publicKeyCompressed.begin(),
            server.serverKeys().publicKeyCompressed.end());
        cfg.qrLifetime = 30s;
        cfg.qrPollInterval = 1s;
        cfg.ssoHeartbeatInterval = 300s;

        std::mutex m;
        std::condition_variable cv;
        bool gotQr = false;
        bool online = false;
        std::vector<std::string> diagnostics;

        session::BotSession bot(loop, cfg);
        bot.setCallbacks({
            .onQrCode = [&](std::vector<std::uint8_t>, std::string) {
                std::lock_guard lock(m);
                gotQr = true;
                cv.notify_all();
            },
            .onOnline = [&]() {
                std::lock_guard lock(m);
                online = true;
                cv.notify_all();
            },
            .onDiagnostic = [&](std::string, std::string message) {
                std::lock_guard lock(m);
                diagnostics.push_back(std::move(message));
                cv.notify_all();
            },
        });

        bot.startQrLogin();
        {
            std::unique_lock lock(m);
            REQUIRE(cv.wait_for(lock, 5s, [&] { return gotQr; }));
            REQUIRE(cv.wait_for(lock, 5s, [&] { return online; }));
        }
        REQUIRE(server.waitForChannelCompletions(5s));
        CHECK(server.sawPreChannelSso());
        CHECK(server.sawPostChannelSso());
        CHECK(server.postChannelUinMatched());
        CHECK(server.preChannelCompleted());
        CHECK(server.postChannelCompleted());
        CHECK_FALSE(server.registeredBeforeSecurityCompletion());
        {
            std::lock_guard lock(m);
            CHECK(std::any_of(diagnostics.begin(), diagnostics.end(), [](const std::string& message) {
                return message.find("安全通道初始化完成") != std::string::npos;
            }));
            CHECK(std::any_of(diagnostics.begin(), diagnostics.end(), [](const std::string& message) {
                return message == "安全通道上报请求已响应";
            }));
            for (const auto& message : diagnostics) {
                CHECK(message.find("session-fixture-key") == std::string::npos);
                CHECK(message.find("10001") == std::string::npos);
            }
        }

        bot.logout();
        REQUIRE(server.waitForChannelClose(5s));
        CHECK(server.channelClosed());
        server.stop();
    }

    loop->quit();
    thread.wait();
}


namespace {

#ifdef _WIN32
using TestSocket = SOCKET;
constexpr TestSocket kInvalidSocket = INVALID_SOCKET;
#else
using TestSocket = int;
constexpr TestSocket kInvalidSocket = -1;
#endif

class MockBackupDns {
public:
    MockBackupDns(bool fakeOnly, bool truncate)
        : fakeOnly_(fakeOnly), truncate_(truncate), socket_(socket(AF_INET, SOCK_DGRAM, 0)) {}
    ~MockBackupDns() {
        worker_.request_stop();
        if (worker_.joinable()) worker_.join();
        if (socket_ == kInvalidSocket) return;
#ifdef _WIN32
        closesocket(socket_);
#else
        close(socket_);
#endif
    }

    unsigned short start() {
        if (socket_ == kInvalidSocket) return 0;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(socket_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return 0;
        auto len = static_cast<SocketLength>(sizeof(addr));
        if (getsockname(socket_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return 0;
        worker_ = std::jthread([this](std::stop_token token) {
            while (!token.stop_requested()) {
                fd_set readable;
                FD_ZERO(&readable);
                FD_SET(socket_, &readable);
                timeval wait{0, 50000};
#ifdef _WIN32
                if (select(0, &readable, nullptr, nullptr, &wait) <= 0) continue;
#else
                if (select(socket_ + 1, &readable, nullptr, nullptr, &wait) <= 0) continue;
#endif
                reply();
            }
        });
        return ntohs(addr.sin_port);
    }

    std::atomic<int> queries{0};

    std::string responseFor(std::string_view packet, bool overTcp) const {
        if (packet.size() < 17) return {};
        std::size_t end = 12;
        while (end < packet.size() && packet[end]) {
            end += 1 + static_cast<unsigned char>(packet[end]);
        }
        if (end + 5 > packet.size()) return {};
        const bool truncated = truncate_ && !overTcp;
        const bool isA = !truncated && packet[end + 1] == 0 && packet[end + 2] == 1;
        std::string response(packet.substr(0, end + 5));
        response[2] = static_cast<char>(truncated ? 0x83 : 0x81);
        response[3] = static_cast<char>(0x80);
        response[6] = response[8] = response[9] = response[10] = response[11] = 0;
        response[7] = isA ? 1 : 0;
        if (isA) {
            const std::array<unsigned char, 16> record{
                0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4,
                static_cast<unsigned char>(fakeOnly_ ? 198 : 127),
                static_cast<unsigned char>(fakeOnly_ ? 18 : 0), 0, 1
            };
            response.append(reinterpret_cast<const char*>(record.data()), record.size());
        }
        return response;
    }

private:
#ifdef _WIN32
    using SocketLength = int;
#else
    using SocketLength = socklen_t;
#endif
    void reply() {
        sockaddr_in peer{};
        auto peerLen = static_cast<SocketLength>(sizeof(peer));
        std::array<char, 512> packet{};
        const auto n = recvfrom(socket_, packet.data(), static_cast<int>(packet.size()), 0,
                                reinterpret_cast<sockaddr*>(&peer), &peerLen);
        if (n <= 0) return;
        const auto response = responseFor({packet.data(), static_cast<std::size_t>(n)}, false);
        if (response.empty()) return;
        ++queries;
        sendto(socket_, response.data(), static_cast<int>(response.size()), 0,
               reinterpret_cast<sockaddr*>(&peer), peerLen);
    }
    bool fakeOnly_;
    bool truncate_;
    TestSocket socket_;
    std::jthread worker_;
};

} // namespace

TEST_CASE("MsfClient uses numeric backup DNS when system DNS cannot resolve the endpoint",
          "[msf][dns]") {
    const int scenario = GENERATE(0, 1, 2);
    const bool fakeOnly = scenario == 1;
    const bool truncate = scenario == 2;
    trantor::EventLoopThread thread("msf-dns-test");
    thread.run();
    auto* loop = thread.getLoop();
    MockBackupDns dns(fakeOnly, truncate);
    const auto dnsPort = dns.start();
    REQUIRE(dnsPort != 0);
    std::atomic<int> tcpQueries{0};
    trantor::TcpServer dnsTcp(loop, trantor::InetAddress("127.0.0.1", dnsPort), "MockDnsTcp", true, false);
    dnsTcp.setRecvMessageCallback([&](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
        while (buf->readableBytes() >= 2) {
            const auto length = static_cast<std::size_t>(
                (static_cast<unsigned char>(buf->peek()[0]) << 8) |
                static_cast<unsigned char>(buf->peek()[1]));
            if (buf->readableBytes() < length + 2) return;
            const auto response = dns.responseFor({buf->peek() + 2, length}, true);
            buf->retrieve(length + 2);
            if (response.empty()) continue;
            std::string reply{static_cast<char>(response.size() >> 8), static_cast<char>(response.size() & 255)};
            reply += response;
            ++tcpQueries;
            conn->send(reply);
        }
    });

    trantor::TcpServer msfServer(loop, trantor::InetAddress("127.0.0.1", 0), "MockMsf", true, false);
    std::promise<void> started;
    auto startedFuture = started.get_future();
    loop->runInLoop([&] { dnsTcp.start(); msfServer.start(); started.set_value(); });
    startedFuture.wait();

    {
        std::promise<std::string> ready;
        auto result = ready.get_future();
        msf::MsfClient client(loop);
        msf::MsfOptions opts;
        opts.host = "msf.example.test";
        opts.port = msfServer.address().toPort();
        opts.backupDnsServers = "127.0.0.1:" + std::to_string(dnsPort);
        client.start(opts, [&](std::string error) { ready.set_value(std::move(error)); });
        REQUIRE(result.wait_for(5s) == std::future_status::ready);
        const auto error = result.get();
        INFO(error);
        CHECK(dns.queries.load() > 0);
        CHECK((tcpQueries.load() > 0) == truncate);
        if (fakeOnly) {
            CHECK(error.find("backup DNS: only returned fake-IPs") != std::string::npos);
        } else {
            CHECK(error.empty());
        }
    }
    std::promise<void> stopped;
    auto stoppedFuture = stopped.get_future();
    loop->runInLoop([&] { dnsTcp.stop(); msfServer.stop(); stopped.set_value(); });
    stoppedFuture.wait();
}
