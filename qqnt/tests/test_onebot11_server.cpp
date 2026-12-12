#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/codec/service_frame.hpp"
#include "deepsuki/qqnt/codec/sso.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/net/http_ws_util.hpp"
#include "deepsuki/qqnt/onebot11/cq_codec.hpp"
#include "deepsuki/qqnt/onebot11/server.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"

#include <nlohmann/json.hpp>
#include <openssl/sha.h>
#include <trantor/net/EventLoopThread.h>
#include <trantor/net/TcpClient.h>
#include <trantor/net/TcpConnection.h>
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
    int32_t retcode,
    std::string_view extra,
    std::span<const uint8_t> body,
    std::span<const uint8_t, 16> d2Key,
    std::string_view uin = "10001") {
    codec::Writer head;
    head.i32(seq);
    head.i32(retcode);
    head.pref32Incl(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(extra.data()), extra.size()));
    head.pref32Incl(std::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(cmd.data()), cmd.size()));
    head.pref32Incl({});
    head.i32(0);
    head.pref32Incl({});

    const auto sso = codec::buildSsoFrame(head.data(), body);
    return codec::buildServiceFrame(
        codec::ServiceProtocol::Protocol12, codec::EncryptType::D2Key, uin, seq, sso, d2Key, {});
}

class Ob11MockMsf {
public:
    explicit Ob11MockMsf(trantor::EventLoop* loop)
        : msfServer_(loop, trantor::InetAddress("127.0.0.1", 0), "OB11MockMSF", true, false),
          signServer_(loop, trantor::InetAddress("127.0.0.1", 0), "OB11MockSign", true, false) {}

