#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/codec/service_frame.hpp"
#include "deepsuki/qqnt/codec/sso.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/milky/server.hpp"
#include "deepsuki/qqnt/native/qqnt_api.h"
#include "deepsuki/qqnt/protocol/group_operations.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"
#include "deepsuki/qqnt/util/qr_code.hpp"
#include "deepsuki/qqnt/wtlogin/nt_login.hpp"

#include <nlohmann/json.hpp>
#include <trantor/net/EventLoopThread.h>
#include <trantor/net/TcpClient.h>
#include <trantor/net/TcpServer.h>

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <string>
#include <vector>

using namespace deepsuki::qqnt;
using namespace std::chrono_literals;

namespace {

using codec::ProtoWriter;

std::vector<uint8_t> buildSsoReplyFrame(
    int32_t seq,
    std::string_view cmd,
    std::span<const uint8_t> body,
    std::span<const uint8_t, 16> d2Key) {
    codec::Writer head;
    head.i32(seq);
    head.i32(0);
    head.pref32Incl({});
    head.pref32Incl(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(cmd.data()), cmd.size()));
    head.pref32Incl({});
    head.i32(0);
    head.pref32Incl({});
    const auto sso = codec::buildSsoFrame(head.data(), body);
    return codec::buildServiceFrame(
        codec::ServiceProtocol::Protocol12, codec::EncryptType::D2Key, "10001", seq, sso, d2Key, {});
}

class ExtMockMsf {
public:
    explicit ExtMockMsf(trantor::EventLoop* loop)
        : msfServer_(loop, trantor::InetAddress("127.0.0.1", 0), "ExtMockMSF", true, false),
          signServer_(loop, trantor::InetAddress("127.0.0.1", 0), "ExtMockSign", true, false) {}

    ~ExtMockMsf() {
        msfServer_.stop();
        signServer_.stop();
    }

    void start() {
        msfServer_.setConnectionCallback([this](const trantor::TcpConnectionPtr& conn) {
            std::lock_guard lock(mutex_);
            if (conn->connected()) msfConn_ = conn;
            else if (msfConn_ == conn) msfConn_.reset();
        });
        msfServer_.setRecvMessageCallback(
            [this](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
                msfBuf_.append(buf->peek(), buf->readableBytes());
                buf->retrieveAll();
                while (msfBuf_.size() >= 4) {
                    const uint32_t total = codec::loadBe32(reinterpret_cast<const uint8_t*>(msfBuf_.data()));
                    if (total < 4 || msfBuf_.size() < total) break;
                    std::vector<uint8_t> frame(msfBuf_.begin(), msfBuf_.begin() + total);
                    msfBuf_.erase(0, total);
                    handleMsfFrame(conn, frame);
                }
            });
        signServer_.setRecvMessageCallback([](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
            buf->retrieveAll();
            const std::string body = R"({"sign":"0102","token":"0304","extra":"0506"})";
            conn->send(
                "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        });
        msfServer_.start();
        signServer_.start();
    }

    uint16_t msfPort() const { return msfServer_.address().toPort(); }
    uint16_t signPort() const { return signServer_.address().toPort(); }
    std::array<uint8_t, 16> d2Key{};
    std::atomic<int> muteMemberCount{0};
    std::atomic<int> highwayCount{0};

private:
    void handleMsfFrame(const trantor::TcpConnectionPtr& conn, std::span<const uint8_t> frame) {
        auto parsed = codec::parseServiceFrame(frame);
        REQUIRE(parsed.has_value());
        auto plain = codec::decryptServicePayload(*parsed, d2Key);
        REQUIRE(plain.has_value());

        codec::Reader r(*plain);
        std::span<const uint8_t> headSpan;
        std::span<const uint8_t> bodySpan;
        REQUIRE(r.pref32Incl(headSpan));
        REQUIRE(r.pref32Incl(bodySpan));
        if (parsed->protocol == codec::ServiceProtocol::Protocol13) return;

        codec::Reader hr(headSpan);
        int32_t seq = 0;
        int32_t subApp = 0;
        int32_t loc = 0;
        uint8_t b = 0;
        std::span<const uint8_t> zeros;
        std::string tgt;
        std::string cmd;
        REQUIRE(hr.i32(seq));
        REQUIRE(hr.i32(subApp));
        REQUIRE(hr.i32(loc));
        REQUIRE(hr.u8(b));
        REQUIRE(hr.raw(11, zeros));
        REQUIRE(hr.pref32Incl(tgt));
        REQUIRE(hr.pref32Incl(cmd));

        if (cmd == "trpc.msg.register_proxy.RegisterProxy.SsoInfoSync") {
            ProtoWriter rsp;
            rsp.nestedField(7, [](ProtoWriter& reg) { reg.stringFieldAlways(2, "register success"); }, true);
            auto out = buildSsoReplyFrame(seq, cmd, rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        } else if (cmd == "OidbSvcTrpcTcp.0xfe7_3") {
            ProtoWriter memBody;
            memBody.varintField(1, 777001);
            memBody.nestedField(2, [](ProtoWriter& m) {
                m.nestedField(1, [](ProtoWriter& id) {
                    id.stringField(2, "u_target_222");
                    id.varintField(4, 222);
                });
                m.stringField(10, "TargetUser");
            });
            auto out = buildSsoReplyFrame(seq, cmd, protocol::encodeOidb(0xfe7, 3, memBody.data()), d2Key);
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        } else if (cmd == "OidbSvcTrpcTcp.0x1253_1") {
            ++muteMemberCount;
            auto out = buildSsoReplyFrame(seq, cmd, protocol::encodeOidb(0x1253, 1, {}), d2Key);
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        } else if (cmd == "MessageSvc.PbSendMsg") {
            ProtoWriter rsp;
            rsp.varintField(1, 0);
            rsp.varintField(3, 1700000900);
            rsp.varintField(11, 555);
            auto out = buildSsoReplyFrame(seq, cmd, rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        } else if (cmd == "HttpConn.0x6ff_501") {
            ++highwayCount;
            ProtoWriter rsp;
            rsp.nestedField(1281, [](ProtoWriter& sub) {
                sub.bytesField(1, std::vector<uint8_t>{0xDE, 0xAD});
                sub.bytesField(2, std::vector<uint8_t>{0xBE, 0xEF});
                sub.nestedField(3, [](ProtoWriter& sa) {
                    sa.varintField(1, 1);
                    sa.nestedField(2, [](ProtoWriter& addr) {
                        addr.fixed32Field(2, 0x0100007F);  // 127.0.0.1
                        addr.varintField(3, 8080);
                    });
                });
            });
            auto out = buildSsoReplyFrame(seq, cmd, rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        } else if (cmd == "trpc.qq_new_tech.status_svc.StatusService.UnRegister") {
            ProtoWriter rsp;
            rsp.stringField(2, "bye");
            auto out = buildSsoReplyFrame(seq, cmd, rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(out.data()), out.size());
        }
    }

    trantor::TcpServer msfServer_;
    trantor::TcpServer signServer_;
    std::mutex mutex_;
    trantor::TcpConnectionPtr msfConn_;
    std::string msfBuf_;
};

std::string sendHttpPost(trantor::EventLoop* loop, uint16_t port, std::string_view path, std::string_view token, std::string_view jsonBody) {
    auto p = std::make_shared<std::promise<std::string>>();
    auto f = p->get_future();
    auto acc = std::make_shared<std::string>();
    auto cli = std::make_shared<trantor::TcpClient>(loop, trantor::InetAddress("127.0.0.1", port), "MilkyHttpTest");
    std::string req =
        "POST " + std::string(path) + " HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Authorization: Bearer " + std::string(token) + "\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: " + std::to_string(jsonBody.size()) + "\r\n"
        "Connection: close\r\n\r\n" + std::string(jsonBody);
    loop->runInLoop([cli, p, acc, req = std::move(req)]() mutable {
        cli->setConnectionCallback([p, acc, req = std::move(req)](const trantor::TcpConnectionPtr& conn) {
            if (conn->connected()) conn->send(req);
            else p->set_value(*acc);
        });
        cli->setMessageCallback([acc](const trantor::TcpConnectionPtr&, trantor::MsgBuffer* buf) {
            acc->append(buf->peek(), buf->readableBytes());
            buf->retrieveAll();
        });
        cli->connect();
    });
    REQUIRE(f.wait_for(5s) == std::future_status::ready);
    return f.get();
}

}  // namespace

TEST_CASE("Group/social OIDB operations and Highway session encode/decode round-trip") {
    CHECK(protocol::decodeOidb(protocol::buildGroupMuteGlobalOidb(100, true))->command == 0x89a);
    CHECK(protocol::decodeOidb(protocol::buildGroupMuteMemberOidb(100, "u_1", 60))->command == 0x1253);
    CHECK(protocol::decodeOidb(protocol::buildGroupKickMemberOidb(100, "u_1", true, "spam"))->command == 0x8a0);
    CHECK(protocol::decodeOidb(protocol::buildGroupRenameOidb(100, "NewName"))->service == 15);
    CHECK(protocol::decodeOidb(protocol::buildGroupMemberCardOidb(100, "u_1", "Card"))->service == 3);
    CHECK(protocol::decodeOidb(protocol::buildGroupSpecialTitleOidb(100, "u_1", "VIP"))->service == 2);
    CHECK(protocol::decodeOidb(protocol::buildGroupQuitOidb(100))->command == 0x1097);
    CHECK(protocol::decodeOidb(protocol::buildGroupTransferOidb(100, 1, 2))->command == 0x89e);
    CHECK(protocol::decodeOidb(protocol::buildGroupRemarkOidb(100, "Remark"))->command == 0xf16);
    CHECK(protocol::decodeOidb(protocol::buildNudgeOidb(100, 200, true))->command == 0xed3);
    CHECK(protocol::decodeOidb(protocol::buildGroupReactionOidb(100, 5, "14", true))->command == 0x9082);
    CHECK(protocol::decodeOidb(protocol::buildPinGroupOidb(100, true, 1700000000))->service == 1);
    CHECK(protocol::decodeOidb(protocol::buildPinFriendOidb("u_1", false, 0))->service == 18);

    // ClockIn response parse
    ProtoWriter eb7;
    eb7.nestedField(2, [](ProtoWriter& write) {
        write.nestedField(1, [](ProtoWriter& ret) { ret.varintField(1, 0); }, true);
        write.nestedField(2, [](ProtoWriter& done) {
            done.stringField(1, "SignedIn");
            done.stringField(2, "3 days");
            done.stringField(3, "Rank 1");
            done.stringField(3, "1700000500");
            done.stringField(4, "https://qun.qq.com");
        });
    });
    auto clk = protocol::parseGroupClockInOidb(protocol::encodeOidb(0xeb7, 1, eb7.data()));
    REQUIRE(clk.has_value());
    CHECK(clk->isSuccess);
    CHECK(clk->title == "SignedIn");
    CHECK(clk->clockInTime == 1700000500);
}

TEST_CASE("NTLogin P-256 ECDH, AES-256-GCM, SsoKeyExchange, and EasyLogin round-trip") {
    auto clientKeys = wtlogin::generateP256KeyPair();
    auto mockServerKeys = wtlogin::generateP256KeyPair();
    REQUIRE(clientKeys.has_value());
    REQUIRE(mockServerKeys.has_value());

    const std::array<uint8_t, 16> guid{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    auto req = wtlogin::buildSsoKeyExchangeRequest(
        10001, guid, *clientKeys, 1700000000, mockServerKeys->publicUncompressed);
    REQUIRE(req.has_value());

    // Synthetic server derives shared secret & responds with session key + ticket
    auto srvShare = wtlogin::deriveP256SharedSecret(*mockServerKeys, clientKeys->publicUncompressed);
    REQUIRE(srvShare.has_value());

    const std::array<uint8_t, 32> sessionKey{9, 8, 7, 6, 5, 4, 3, 2, 1};
    const std::vector<uint8_t> sessionTicket{0xAA, 0xBB, 0xCC};
    ProtoWriter secretPlain;
    secretPlain.bytesField(1, sessionKey);
    secretPlain.bytesField(2, sessionTicket);
    secretPlain.varintField(3, 3600);
    auto encSecret = wtlogin::aesGcmEncrypt(secretPlain.data(), *srvShare);
    REQUIRE(encSecret.has_value());

    ProtoWriter kexRsp;
    kexRsp.bytesField(1, *encSecret);
    kexRsp.bytesField(3, mockServerKeys->publicUncompressed);

    auto kexSess = wtlogin::parseSsoKeyExchangeResponse(kexRsp.data(), *clientKeys);
    REQUIRE(kexSess.has_value());
    CHECK(kexSess->sessionTicket == sessionTicket);

    auto prof = platform::ClientProfile::windows();
    const std::vector<uint8_t> a1{0x11, 0x22, 0x33};
    auto easyReq = wtlogin::buildNtLoginEasyLoginRequest(10001, "Dev", guid, prof, *kexSess, a1, "ck");
    REQUIRE(easyReq.has_value());

    // Synthetic EasyLogin reply
    ProtoWriter loginPlain;
    loginPlain.nestedField(1, [](ProtoWriter& h) {
        h.nestedField(4, [](ProtoWriter& e) { e.varintField(1, 0); }, true);
        h.nestedField(5, [](ProtoWriter& c) { c.stringField(1, "next-cookie"); });
    }, true);
    loginPlain.nestedField(2, [](ProtoWriter& b) {
        b.nestedField(1, [](ProtoWriter& t) {
            t.bytesField(3, std::vector<uint8_t>{1, 2});
            t.bytesField(4, std::vector<uint8_t>{3, 4});
            t.bytesField(5, std::vector<uint8_t>{5, 6});
            t.bytesField(6, std::vector<uint8_t>{7, 8});
        });
    });
    auto encLoginRsp = wtlogin::aesGcmEncrypt(loginPlain.data(), kexSess->sessionKey);
    REQUIRE(encLoginRsp.has_value());

    ProtoWriter forwardRsp;
    forwardRsp.bytesField(1, sessionTicket);
    forwardRsp.bytesField(3, *encLoginRsp);
    forwardRsp.varintField(4, 1);

    auto parsedEasy = wtlogin::parseNtLoginEasyLoginResponse(forwardRsp.data(), *kexSess);
    REQUIRE(parsedEasy.has_value());
    CHECK(parsedEasy->errCode == 0);
    CHECK(parsedEasy->cookie == "next-cookie");
    CHECK(parsedEasy->tickets.a2 == std::vector<uint8_t>{3, 4});
}

TEST_CASE("MilkyServer and Native C ABI operate cleanly against BotClient") {
    trantor::EventLoopThread loopThread;
    loopThread.run();
    auto* loop = loopThread.getLoop();

    ExtMockMsf mock(loop);
    mock.d2Key = {5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 1, 2, 3, 4};

    session::BotSessionConfig sessCfg;
    sessCfg.transport.msf.host = "127.0.0.1";
    sessCfg.ssoHeartbeatInterval = 300s;

    std::shared_ptr<session::BotSession> sess;
    std::shared_ptr<runtime::BotClient> client;
    std::unique_ptr<milky::MilkyServer> milkyServer;

    std::promise<void> readyPromise;
    auto readyFuture = readyPromise.get_future();
    loop->runInLoop([&]() {
        mock.start();
        sessCfg.transport.msf.port = mock.msfPort();
        sessCfg.transport.signUrl =
            "http://127.0.0.1:" + std::to_string(mock.signPort()) + "/sign";
        sess = std::make_shared<session::BotSession>(loop, sessCfg);
        client = std::make_shared<runtime::BotClient>(sess);

        milky::MilkyConfig mcfg;
        mcfg.host = "127.0.0.1";
        mcfg.port = 0;
        mcfg.accessToken = "milky-tok";
        milkyServer = std::make_unique<milky::MilkyServer>(loop, client, mcfg);
        milkyServer->start();
        readyPromise.set_value();
    });
    REQUIRE(readyFuture.wait_for(3s) == std::future_status::ready);
    const uint16_t mport = milkyServer->port();
    REQUIRE(mport != 0);

    std::array<uint8_t, 16> a2 = {0xAA, 0xBB};
    std::array<uint8_t, 16> d2 = {0xCC, 0xDD};
    sess->startWithCredentials(10001, "u_self", a2, d2, mock.d2Key);
    for (int i = 0; i < 50 && !sess->isOnline(); ++i) {
        std::this_thread::sleep_for(50ms);
    }
    REQUIRE(sess->isOnline());

    // Milky send_group_message + set_group_member_mute
    const std::string sendResp = sendHttpPost(
        loop,
        mport,
        "/api/send_group_message",
        "milky-tok",
        R"({"group_id":777001,"message":[{"type":"text","data":{"text":"milky hi"}}]})");
    const size_t sep1 = sendResp.find("\r\n\r\n");
    REQUIRE(sep1 != std::string::npos);
    auto j1 = nlohmann::json::parse(sendResp.substr(sep1 + 4));
    CHECK(j1.at("status") == "ok");
    CHECK(j1.at("data").at("message_seq") == 555);

    const std::string muteResp = sendHttpPost(
        loop,
        mport,
        "/api/set_group_member_mute",
        "milky-tok",
        R"({"group_id":777001,"user_id":222,"duration":60})");
    const size_t sep2 = muteResp.find("\r\n\r\n");
    REQUIRE(sep2 != std::string::npos);
    auto j2 = nlohmann::json::parse(muteResp.substr(sep2 + 4));
    CHECK(j2.at("retcode") == 0);
    CHECK(mock.muteMemberCount.load() == 1);

    // Highway session fetch via BotSession internal A2
    std::promise<std::expected<protocol::HighwaySessionResult, std::string>> hwPromise;
    auto hwFuture = hwPromise.get_future();
    client->fetchHighwaySession([&](auto res) { hwPromise.set_value(std::move(res)); });
    REQUIRE(hwFuture.wait_for(5s) == std::future_status::ready);
    const auto hwRes = hwFuture.get();
    REQUIRE(hwRes.has_value());
    CHECK(hwRes->sigSession == std::vector<uint8_t>{0xDE, 0xAD});
    REQUIRE(hwRes->serversByServiceType.contains(1));

    // Clean teardown of Milky/BotClient
    std::promise<void> stopPromise;
    auto stopFuture = stopPromise.get_future();
    loop->runInLoop([&]() {
        milkyServer->stop();
        milkyServer.reset();
        client.reset();
        sess.reset();
        stopPromise.set_value();
    });
    REQUIRE(stopFuture.wait_for(3s) == std::future_status::ready);

    // Native C ABI create / invoke / destroy smoke test
    CHECK(ds_qqnt_abi_version() == DS_QQNT_ABI_VERSION);
    ds_qqnt_handle_t native = ds_qqnt_create(R"({"protocol":"linux"})", nullptr, nullptr);
    REQUIRE(native != nullptr);
    CHECK(ds_qqnt_is_online(native) == 0);
    std::promise<std::pair<int32_t, std::string>> nativePromise;
    auto nativeFuture = nativePromise.get_future();
    REQUIRE(ds_qqnt_invoke_onebot11(
                native,
                "get_version_info",
                "{}",
                [](int32_t rc, const char* json, void* ud) {
                    static_cast<std::promise<std::pair<int32_t, std::string>>*>(ud)->set_value(
                        {rc, json ? json : ""});
                },
                &nativePromise) == 0);
    REQUIRE(nativeFuture.wait_for(3s) == std::future_status::ready);
    auto [nrc, njson] = nativeFuture.get();
    CHECK(nrc == 0);
    CHECK(nlohmann::json::parse(njson).at("data").at("app_name") == "DeepSuki-QQNT");
    ds_qqnt_destroy(native);
}

TEST_CASE("QrCode encodes URLs into ISO matrix, terminal half-blocks, and PNG bytes") {
    const std::string shortUrl = "https://ssl.ptlogin2.qq.com/jump?u1=https%3A%2F%2Fqzone.qq.com&daid=5";
    auto qr = util::QrCode::encodeText(shortUrl);
    REQUIRE(qr.has_value());
    CHECK(qr->version() >= 1);
    CHECK(qr->size() == qr->version() * 4 + 17);

    // Top-left finder corners + separators + dark module invariants.
    CHECK(qr->module(0, 0));
    CHECK(qr->module(3, 3));
    CHECK(qr->module(6, 6));
    CHECK_FALSE(qr->module(1, 1));
    CHECK_FALSE(qr->module(7, 7));
    CHECK(qr->module(8, qr->size() - 8));

    const std::string ascii = qr->renderTerminal(util::TerminalQrStyle::AsciiCompat, 1);
    const std::string ansi = qr->renderTerminal(util::TerminalQrStyle::ColorHalfBlock, 1);
    CHECK(ascii.find('#') != std::string::npos);
    CHECK(ansi.find("\x1b[40m") != std::string::npos);

    auto png = qr->encodePng(4, 2);
    REQUIRE(png.has_value());
    REQUIRE(png->size() > 32);
    CHECK((*png)[0] == 0x89);
    CHECK((*png)[1] == 'P');
    CHECK((*png)[2] == 'N');
    CHECK((*png)[3] == 'G');

    // Longer URL exercises version >= 7 with version info and multi-block RS interleaving.
    const std::string longUrl(180, 'A');
    auto bigQr = util::QrCode::encodeText(longUrl);
    REQUIRE(bigQr.has_value());
    CHECK(bigQr->version() >= 7);
    CHECK(bigQr->size() == bigQr->version() * 4 + 17);
}