    ~Ob11MockMsf() {
        msfServer_.stop();
        signServer_.stop();
    }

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
                    const uint32_t total =
                        codec::loadBe32(reinterpret_cast<const uint8_t*>(msfBuf_.data()));
                    if (total < 4 || msfBuf_.size() < total) {
                        break;
                    }
                    std::vector<uint8_t> frame(msfBuf_.begin(), msfBuf_.begin() + total);
                    msfBuf_.erase(0, total);
                    handleMsfFrame(conn, frame);
                }
            });
        signServer_.setRecvMessageCallback(
            [](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
                buf->retrieveAll();
                const std::string body = R"({"sign":"0102","token":"0304","extra":"0506"})";
                const std::string resp =
                    "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
                conn->send(resp);
            });
        msfServer_.start();
        signServer_.start();
    }

    uint16_t msfPort() const { return msfServer_.address().toPort(); }
    uint16_t signPort() const { return signServer_.address().toPort(); }
    std::array<uint8_t, 16> d2Key{};

    void pushGroupMessage(uint64_t groupUin, uint64_t senderUin, uint64_t seq, std::string_view text) {
        ProtoWriter msg;
        msg.nestedField(1, [&](ProtoWriter& rh) {
            rh.varintField(1, senderUin);
            rh.stringField(2, "u_sender");
            rh.varintField(5, 10001);
            rh.nestedField(8, [&](ProtoWriter& grp) {
                grp.varintField(1, groupUin);
                grp.stringField(4, "SenderCard");
            });
        });
        msg.nestedField(2, [&](ProtoWriter& ch) {
            ch.varintField(1, 82);
            ch.varintField(4, 98765);
            ch.varintField(5, seq);
            ch.varintField(6, 1700000500);
        });
        msg.nestedField(3, [&](ProtoWriter& body) {
            body.nestedField(1, [&](ProtoWriter& rt) {
                rt.nestedField(2, [&](ProtoWriter& elem) {
                    elem.nestedField(1, [&](ProtoWriter& t) {
                        t.stringFieldAlways(1, text);
                    });
                });
            });
        });

        ProtoWriter push;
        push.messageField(1, msg.data());
        push.boolField(5, true);

        trantor::TcpConnectionPtr conn;
        {
            std::lock_guard lock(mutex_);
            conn = msfConn_;
        }
        if (conn && conn->connected()) {
            auto frame = buildSsoReplyFrame(
                0, "trpc.msg.olpush.OlPushService.MsgPush", 0, "", push.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(frame.data()), frame.size());
        }
    }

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

        if (parsed->protocol == codec::ServiceProtocol::Protocol13) {
            codec::Reader hr(headSpan);
            std::string cmd;
            if (hr.pref32Incl(cmd) && cmd == "Heartbeat.Alive") {
                auto rep = buildSsoReplyFrame(
                    parsed->sequence, cmd, 0, "", bodySpan, d2Key);
                conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
            }
            return;
        }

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
            rsp.nestedField(7, [](ProtoWriter& reg) {
                reg.stringFieldAlways(2, "register success");
            }, true);
            auto rep = buildSsoReplyFrame(seq, cmd, 0, "", rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "OidbSvcTrpcTcp.0xfe5_2") {
            ProtoWriter body;
            body.nestedField(2, [](ProtoWriter& g) {
                g.varintField(3, 666001);
                g.nestedField(4, [](ProtoWriter& info) {
                    info.varintField(3, 200);
                    info.varintField(4, 15);
                    info.stringField(5, "OB11TestGroup");
                });
            });
            auto oidb = protocol::encodeOidb(0xfe5, 2, body.data());
            auto rep = buildSsoReplyFrame(seq, cmd, 0, "", oidb, d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "OidbSvcTrpcTcp.0xcd4_1") {
            auto request = protocol::decodeOidb(bodySpan);
            REQUIRE(request.has_value());
            CHECK(request->command == 0xcd4);
            CHECK(request->service == 1);
            auto oidb = protocol::encodeOidb(0xcd4, 1, {});
            auto rep = buildSsoReplyFrame(seq, cmd, 0, "", oidb, d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "trpc.group.long_msg_interface.MsgService.SsoSendLongMsg") {
            ProtoWriter rsp;
            rsp.nestedField(2, [](ProtoWriter& result) { result.stringField(3, "mock-forward-resid"); });
            auto rep = buildSsoReplyFrame(seq, cmd, 0, "", rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "MessageSvc.PbSendMsg") {
            ProtoWriter rsp;
            rsp.varintField(1, 0);
            rsp.varintField(3, 1700000510);
            rsp.varintField(11, 7771);
            rsp.varintField(14, 1001);
            auto rep = buildSsoReplyFrame(seq, cmd, 0, "", rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "trpc.msg.msg_svc.MsgService.SsoGroupRecallMsg") {
            auto rep = buildSsoReplyFrame(seq, cmd, 0, "", {}, d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "trpc.qq_new_tech.status_svc.StatusService.UnRegister") {
            ProtoWriter rsp;
            rsp.stringField(2, "bye");
            auto rep = buildSsoReplyFrame(seq, cmd, 0, "", rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        }
    }

    trantor::TcpServer msfServer_;
    trantor::TcpServer signServer_;
    std::mutex mutex_;
    trantor::TcpConnectionPtr msfConn_;
    std::string msfBuf_;
};

std::string sendRawHttpRequest(trantor::EventLoop* loop, uint16_t port, std::string rawReq) {
    auto promise = std::make_shared<std::promise<std::string>>();
    auto future = promise->get_future();
    auto acc = std::make_shared<std::string>();
    auto client = std::make_shared<trantor::TcpClient>(
        loop, trantor::InetAddress("127.0.0.1", port), "TestHttpClient");
    loop->runInLoop([client, promise, acc, rawReq = std::move(rawReq)]() mutable {
        client->setConnectionCallback([rawReq = std::move(rawReq), promise, acc](
                                          const trantor::TcpConnectionPtr& conn) {
            if (conn->connected()) {
                conn->send(rawReq);
            } else {
                promise->set_value(*acc);
            }
        });
        client->setMessageCallback([acc](const trantor::TcpConnectionPtr&, trantor::MsgBuffer* buf) {
            acc->append(buf->peek(), buf->readableBytes());
            buf->retrieveAll();
        });
        client->connect();
    });
    REQUIRE(future.wait_for(5s) == std::future_status::ready);
    return future.get();
}

std::vector<uint8_t> buildMaskedClientTextFrame(std::string_view text) {
    std::vector<uint8_t> out;
    out.push_back(0x81);
    if (text.size() < 126) {
        out.push_back(static_cast<uint8_t>(0x80 | text.size()));
    } else {
        out.push_back(static_cast<uint8_t>(0x80 | 126));
        out.push_back(static_cast<uint8_t>((text.size() >> 8) & 0xFF));
        out.push_back(static_cast<uint8_t>(text.size() & 0xFF));
    }
    const std::array<uint8_t, 4> key{0x11, 0x22, 0x33, 0x44};
    out.insert(out.end(), key.begin(), key.end());
    for (size_t i = 0; i < text.size(); ++i) {
        out.push_back(static_cast<uint8_t>(text[i]) ^ key[i & 3U]);
    }
    return out;
}

std::vector<std::string> parseServerWsTextFrames(std::string& buf) {
    std::vector<std::string> frames;
    while (buf.size() >= 2) {
        const uint8_t b1 = static_cast<uint8_t>(buf[1]);
        uint64_t len = b1 & 0x7FU;
        size_t hdr = 2;
        if (len == 126) {
            if (buf.size() < 4) break;
            len = (static_cast<uint64_t>(static_cast<uint8_t>(buf[2])) << 8) |
                  static_cast<uint8_t>(buf[3]);
            hdr = 4;
        }
        if (buf.size() < hdr + len) {
            break;
        }
        frames.emplace_back(buf.substr(hdr, static_cast<size_t>(len)));
        buf.erase(0, hdr + static_cast<size_t>(len));
    }
    return frames;
}

}  // namespace

TEST_CASE("CQ codec converts array and CQ-string messages bidirectionally with proper escaping") {
    const std::string cq =
        "hello &amp; &#91;test&#93;[CQ:at,qq=12345][CQ:face,id=14][CQ:reply,id=99][CQ:json,data={\"a\":1&#44;\"b\":2}]";
    const auto segs = onebot11::parseCqString(cq);
    REQUIRE(segs.size() == 5);
    CHECK(segs[0].kind == protocol::SegmentKind::Text);
    CHECK(segs[0].text == "hello & [test]");
    CHECK(segs[1].kind == protocol::SegmentKind::Mention);
    CHECK(segs[1].targetUin == 12345);
    CHECK(segs[2].kind == protocol::SegmentKind::Face);
    CHECK(segs[2].faceId == 14);
    CHECK(segs[3].kind == protocol::SegmentKind::Reply);
    CHECK(segs[3].replySeq == 99);
    CHECK(segs[4].kind == protocol::SegmentKind::LightApp);
    CHECK(segs[4].appPayload == "{\"a\":1,\"b\":2}");

    const std::string roundTrip = onebot11::segmentsToCqString(segs);
    const auto segs2 = onebot11::parseCqString(roundTrip);
    REQUIRE(segs2.size() == 5);
    CHECK(segs2[0].text == segs[0].text);
    CHECK(segs2[4].appPayload == segs[4].appPayload);

    const auto arrJson = onebot11::segmentsToJsonArray(segs);
    auto fromJson = onebot11::parseMessageJson(arrJson);
    REQUIRE(fromJson.has_value());
    REQUIRE(fromJson->size() == 5);
    CHECK((*fromJson)[1].targetUin == 12345);
}

TEST_CASE("management listener isolates actions and requires header authentication") {
    trantor::EventLoopThread loopThread;
    loopThread.run();
    auto* loop = loopThread.getLoop();
    std::shared_ptr<session::BotSession> sess;
    std::shared_ptr<runtime::BotClient> client;
    std::unique_ptr<onebot11::OneBot11Server> server;
    std::promise<void> started;
    auto ready = started.get_future();
    loop->runInLoop([&] {
        sess = std::make_shared<session::BotSession>(loop, session::BotSessionConfig{});
        client = std::make_shared<runtime::BotClient>(sess);
        onebot11::OneBot11Config config;
        config.host = "127.0.0.1";
        config.httpPort = 0;
        config.enableWs = false;
        config.enableHeartbeats = false;
        config.managementOnly = true;
        config.accessToken = "fixture-management-token";
        config.managementHandler = [](const std::string& action, const nlohmann::json&)
            -> std::expected<nlohmann::json, std::string> {
            if (action == "management/status") return nlohmann::json{{"online", false}};
            return std::unexpected("unknown action");
        };
        server = std::make_unique<onebot11::OneBot11Server>(loop, client, config);
        server->start();
        started.set_value();
    });
    REQUIRE(ready.wait_for(3s) == std::future_status::ready);
    const auto port = server->httpPort();
    REQUIRE(port != 0);
    CHECK(sendRawHttpRequest(loop, port, "GET /management/status HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n").find("401 Unauthorized") != std::string::npos);
    CHECK(sendRawHttpRequest(loop, port, "GET /management/status?access_token=fixture-management-token HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n").find("401 Unauthorized") != std::string::npos);
    const std::string header = "Authorization: Bearer fixture-management-token\r\nConnection: close\r\n\r\n";
    const auto ok = sendRawHttpRequest(loop, port, "GET /management/status HTTP/1.1\r\nHost: localhost\r\n" + header);
    CHECK(ok.find("\"online\":false") != std::string::npos);
    const auto browser = sendRawHttpRequest(loop, port, "GET /management/status HTTP/1.1\r\nHost: localhost\r\nOrigin: https://example.test\r\n" + header);
    CHECK(browser.find("403 Forbidden") != std::string::npos);
    const auto denied = sendRawHttpRequest(loop, port, "GET /get_login_info HTTP/1.1\r\nHost: localhost\r\n" + header);
    CHECK(denied.find("405 Method Not Allowed") != std::string::npos);
    std::promise<void> stopped;
    auto done = stopped.get_future();
    loop->runInLoop([&] { server->stop(); server.reset(); client.reset(); sess.reset(); stopped.set_value(); });
    REQUIRE(done.wait_for(3s) == std::future_status::ready);
}

TEST_CASE("OneBot11Server serves authenticated HTTP API, Forward WebSocket actions, and event pushes") {
    trantor::EventLoopThread loopThread;
    loopThread.run();
    auto* loop = loopThread.getLoop();

    Ob11MockMsf mock(loop);
    mock.d2Key = {2, 4, 6, 8, 10, 12, 14, 16, 1, 3, 5, 7, 9, 11, 13, 15};

    session::BotSessionConfig sessCfg;
    sessCfg.transport.msf.host = "127.0.0.1";
    sessCfg.ssoHeartbeatInterval = 300s;

    onebot11::OneBot11Config obCfg;
    obCfg.host = "127.0.0.1";
    obCfg.httpPort = 0;
    obCfg.wsPort = 0;
    obCfg.sharePort = true;
    obCfg.accessToken = "secret-token-xyz";
    obCfg.enableHeartbeats = false;

    std::shared_ptr<session::BotSession> sess;
    std::shared_ptr<runtime::BotClient> client;
    std::unique_ptr<onebot11::OneBot11Server> server;
    std::unique_ptr<onebot11::OneBot11Server> secondServer;
    std::unique_ptr<trantor::TcpServer> webhook;
    std::promise<std::string> webhookPromise;
    auto webhookFuture = webhookPromise.get_future();
    std::atomic<bool> webhookSeen{false};
    std::string webhookBuffer;

    std::promise<void> onlinePromise;
    auto onlineFuture = onlinePromise.get_future();

    std::promise<void> initPromise;
    auto initFuture = initPromise.get_future();
    loop->runInLoop([&]() {
        mock.start();
        webhook = std::make_unique<trantor::TcpServer>(loop, trantor::InetAddress("127.0.0.1", 0), "webhook", true, false);
        webhook->setRecvMessageCallback([&](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buffer) {
            webhookBuffer.append(buffer->peek(), buffer->readableBytes());
            buffer->retrieveAll();
            if (webhookBuffer.find("\r\n\r\n") != std::string::npos) {
                if (!webhookSeen.exchange(true)) webhookPromise.set_value(webhookBuffer);
                conn->send("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            }
        });
        webhook->start();
        obCfg.httpPostUrls = {"http://localhost:" + std::to_string(webhook->address().toPort()) + "/event"};
        obCfg.webhookSecret = "webhook-secret";
        sessCfg.transport.msf.port = mock.msfPort();
        sessCfg.transport.signUrl =
            "http://127.0.0.1:" + std::to_string(mock.signPort()) + "/sign";

        sess = std::make_shared<session::BotSession>(loop, sessCfg);
        client = std::make_shared<runtime::BotClient>(sess);
        server = std::make_unique<onebot11::OneBot11Server>(loop, client, obCfg);
        server->start();
        auto secondConfig = obCfg;
        secondConfig.httpPostUrls.clear();
        secondConfig.accessToken = "second-token";
        secondConfig.postFormat = "string";
        secondServer = std::make_unique<onebot11::OneBot11Server>(loop, client, secondConfig);
        secondServer->start();

        // Preserve server's onOnline hook while waking test when online
        initPromise.set_value();
    });
    REQUIRE(initFuture.wait_for(3s) == std::future_status::ready);
    const uint16_t port = server->httpPort();
    REQUIRE(port != 0);
    REQUIRE(server->wsPort() == port);
    REQUIRE(secondServer->httpPort() != 0);
    REQUIRE(secondServer->httpPort() != port);

    // Connect BotSession -> triggers SsoInfoSync -> Online
    std::array<uint8_t, 16> a2 = {0xAA};
    std::array<uint8_t, 16> d2 = {0xDD};
    sess->startWithCredentials(10001, "u_self", a2, d2, mock.d2Key);

    // Poll until isOnline() (avoiding overwriting server callbacks)
    for (int i = 0; i < 50 && !sess->isOnline(); ++i) {
        std::this_thread::sleep_for(50ms);
    }
    REQUIRE(sess->isOnline());
    client->contacts().learnIdentity(20002, "u_sender");
    REQUIRE(webhookFuture.wait_for(5s) == std::future_status::ready);
    const auto webhookRequest = webhookFuture.get();
    CHECK(webhookRequest.find("POST /event HTTP/1.1") != std::string::npos);
    CHECK(webhookRequest.find("Authorization: Bearer secret-token-xyz") != std::string::npos);
    CHECK(webhookRequest.find("X-Signature: sha1=") != std::string::npos);
    (void)onlinePromise;
    (void)onlineFuture;

    // 1. Auth checks: 401 missing token, 403 wrong token
    const std::string unauthResp = sendRawHttpRequest(
        loop, port, "GET /get_status HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    CHECK(unauthResp.find("401 Unauthorized") != std::string::npos);

    const std::string badTokenResp = sendRawHttpRequest(
        loop,
        port,
        "GET /get_status?access_token=wrong HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    CHECK(badTokenResp.find("403 Forbidden") != std::string::npos);
    const auto secondResponse = sendRawHttpRequest(loop, secondServer->httpPort(),
        "GET /get_status HTTP/1.1\r\nHost: 127.0.0.1\r\nAuthorization: Bearer second-token\r\nConnection: close\r\n\r\n");
    CHECK(secondResponse.find("200 OK") != std::string::npos);

    // 2. HTTP POST /send_group_msg
    const std::string sendBody =
        R"({"group_id":666001,"message":[{"type":"text","data":{"text":"hi ob11"}}]})";
    const std::string sendHttpResp = sendRawHttpRequest(
        loop,
        port,
        "POST /send_group_msg HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Authorization: Bearer secret-token-xyz\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: " + std::to_string(sendBody.size()) + "\r\n"
        "Connection: close\r\n\r\n" +
            sendBody);
    CHECK(sendHttpResp.find("200 OK") != std::string::npos);
    const size_t bodySep = sendHttpResp.find("\r\n\r\n");
    REQUIRE(bodySep != std::string::npos);
    const auto sendJson = nlohmann::json::parse(sendHttpResp.substr(bodySep + 4));
    CHECK(sendJson.at("status") == "ok");
    CHECK(sendJson.at("retcode") == 0);
    const int64_t sentMsgId = sendJson.at("data").at("message_id").get<int64_t>();
    REQUIRE(sentMsgId >= 1);

    const std::string typingBody = R"({"user_id":"20002","event_type":1})";
    const auto typingResp = sendRawHttpRequest(
        loop, port, "POST /set_input_status HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "Authorization: Bearer secret-token-xyz\r\nContent-Type: application/json\r\n"
        "Content-Length: " + std::to_string(typingBody.size()) + "\r\nConnection: close\r\n\r\n" + typingBody);
    const auto typingSep = typingResp.find("\r\n\r\n");
    REQUIRE(typingSep != std::string::npos);
    CHECK(nlohmann::json::parse(typingResp.substr(typingSep + 4)).at("status") == "ok");

    // AstrBot's node sender IDs are strings, even when group_id is numeric.
    const std::string forwardBody =
        R"({"group_id":666001,"messages":[{"type":"node","data":{"uin":"10001","name":"bot","content":[{"type":"text","data":{"text":"first"}}]}},{"type":"node","data":{"user_id":10001,"nickname":"bot","content":"second"}}]})";
    const std::string forwardResp = sendRawHttpRequest(
        loop, port,
        "POST /send_group_forward_msg HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "Authorization: Bearer secret-token-xyz\r\nContent-Type: application/json\r\n"
        "Content-Length: " + std::to_string(forwardBody.size()) +
        "\r\nConnection: close\r\n\r\n" + forwardBody);
    const size_t forwardSep = forwardResp.find("\r\n\r\n");
    REQUIRE(forwardSep != std::string::npos);
    const auto forwardJson = nlohmann::json::parse(forwardResp.substr(forwardSep + 4));
    CHECK(forwardJson.at("status") == "ok");
    CHECK(forwardJson.at("data").at("message_id").get<int64_t>() >= 1);

    // A malformed inline image must fail the whole forward, not silently send its text.
    const std::string invalidForwardBody =
        R"({"group_id":666001,"messages":[{"type":"node","data":{"uin":"10001","name":"bot","content":[{"type":"text","data":{"text":"first"}},{"type":"image","data":{"file":"base64://T==="}}]}}]})";
    const std::string invalidForwardResp = sendRawHttpRequest(
        loop, port,
        "POST /send_group_forward_msg HTTP/1.1\r\nHost: 127.0.0.1\r\n"
        "Authorization: Bearer secret-token-xyz\r\nContent-Type: application/json\r\n"
        "Content-Length: " + std::to_string(invalidForwardBody.size()) +
        "\r\nConnection: close\r\n\r\n" + invalidForwardBody);
    const auto invalidForwardSep = invalidForwardResp.find("\r\n\r\n");
    REQUIRE(invalidForwardSep != std::string::npos);
    const auto invalidForwardJson = nlohmann::json::parse(invalidForwardResp.substr(invalidForwardSep + 4));
    CHECK(invalidForwardJson.at("status") == "failed");
    CHECK(invalidForwardJson.at("wording").get<std::string>().starts_with("forward image preparation failed:"));

    // Look up a specific image in a multi-segment message without contacting QQ.
    const auto getImage = [&](const std::string& query) {
        const auto response = sendRawHttpRequest(loop, port,
            "GET /get_image?" + query + " HTTP/1.1\r\nHost: 127.0.0.1\r\n"
            "Authorization: Bearer secret-token-xyz\r\nConnection: close\r\n\r\n");
        const auto sep = response.find("\r\n\r\n");
        REQUIRE(sep != std::string::npos);
        return nlohmann::json::parse(response.substr(sep + 4));
    };
    protocol::BotMessage album;
    album.chatType = protocol::ChatType::Group;
    protocol::MessageSegment photo;
    photo.kind = protocol::SegmentKind::Image;
    photo.fileId = "photo-2";
    photo.fileName = "sample.jpg";
    photo.fileSize = 1234;
    photo.url = "https://example.org/image?id=2&rkey=test";
    album.segments = {protocol::MessageSegment::makeText("album"), photo};
    const auto albumId = client->messageStore().record(album);
    const auto result = getImage("file=photo-2");
    REQUIRE(result.at("retcode") == 0);
    const auto& data = result.at("data");
    CHECK(data.at("url") == photo.url);
    CHECK(data.at("file_name") == photo.fileName);
    CHECK(data.at("file_size") == photo.fileSize);
    CHECK(getImage("file_id=photo-2").at("data") == data);
    CHECK(getImage("file=").at("retcode") == 10002);
    CHECK(getImage("file=missing").at("retcode") == 10004);
    client->messageStore().markRecalledById(albumId);
    CHECK(getImage("file=photo-2").at("retcode") == 10004);

    // 3. HTTP GET /get_group_list
    const std::string grpHttpResp = sendRawHttpRequest(
        loop,
        port,
        "GET /get_group_list?access_token=secret-token-xyz HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\nConnection: close\r\n\r\n");
    const size_t grpSep = grpHttpResp.find("\r\n\r\n");
    REQUIRE(grpSep != std::string::npos);
    const auto grpJson = nlohmann::json::parse(grpHttpResp.substr(grpSep + 4));
    REQUIRE(grpJson.at("retcode") == 0);
    REQUIRE(grpJson.at("data").size() == 1);
    CHECK(grpJson.at("data")[0].at("group_id") == 666001);
    CHECK(grpJson.at("data")[0].at("group_name") == "OB11TestGroup");

    // 4. Forward WebSocket client: receive lifecycle + pushed message + invoke get_msg via echo
    auto wsClient = std::make_shared<trantor::TcpClient>(
        loop, trantor::InetAddress("127.0.0.1", port), "TestOB11WSClient");
    std::mutex wsMtx;
    std::string wsBuf;
    bool wsUpgraded = false;
    std::promise<nlohmann::json> pushedMsgPromise;
    auto pushedMsgFuture = pushedMsgPromise.get_future();
    std::promise<nlohmann::json> echoReplyPromise;
    auto echoReplyFuture = echoReplyPromise.get_future();
    std::atomic<bool> gotPush{false};
    std::atomic<bool> gotEcho{false};

    loop->runInLoop([&]() {
        wsClient->setConnectionCallback([&](const trantor::TcpConnectionPtr& conn) {
            if (conn->connected()) {
                conn->send(
                    "GET / HTTP/1.1\r\n"
                    "Host: 127.0.0.1\r\n"
                    "Upgrade: websocket\r\n"
                    "Connection: Upgrade\r\n"
                    "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
                    "Sec-WebSocket-Version: 13\r\n"
                    "Authorization: Bearer secret-token-xyz\r\n\r\n");
            }
        });
        wsClient->setMessageCallback([&](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
            std::lock_guard lock(wsMtx);
            wsBuf.append(buf->peek(), buf->readableBytes());
            buf->retrieveAll();
            if (!wsUpgraded) {
                const size_t hdrEnd = wsBuf.find("\r\n\r\n");
                if (hdrEnd == std::string::npos) return;
                wsBuf.erase(0, hdrEnd + 4);
                wsUpgraded = true;
                // Send WS API action get_msg with echo
                const nlohmann::json req = {
                    {"action", "get_msg"},
                    {"params", {{"message_id", sentMsgId}}},
                    {"echo", "e1"},
                };
                auto f = buildMaskedClientTextFrame(req.dump());
                conn->send(reinterpret_cast<const char*>(f.data()), f.size());
            }
            for (const auto& raw : parseServerWsTextFrames(wsBuf)) {
                auto j = nlohmann::json::parse(raw, nullptr, false);
                if (!j.is_object()) continue;
                if (j.contains("echo") && j["echo"] == "e1" && !gotEcho.exchange(true)) {
                    echoReplyPromise.set_value(j);
                } else if (j.contains("post_type") && j["post_type"] == "message" &&
                           !gotPush.exchange(true)) {
                    pushedMsgPromise.set_value(j);
                }
            }
        });
        wsClient->connect();
    });

    REQUIRE(echoReplyFuture.wait_for(5s) == std::future_status::ready);
    const auto echoReply = echoReplyFuture.get();
    CHECK(echoReply.at("retcode") == 0);
    CHECK(echoReply.at("data").at("message_id") == sentMsgId);
    CHECK(echoReply.at("data").at("raw_message") == "hi ob11");

    // Trigger inbound group push from Mock MSF -> check Forward WS receives OB11 message event
    loop->runInLoop([&]() {
        mock.pushGroupMessage(666001, 20002, 888, "incoming hello");
    });
    REQUIRE(pushedMsgFuture.wait_for(5s) == std::future_status::ready);
    const auto pushed = pushedMsgFuture.get();
    CHECK(pushed.at("post_type") == "message");
    CHECK(pushed.at("message_type") == "group");
    CHECK(pushed.at("group_id") == 666001);
    CHECK(pushed.at("user_id") == 20002);
    CHECK(pushed.at("raw_message") == "incoming hello");

    // Clean teardown on loop
    std::promise<void> stopPromise;
    auto stopFuture = stopPromise.get_future();
    loop->runInLoop([&]() {
        wsClient->disconnect();
        wsClient.reset();
        server->stop();
        server.reset();
        secondServer->stop();
        secondServer.reset();
        webhook->stop();
        webhook.reset();
        client.reset();
        sess.reset();
        stopPromise.set_value();
    });
    REQUIRE(stopFuture.wait_for(3s) == std::future_status::ready);
}

TEST_CASE("reverse WebSocket retries after an initially refused connection") {
    trantor::EventLoopThread thread;
    thread.run();
    auto* loop = thread.getLoop();
    Ob11MockMsf mock(loop);
    mock.d2Key.fill(0x41);
    std::promise<uint16_t> portPromise;
    auto portFuture = portPromise.get_future();
    loop->runInLoop([&]() {
        mock.start();
        trantor::TcpServer reservation(loop, trantor::InetAddress("127.0.0.1", 0), "reservation", true, false);
        reservation.start();
        const auto port = reservation.address().toPort();
        reservation.stop();
        portPromise.set_value(port);
    });
    REQUIRE(portFuture.wait_for(3s) == std::future_status::ready);
    const auto port = portFuture.get();
    REQUIRE(port != 0);

    session::BotSessionConfig sessionConfig;
    sessionConfig.transport.msf.host = "127.0.0.1";
    sessionConfig.transport.msf.port = mock.msfPort();
    sessionConfig.transport.signUrl = "http://127.0.0.1:" + std::to_string(mock.signPort()) + "/sign";
    auto session = std::make_shared<session::BotSession>(loop, sessionConfig);
    auto client = std::make_shared<runtime::BotClient>(session);
    std::array<uint8_t, 16> a2{0xaa}, d2{0xdd};
    session->startWithCredentials(10001, "u_self", a2, d2, mock.d2Key);
    for (int i = 0; i < 100 && !session->isOnline(); ++i) std::this_thread::sleep_for(50ms);
    REQUIRE(session->isOnline());

    onebot11::OneBot11Config config;
    config.enableHttp = false;
    config.enableWs = false;
    config.enableHeartbeats = false;
    config.reverseWsReconnectMs = 200;
    config.reverseWsUrls = {"ws://localhost:" + std::to_string(port) + "/ws"};
    auto server = std::make_unique<onebot11::OneBot11Server>(loop, client, config);
    std::promise<void> started;
    loop->runInLoop([&]() { server->start(); started.set_value(); });
    REQUIRE(started.get_future().wait_for(3s) == std::future_status::ready);
    std::this_thread::sleep_for(600ms);

    std::promise<std::string> handshake;
    auto handshakeFuture = handshake.get_future();
    std::atomic<bool> seen{false};
    std::promise<void> lifecycle;
    auto lifecycleFuture = lifecycle.get_future();
    std::atomic<bool> lifecycleSeen{false};
    std::string handshakeBuffer;
    std::unique_ptr<trantor::TcpServer> listener;
    loop->runInLoop([&]() {
        listener = std::make_unique<trantor::TcpServer>(
            loop, trantor::InetAddress("127.0.0.1", port), "late-listener", true, false);
        listener->setRecvMessageCallback([&](const auto& conn, trantor::MsgBuffer* buffer) {
            const std::string request(buffer->peek(), buffer->readableBytes());
            buffer->retrieveAll();
            if (seen.load()) {
                if (!request.empty() && !lifecycleSeen.exchange(true)) lifecycle.set_value();
                return;
            }
            handshakeBuffer += request;
            if (handshakeBuffer.find("\r\n\r\n") == std::string::npos) return;
            const std::string prefix = "Sec-WebSocket-Key: ";
            const auto start = handshakeBuffer.find(prefix);
            REQUIRE(start != std::string::npos);
            const auto keyStart = start + prefix.size();
            const auto keyEnd = handshakeBuffer.find("\r\n", keyStart);
            REQUIRE(keyEnd != std::string::npos);
            const auto accept = net::computeWsAcceptKey(handshakeBuffer.substr(keyStart, keyEnd - keyStart));
            conn->send("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + accept + "\r\n\r\n");
            seen.store(true);
            handshake.set_value(handshakeBuffer);
        });
        listener->start();
    });
    REQUIRE(handshakeFuture.wait_for(5s) == std::future_status::ready);
    CHECK(handshakeFuture.get().find("X-Self-ID: 10001") != std::string::npos);
    REQUIRE(lifecycleFuture.wait_for(5s) == std::future_status::ready);
    std::promise<void> destroyed;
    loop->runInLoop([&]() {
        server->stop();
        server.reset();
        listener->stop();
        listener.reset();
        client.reset();
        session.reset();
        destroyed.set_value();
    });
    REQUIRE(destroyed.get_future().wait_for(3s) == std::future_status::ready);
}

TEST_CASE("OneBot and its sibling endpoint report self messages independently") {
    trantor::EventLoopThread loopThread;
    loopThread.run();
    auto* loop = loopThread.getLoop();
    Ob11MockMsf mock(loop);
    mock.d2Key.fill(0x21);

    std::mutex logMutex;
    std::string hiddenLog;
    std::string shownLog;
    std::unique_ptr<trantor::TcpServer> hiddenHook;
    std::unique_ptr<trantor::TcpServer> shownHook;
    std::shared_ptr<session::BotSession> sess;
    std::shared_ptr<runtime::BotClient> client;
    std::unique_ptr<onebot11::OneBot11Server> hidden;
    std::unique_ptr<onebot11::OneBot11Server> shown;

    std::promise<void> ready;
    loop->runInLoop([&]() {
        mock.start();
        auto arm = [&](std::unique_ptr<trantor::TcpServer>& server, std::string* bucket, const char* name) {
            server = std::make_unique<trantor::TcpServer>(
                loop, trantor::InetAddress("127.0.0.1", 0), name, true, false);
            server->setRecvMessageCallback(
                [bucket, &logMutex](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buffer) {
                    std::lock_guard lock(logMutex);
                    bucket->append(buffer->peek(), buffer->readableBytes());
                    buffer->retrieveAll();
                    if (bucket->find("\r\n\r\n") != std::string::npos) {
                        conn->send("HTTP/1.1 200 OK\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    }
                });
            server->start();
        };
        arm(hiddenHook, &hiddenLog, "hidden-self");
        arm(shownHook, &shownLog, "shown-self");

        session::BotSessionConfig sessCfg;
        sessCfg.transport.msf.host = "127.0.0.1";
        sessCfg.transport.msf.port = mock.msfPort();
        sessCfg.transport.signUrl = "http://127.0.0.1:" + std::to_string(mock.signPort()) + "/sign";
        sessCfg.ssoHeartbeatInterval = 300s;
        sess = std::make_shared<session::BotSession>(loop, sessCfg);
        client = std::make_shared<runtime::BotClient>(sess);

        onebot11::OneBot11Config hiddenCfg;
        hiddenCfg.enableHttp = false;
        hiddenCfg.enableWs = false;
        hiddenCfg.enableHeartbeats = false;
        hiddenCfg.reportSelfMessage = false;
        hiddenCfg.httpPostUrls = {
            "http://127.0.0.1:" + std::to_string(hiddenHook->address().toPort()) + "/event"};
        onebot11::OneBot11Config shownCfg = hiddenCfg;
        shownCfg.reportSelfMessage = true;
        shownCfg.httpPostUrls = {
            "http://127.0.0.1:" + std::to_string(shownHook->address().toPort()) + "/event"};
        hidden = std::make_unique<onebot11::OneBot11Server>(loop, client, hiddenCfg);
        shown = std::make_unique<onebot11::OneBot11Server>(loop, client, shownCfg);
        hidden->start();
        shown->start();
        ready.set_value();
    });
    REQUIRE(ready.get_future().wait_for(3s) == std::future_status::ready);

    std::array<uint8_t, 16> a2{0xaa};
    std::array<uint8_t, 16> d2{0xdd};
    sess->startWithCredentials(10001, "u_self", a2, d2, mock.d2Key);
    for (int i = 0; i < 50 && !sess->isOnline(); ++i) {
        std::this_thread::sleep_for(50ms);
    }
    REQUIRE(sess->isOnline());

    loop->runInLoop([&]() {
        mock.pushGroupMessage(666001, 10001, 41, "from-self");
        mock.pushGroupMessage(666001, 20002, 42, "from-other");
    });
    bool sawSplit = false;
    for (int i = 0; i < 50 && !sawSplit; ++i) {
        std::this_thread::sleep_for(50ms);
        std::lock_guard lock(logMutex);
        sawSplit = hiddenLog.find("\"raw_message\":\"from-other\"") != std::string::npos &&
                   shownLog.find("\"raw_message\":\"from-self\"") != std::string::npos;
    }
    {
        std::lock_guard lock(logMutex);
        CHECK(hiddenLog.find("\"raw_message\":\"from-other\"") != std::string::npos);
        CHECK(hiddenLog.find("\"raw_message\":\"from-self\"") == std::string::npos);
        CHECK(shownLog.find("\"raw_message\":\"from-self\"") != std::string::npos);
        CHECK(shownLog.find("\"raw_message\":\"from-other\"") != std::string::npos);
    }

    std::promise<void> stopped;
    loop->runInLoop([&]() {
        hidden->stop();
        shown->stop();
        hidden.reset();
        shown.reset();
        hiddenHook->stop();
        shownHook->stop();
        client.reset();
        sess.reset();
        stopped.set_value();
    });
    REQUIRE(stopped.get_future().wait_for(3s) == std::future_status::ready);
}
