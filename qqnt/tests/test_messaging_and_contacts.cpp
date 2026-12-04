#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/codec/service_frame.hpp"
#include "deepsuki/qqnt/codec/sso.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/protocol/contact_services.hpp"
#include "deepsuki/qqnt/protocol/message_codec.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"
#include "deepsuki/qqnt/runtime/bot_client.hpp"
#include "deepsuki/qqnt/version.hpp"

#include <nlohmann/json.hpp>
#include <trantor/net/EventLoopThread.h>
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

class MockMsfRuntimeServer {
public:
    explicit MockMsfRuntimeServer(trantor::EventLoop* loop)
        : loop_(loop),
          msfServer_(loop, trantor::InetAddress("127.0.0.1", 0), "MockRuntimeMSF", true, false),
          signServer_(loop, trantor::InetAddress("127.0.0.1", 0), "MockRuntimeSign", true, false) {}

    ~MockMsfRuntimeServer() {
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
    std::atomic<int> friendPullCount{0};
    std::atomic<int> sendMsgCount{0};
    std::atomic<int> pushAckCount{0};
    std::vector<uint8_t> lastPushAckBody;
    std::vector<uint8_t> lastSendBody;

    std::vector<uint8_t> copyLastSendBody() {
        std::lock_guard lock(mutex_);
        return lastSendBody;
    }

    void pushServerSso(std::string_view cmd, std::span<const uint8_t> payload) {
        trantor::TcpConnectionPtr conn;
        {
            std::lock_guard lock(mutex_);
            conn = msfConn_;
        }
        if (conn && conn->connected()) {
            auto frame = buildSsoReplyFrame(0, cmd, 0, {}, payload, d2Key);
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
            REQUIRE(hr.pref32Incl(cmd));
            if (cmd == "Heartbeat.Alive") {
                auto rep = buildSsoReplyFrame(parsed->sequence, cmd, 0, {}, bodySpan, d2Key);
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
            auto rep = buildSsoReplyFrame(seq, cmd, 0, {}, rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "OidbSvcTrpcTcp.0xfd4_1") {
            ++friendPullCount;
            ProtoWriter body;
            body.varintField(1, 1);
            body.boolField(3, true);
            body.nestedField(101, [](ProtoWriter& f) {
                f.stringField(1, "u_friend_888");
                f.varintField(2, 0);
                f.varintField(3, 888001);
                f.nestedField(10001, [](ProtoWriter& entry) {
                    entry.varintField(1, 1);
                    entry.nestedField(2, [](ProtoWriter& sub) {
                        sub.nestedField(2, [](ProtoWriter& s) {
                            s.varintField(1, 20002);
                            s.stringField(2, "AliceFriend");
                        });
                    });
                });
            });
            auto oidb = protocol::encodeOidb(0xfd4, 1, body.data());
            auto rep = buildSsoReplyFrame(seq, cmd, 0, {}, oidb, d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "MessageSvc.PbSendMsg") {
            {
                std::lock_guard lock(mutex_);
                lastSendBody.assign(bodySpan.begin(), bodySpan.end());
            }
            ++sendMsgCount;
            ProtoWriter rsp;
            rsp.varintField(1, 0);
            rsp.varintField(3, 1700000100);
            rsp.varintField(11, 4201);
            rsp.varintField(14, 1001);
            auto rep = buildSsoReplyFrame(seq, cmd, 0, {}, rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "trpc.msg.olpush.OlPushService.SsoPushAck") {
            {
                std::lock_guard lock(mutex_);
                lastPushAckBody.assign(bodySpan.begin(), bodySpan.end());
            }
            ++pushAckCount;
            auto rep = buildSsoReplyFrame(seq, cmd, 0, {}, {}, d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        } else if (cmd == "trpc.qq_new_tech.status_svc.StatusService.UnRegister") {
            ProtoWriter rsp;
            rsp.stringField(2, "bye");
            auto rep = buildSsoReplyFrame(seq, cmd, 0, {}, rsp.data(), d2Key);
            conn->send(reinterpret_cast<const char*>(rep.data()), rep.size());
        }
    }

    trantor::EventLoop* loop_;
    trantor::TcpServer msfServer_;
    trantor::TcpServer signServer_;
    std::mutex mutex_;
    trantor::TcpConnectionPtr msfConn_;
    std::string msfBuf_;
};

std::vector<uint8_t> buildPlainGroupPush(
    uint64_t groupUin,
    uint64_t senderUin,
    std::string_view senderUid,
    uint64_t seq,
    std::string_view text) {
    ProtoWriter msg;
    msg.nestedField(1, [&](ProtoWriter& rh) {
        rh.varintField(1, senderUin);
        rh.stringField(2, senderUid);
        rh.varintField(5, 10001);
        rh.nestedField(8, [&](ProtoWriter& grp) {
            grp.varintField(1, groupUin);
            grp.stringField(4, "GroupNick");
        });
    });
    msg.nestedField(2, [&](ProtoWriter& ch) {
        ch.varintField(1, 82);
        ch.varintField(4, 123456);
        ch.varintField(5, seq);
        ch.varintField(6, 1700000200);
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
    return push.data();
}

std::vector<uint8_t> buildTestGroupPushPayload(
    uint64_t groupUin,
    uint64_t senderUin,
    std::string_view senderUid,
    uint64_t seq,
    std::string_view text) {
    ProtoWriter msg;
    msg.nestedField(1, [&](ProtoWriter& rh) {
        rh.varintField(1, senderUin);
        rh.stringField(2, senderUid);
        rh.varintField(5, 10001);
        rh.nestedField(8, [&](ProtoWriter& grp) {
            grp.varintField(1, groupUin);
            grp.stringField(4, "GroupNick");
            grp.stringField(7, "TestGroup");
        });
    });
    msg.nestedField(2, [&](ProtoWriter& ch) {
        ch.varintField(1, 82);
        ch.varintField(4, 123456);
        ch.varintField(5, seq);
        ch.varintField(6, 1700000200);
        ch.varintField(11, 77);
        ch.varintField(12, 0x0100000000000001ULL | 123456ULL);
    });
    msg.nestedField(3, [&](ProtoWriter& body) {
        body.nestedField(1, [&](ProtoWriter& rt) {
            rt.nestedField(2, [&](ProtoWriter& elem) {
                elem.nestedField(1, [&](ProtoWriter& t) {
                    t.stringFieldAlways(1, text);
                });
            });
            // Legacy compat + NTV2 CommonElem 48 pair should merge into a single Image segment
            rt.nestedField(2, [](ProtoWriter& elem) {
                elem.nestedField(8, [](ProtoWriter& cf) {
                    cf.stringField(16, "https://gchat.qpic.cn/test-pic");
                    cf.varintField(22, 640);
                    cf.varintField(23, 480);
                });
            });
            rt.nestedField(2, [](ProtoWriter& elem) {
                ProtoWriter msgInfo;
                msgInfo.nestedField(1, [](ProtoWriter& body) {
                    body.nestedField(1, [](ProtoWriter& idx) {
                        idx.nestedField(1, [](ProtoWriter& fi) {
                            fi.varintField(1, 4096);
                            fi.stringField(2, "deadbeef");
                            fi.stringField(4, "photo.png");
                            fi.varintField(6, 640);
                            fi.varintField(7, 480);
                        });
                        idx.stringField(2, "ntv2-file-uuid-1");
                    });
                });
                elem.nestedField(53, [&](ProtoWriter& ce) {
                    ce.varintField(1, 48);
                    ce.bytesField(2, msgInfo.data());
                    ce.varintField(3, 20);
                });
            });
        });
    });

    ProtoWriter push;
    push.messageField(1, msg.data());
    push.boolField(5, true);
    return push.take();
}

}  // namespace

TEST_CASE("Contact OIDB codecs round-trip friends, groups, members, stranger, and notifications") {
    // 1. FetchFriends (0xfd4_1)
    auto reqFriends = protocol::buildFetchFriendsOidb(13, 0, {});
    auto envReqFriends = protocol::decodeOidb(reqFriends);
    REQUIRE(envReqFriends.has_value());
    CHECK(envReqFriends->command == 0xfd4);
    CHECK(envReqFriends->service == 1);

    ProtoWriter friendsBody;
    friendsBody.varintField(1, 9);
    friendsBody.boolField(3, true);
    friendsBody.nestedField(101, [](ProtoWriter& f) {
        f.stringField(1, "u_abc");
        f.varintField(2, 1);
        f.varintField(3, 555666);
        f.nestedField(10001, [](ProtoWriter& biz) {
            biz.varintField(1, 1);
            biz.nestedField(2, [](ProtoWriter& sub) {
                sub.nestedField(1, [](ProtoWriter& n) {
                    n.varintField(1, 20009);
                    n.varintField(2, 2);
                });
                sub.nestedField(1, [](ProtoWriter& n) {
                    n.varintField(1, 20037);
                    n.varintField(2, 21);
                });
                sub.nestedField(2, [](ProtoWriter& s) {
                    s.varintField(1, 20002);
                    s.stringField(2, "Sakura");
                });
                sub.nestedField(2, [](ProtoWriter& s) {
                    s.varintField(1, 103);
                    s.stringField(2, "MyRemark");
                });
            });
        });
    });
    friendsBody.nestedField(102, [](ProtoWriter& cat) {
        cat.varintField(1, 1);
        cat.stringField(2, "Friends");
        cat.varintField(3, 1);
        cat.varintField(4, 0);
    });
    auto parsedFriends = protocol::parseFetchFriendsOidb(
        protocol::encodeOidb(0xfd4, 1, friendsBody.data()));
    REQUIRE(parsedFriends.has_value());
    REQUIRE(parsedFriends->friends.size() == 1);
    CHECK(parsedFriends->friends[0].uin == 555666);
    CHECK(parsedFriends->friends[0].uid == "u_abc");
    CHECK(parsedFriends->friends[0].nickname == "Sakura");
    CHECK(parsedFriends->friends[0].remark == "MyRemark");
    CHECK(parsedFriends->friends[0].gender == protocol::BotGender::Female);
    CHECK(parsedFriends->friends[0].age == 21);
    REQUIRE(parsedFriends->categories.size() == 1);
    CHECK(parsedFriends->categories[0].name == "Friends");

    // 2. FetchGroups (0xfe5_2) + FetchGroupMembers (0xfe7_3)
    CHECK(protocol::decodeOidb(protocol::buildFetchGroupsOidb())->command == 0xfe5);
    ProtoWriter grpBody;
    grpBody.nestedField(2, [](ProtoWriter& g) {
        g.varintField(3, 999888);
        g.nestedField(4, [](ProtoWriter& info) {
            info.nestedField(1, [](ProtoWriter& owner) {
                owner.stringField(2, "u_owner");
            });
            info.varintField(3, 500);
            info.varintField(4, 42);
            info.stringField(5, "DevGroup");
        });
        g.nestedField(5, [](ProtoWriter& custom) {
            custom.varintField(5, 321);
        });
    });
    auto parsedGroups = protocol::parseFetchGroupsOidb(
        protocol::encodeOidb(0xfe5, 2, grpBody.data()));
    REQUIRE(parsedGroups.has_value());
    REQUIRE(parsedGroups->size() == 1);
    CHECK((*parsedGroups)[0].groupUin == 999888);
    CHECK((*parsedGroups)[0].groupName == "DevGroup");
    CHECK((*parsedGroups)[0].memberCount == 42);
    CHECK((*parsedGroups)[0].latestMessageSeq == 321);

    ProtoWriter memBody;
    memBody.varintField(1, 999888);
    memBody.nestedField(2, [](ProtoWriter& m) {
        m.nestedField(1, [](ProtoWriter& id) {
            id.stringField(2, "u_owner");
            id.varintField(4, 111222);
        });
        m.stringField(10, "Leader");
        m.nestedField(11, [](ProtoWriter& c) { c.stringField(2, "AdminCard"); });
        m.nestedField(12, [](ProtoWriter& l) { l.varintField(2, 18); });
        m.varintField(107, 1);
    });
    auto parsedMembers = protocol::parseFetchGroupMembersOidb(
        protocol::encodeOidb(0xfe7, 3, memBody.data()));
    REQUIRE(parsedMembers.has_value());
    REQUIRE(parsedMembers->members.size() == 1);
    CHECK(parsedMembers->members[0].uin == 111222);
    CHECK(parsedMembers->members[0].card == "AdminCard");
    CHECK(parsedMembers->members[0].level == 18);
    CHECK(parsedMembers->members[0].permission == protocol::GroupMemberPermission::Owner);

    // 3. FetchStranger (0xfe1_2)
    auto strangerReq = protocol::decodeOidb(protocol::buildFetchStrangerByUinOidb(777888));
    REQUIRE(strangerReq.has_value());
    CHECK(strangerReq->reserved == 1);

    ProtoWriter strBody;
    strBody.nestedField(1, [](ProtoWriter& b) {
        b.varintField(3, 777888);
        b.nestedField(2, [](ProtoWriter& props) {
            props.nestedField(1, [](ProtoWriter& n) {
                n.varintField(1, 20009);
                n.varintField(2, 1);
            });
            props.nestedField(2, [](ProtoWriter& s) {
                s.varintField(1, 20002);
                s.stringField(2, "StrangerNick");
            });
        });
    });
    auto parsedStranger = protocol::parseFetchStrangerOidb(
        protocol::encodeOidb(0xfe1, 2, strBody.data()));
    REQUIRE(parsedStranger.has_value());
    CHECK(parsedStranger->uin == 777888);
    CHECK(parsedStranger->nickname == "StrangerNick");
    CHECK(parsedStranger->gender == protocol::BotGender::Male);
}

TEST_CASE("Message codec encodes and parses segments, push messages, and 0x2DC/0x210 notices") {
    protocol::OutboundMessageTarget target;
    target.chatType = protocol::ChatType::Group;
    target.groupUin = 123456;

    std::vector<protocol::MessageSegment> segs = {
        protocol::MessageSegment::makeReply(55, 777, "u_777", 1700000000, 999, "quoted"),
        protocol::MessageSegment::makeText("hello "),
        protocol::MessageSegment::makeMention(777, "u_777", "@Alice"),
        protocol::MessageSegment::makeFace(14, false, false),
        protocol::MessageSegment::makeFace(355, true, true),
        protocol::MessageSegment::makeLightApp(R"({"app":"com.tencent.miniapp","prompt":"test"})"),
    };
    const auto sendBytes = protocol::buildSendMsgRequest(target, segs, 77, 8888);
    REQUIRE(!sendBytes.empty());

    // Push message decode including legacy+NTV2 image deduplication
    const auto pushBytes = buildTestGroupPushPayload(123456, 777, "u_777", 99, "hi there");
    auto ev = protocol::parseMsgPush(pushBytes, 10001);
    REQUIRE(ev.has_value());
    REQUIRE(std::holds_alternative<protocol::BotMessage>(*ev));
    const auto& msg = std::get<protocol::BotMessage>(*ev);
    CHECK(msg.chatType == protocol::ChatType::Group);
    CHECK(msg.peerUin == 123456);
    CHECK(msg.senderUin == 777);
    CHECK(msg.sequence == 99);
    REQUIRE(msg.segments.size() == 2);
    CHECK(msg.segments[0].kind == protocol::SegmentKind::Text);
    CHECK(msg.segments[0].text == "hi there");
    CHECK(msg.segments[1].kind == protocol::SegmentKind::Image);
    CHECK(msg.segments[1].fileId == "ntv2-file-uuid-1");
    CHECK(msg.segments[1].url == "https://gchat.qpic.cn/test-pic");

    // 0x2DC Recall notice decode (subType 17)
    ProtoWriter notifyBody;
    notifyBody.varintField(1, 17);
    notifyBody.varintField(4, 123456);
    notifyBody.nestedField(11, [](ProtoWriter& rc) {
        rc.stringField(1, "u_admin");
        rc.nestedField(3, [](ProtoWriter& m) {
            m.varintField(1, 99);
            m.varintField(2, 1700000300);
            m.stringField(6, "u_777");
        });
        rc.nestedField(9, [](ProtoWriter& tip) {
            tip.stringField(2, "withdrawn");
        });
    });
    const auto notifyBytes = notifyBody.data();
    std::vector<uint8_t> prefixed;
    prefixed.push_back(0x00);
    prefixed.push_back(0x01);
    prefixed.push_back(0xE2);
    prefixed.push_back(0x40);  // 123456
    prefixed.push_back(0x00);
    prefixed.push_back(static_cast<uint8_t>((notifyBytes.size() >> 8) & 0xFF));
    prefixed.push_back(static_cast<uint8_t>(notifyBytes.size() & 0xFF));
    prefixed.insert(prefixed.end(), notifyBytes.begin(), notifyBytes.end());

    ProtoWriter recallPush;
    recallPush.nestedField(1, [&](ProtoWriter& cm) {
        cm.nestedField(2, [](ProtoWriter& ch) {
            ch.varintField(1, 732);
            ch.varintField(2, 17);
        });
        cm.nestedField(3, [&](ProtoWriter& b) {
            b.bytesField(2, prefixed);
        });
    });
    auto recallEv = protocol::parseMsgPush(recallPush.data(), 10001);
    REQUIRE(recallEv.has_value());
    REQUIRE(std::holds_alternative<protocol::GroupRecallNotice>(*recallEv));
    const auto& rn = std::get<protocol::GroupRecallNotice>(*recallEv);
    CHECK(rn.groupUin == 123456);
    CHECK(rn.sequence == 99);
    CHECK(rn.operatorUid == "u_admin");
    CHECK(rn.tip == "withdrawn");
}

TEST_CASE("BotClient resolves UID lazily, sends messages, and tracks push/recall IDs end-to-end") {
    trantor::EventLoopThread loopThread;
    loopThread.run();

    MockMsfRuntimeServer mock(loopThread.getLoop());
    mock.d2Key = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::promise<void> srvPromise;
    auto srvFuture = srvPromise.get_future();
    loopThread.getLoop()->runInLoop([&]() {
        mock.start();
        srvPromise.set_value();
    });
    REQUIRE(srvFuture.wait_for(3s) == std::future_status::ready);

    session::BotSessionConfig cfg;
    cfg.transport.msf.host = "127.0.0.1";
    cfg.transport.msf.port = mock.msfPort();
    cfg.transport.signUrl =
        "http://127.0.0.1:" + std::to_string(mock.signPort()) + "/sign";
    cfg.ssoHeartbeatInterval = 300s;

    auto sess = std::make_shared<session::BotSession>(loopThread.getLoop(), cfg);
    auto client = std::make_unique<runtime::BotClient>(sess);

    // Offline gate check
    std::promise<std::expected<runtime::SentMessageInfo, std::string>> offlinePromise;
    auto offlineFuture = offlinePromise.get_future();
    client->sendGroupMessage(
        100,
        {protocol::MessageSegment::makeText("nope")},
        [&](auto res) { offlinePromise.set_value(std::move(res)); });
    REQUIRE(offlineFuture.wait_for(2s) == std::future_status::ready);
    REQUIRE(!offlineFuture.get().has_value());

    std::promise<void> onlinePromise;
    auto onlineFuture = onlinePromise.get_future();
    std::promise<std::pair<int64_t, protocol::BotMessage>> msgPromise;
    auto msgFuture = msgPromise.get_future();

    runtime::BotClientCallbacks cbs;
    cbs.onOnline = [&]() { onlinePromise.set_value(); };
    cbs.onMessage = [&](const protocol::BotMessage& msg, int64_t msgId) {
        msgPromise.set_value({msgId, msg});
    };
    client->setCallbacks(std::move(cbs));

    std::array<uint8_t, 16> a2 = {0xAA};
    std::array<uint8_t, 16> d2 = {0xDD};
    sess->startWithCredentials(10001, "u_self", a2, d2, mock.d2Key);
    REQUIRE(onlineFuture.wait_for(5s) == std::future_status::ready);
    REQUIRE(sess->isOnline());

    // Send private message to UIN 888001 (UID not cached yet -> auto-triggers 0xfd4_1)
    std::promise<std::expected<runtime::SentMessageInfo, std::string>> sendPromise;
    auto sendFuture = sendPromise.get_future();
    auto callbackToken = std::make_shared<int>(7);
    std::weak_ptr<int> callbackLifetime = callbackToken;
    client->sendPrivateMessage(
        888001,
        {protocol::MessageSegment::makeText("hello alice")},
        [&, callbackToken](auto res) { sendPromise.set_value(std::move(res)); });
    callbackToken.reset();
    REQUIRE(sendFuture.wait_for(5s) == std::future_status::ready);
    const auto sendRes = sendFuture.get();
    REQUIRE(sendRes.has_value());
    std::promise<void> callbackComplete;
    auto callbackCompleteFuture = callbackComplete.get_future();
    loopThread.getLoop()->queueInLoop([&callbackComplete]() { callbackComplete.set_value(); });
    REQUIRE(callbackCompleteFuture.wait_for(2s) == std::future_status::ready);
    CHECK(callbackLifetime.expired());
    CHECK(mock.friendPullCount.load() == 1);
    CHECK(mock.sendMsgCount.load() == 1);
    CHECK(sendRes->messageId >= 1);
    CHECK(sendRes->protocolResult.sequence == 4201);
    CHECK(client->contacts().resolveUid(888001) == "u_friend_888");

    protocol::BotGroupMember member;
    member.groupUin = 555001;
    member.uin = 888001;
    member.uid = "u_friend_888";
    member.nickname = "Alice";
    member.card = "Group Alice";
    client->contacts().setGroupMembers(555001, {member});
    std::promise<std::expected<runtime::SentMessageInfo, std::string>> mentionPromise;
    auto mentionFuture = mentionPromise.get_future();
    client->sendGroupMessage(555001, {protocol::MessageSegment::makeMention(888001)},
        [&](auto res) { mentionPromise.set_value(std::move(res)); });
    REQUIRE(mentionFuture.wait_for(5s) == std::future_status::ready);
    const auto mentionResult = mentionFuture.get();
    REQUIRE(mentionResult.has_value());
    const auto mentionRecord = client->messageStore().findById(mentionResult->messageId);
    REQUIRE(mentionRecord.has_value());
    REQUIRE(mentionRecord->segments.size() == 1);
    CHECK(mentionRecord->segments[0].targetUid == "u_friend_888");
    CHECK(mentionRecord->segments[0].text == "@Group Alice");

    // Push inbound group message -> check MessageIdStore and enrichment
    const auto pushBytes = buildTestGroupPushPayload(555001, 888001, "u_friend_888", 9001, "pong");
    loopThread.getLoop()->runInLoop([&]() {
        mock.pushServerSso("trpc.msg.olpush.OlPushService.MsgPush", pushBytes);
    });
    REQUIRE(msgFuture.wait_for(5s) == std::future_status::ready);
    const auto [pushedId, pushedMsg] = msgFuture.get();
    CHECK(pushedMsg.senderUin == 888001);
    CHECK(pushedMsg.peerUin == 555001);
    auto stored = client->messageStore().findById(pushedId);
    REQUIRE(stored.has_value());
    CHECK(stored->sequence == 9001);

    // Clean teardown before loopThread exits
    std::promise<void> destroyPromise;
    auto destroyFuture = destroyPromise.get_future();
    loopThread.getLoop()->runInLoop([&]() {
        client.reset();
        sess.reset();
        destroyPromise.set_value();
    });
    REQUIRE(destroyFuture.wait_for(3s) == std::future_status::ready);
}

TEST_CASE("BotClient sends SsoPushAck when MsgPush has field 3 non-zero and field 4 token") {
    trantor::EventLoopThread loopThread;
    loopThread.run();

    MockMsfRuntimeServer mock(loopThread.getLoop());
    mock.d2Key = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::promise<void> srvPromise;
    loopThread.getLoop()->runInLoop([&]() {
        mock.start();
        srvPromise.set_value();
    });
    REQUIRE(srvPromise.get_future().wait_for(3s) == std::future_status::ready);

    session::BotSessionConfig cfg;
    cfg.transport.msf.host = "127.0.0.1";
    cfg.transport.msf.port = mock.msfPort();
    cfg.transport.signUrl =
        "http://127.0.0.1:" + std::to_string(mock.signPort()) + "/sign";
    cfg.ssoHeartbeatInterval = 300s;

    auto sess = std::make_shared<session::BotSession>(loopThread.getLoop(), cfg);
    auto client = std::make_unique<runtime::BotClient>(sess);

    std::promise<void> onlinePromise;
    auto onlineFuture = onlinePromise.get_future();
    std::atomic<int> msgCount{0};
    std::atomic<int> otherPushCount{0};
    client->setCallbacks({
        .onOnline = [&]() { onlinePromise.set_value(); },
        .onMessage = [&](const protocol::BotMessage&, int64_t) { ++msgCount; },
        .onOtherPushPacket = [&](const codec::SsoResponse&) { ++otherPushCount; },
    });

    std::array<uint8_t, 16> a2 = {0xAA};
    std::array<uint8_t, 16> d2 = {0xDD};
    sess->startWithCredentials(10001, "u_self", a2, d2, mock.d2Key);
    REQUIRE(onlineFuture.wait_for(5s) == std::future_status::ready);

    // Push without field 3/4 does not trigger SsoPushAck.
    auto noAckPush = buildTestGroupPushPayload(555001, 888001, "u_friend_888", 9002, "no-ack");
    loopThread.getLoop()->runInLoop([&]() {
        mock.pushServerSso("trpc.msg.olpush.OlPushService.MsgPush", noAckPush);
    });
    for (int i = 0; i < 40 && msgCount.load() < 1; ++i) {
        std::this_thread::sleep_for(25ms);
    }
    REQUIRE(msgCount.load() == 1);
    CHECK(mock.pushAckCount.load() == 0);

    // Push with field 3 = 1 and field 4 bytes sends SsoPushAck { 1: token }.
    const std::array<uint8_t, 4> tokenBytes{0xDE, 0xAD, 0xBE, 0xEF};
    ProtoWriter ackPush;
    // Append field 1 (CommonMessage), field 3 = 1, field 4 = tokenBytes.
    codec::ProtoReader pr(noAckPush);
    uint32_t f = 0, wt = 0;
    std::span<const uint8_t> commonMsg;
    while (!pr.done() && pr.nextField(f, wt)) {
        if (f == 1 && wt == 2) (void)pr.readBytes(commonMsg);
        else (void)pr.skipField(wt);
    }
    ackPush.messageField(1, commonMsg);
    ackPush.varintField(3, 1);
    ackPush.bytesField(4, tokenBytes);
    loopThread.getLoop()->runInLoop([&]() {
        mock.pushServerSso("trpc.msg.olpush.OlPushService.MsgPush", ackPush.data());
    });
    for (int i = 0; i < 80 && mock.pushAckCount.load() < 1; ++i) {
        std::this_thread::sleep_for(25ms);
    }
    REQUIRE(mock.pushAckCount.load() == 1);
    CHECK(mock.lastPushAckBody == protocol::buildSsoPushAckRequest(tokenBytes));
    CHECK(otherPushCount.load() == 0);

    std::promise<void> destroyPromise;
    auto destroyFuture = destroyPromise.get_future();
    loopThread.getLoop()->runInLoop([&]() {
        client.reset();
        sess.reset();
        destroyPromise.set_value();
    });
    REQUIRE(destroyFuture.wait_for(3s) == std::future_status::ready);
}

TEST_CASE("BotClient answers #suki locally and can be turned off") {
    trantor::EventLoopThread loopThread;
    loopThread.run();

    MockMsfRuntimeServer mock(loopThread.getLoop());
    mock.d2Key = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    std::promise<void> srvPromise;
    loopThread.getLoop()->runInLoop([&]() {
        mock.start();
        srvPromise.set_value();
    });
    REQUIRE(srvPromise.get_future().wait_for(3s) == std::future_status::ready);

    session::BotSessionConfig cfg;
    cfg.transport.msf.host = "127.0.0.1";
    cfg.transport.msf.port = mock.msfPort();
    cfg.transport.signUrl = "http://127.0.0.1:" + std::to_string(mock.signPort()) + "/sign";
    cfg.ssoHeartbeatInterval = 300s;

    auto sess = std::make_shared<session::BotSession>(loopThread.getLoop(), cfg);
    auto client = std::make_unique<runtime::BotClient>(sess);
    std::atomic<int> msgCount{0};
    client->setCallbacks({
        .onMessage = [&](const protocol::BotMessage&, int64_t) { ++msgCount; },
    });

    std::array<uint8_t, 16> a2 = {0xAA};
    std::array<uint8_t, 16> d2 = {0xDD};
    sess->startWithCredentials(10001, "u_self", a2, d2, mock.d2Key);
    for (int i = 0; i < 50 && !sess->isOnline(); ++i) {
        std::this_thread::sleep_for(50ms);
    }
    REQUIRE(sess->isOnline());

    const auto command = buildPlainGroupPush(555001, 888001, "u_friend_888", 9101, "  #suki  ");
    loopThread.getLoop()->runInLoop([&]() {
        mock.pushServerSso("trpc.msg.olpush.OlPushService.MsgPush", command);
    });
    for (int i = 0; i < 80 && mock.sendMsgCount.load() < 1; ++i) {
        std::this_thread::sleep_for(25ms);
    }
    REQUIRE(mock.sendMsgCount.load() == 1);
    CHECK(msgCount.load() == 0);
    const auto reply = mock.copyLastSendBody();
    const std::string replyText(reply.begin(), reply.end());
    CHECK(replyText.find("DeepSuki QQNT " + std::string(kFrameworkVersion)) != std::string::npos);
    CHECK(replyText.find("在线时长") != std::string::npos);

    loopThread.getLoop()->runInLoop([&]() {
        mock.pushServerSso("trpc.msg.olpush.OlPushService.MsgPush", command);
    });
    std::this_thread::sleep_for(200ms);
    CHECK(mock.sendMsgCount.load() == 1);
    CHECK(msgCount.load() == 0);

    const auto ordinary = buildPlainGroupPush(555001, 888001, "u_friend_888", 9102, "hello #suki");
    loopThread.getLoop()->runInLoop([&]() {
        mock.pushServerSso("trpc.msg.olpush.OlPushService.MsgPush", ordinary);
    });
    for (int i = 0; i < 80 && msgCount.load() < 1; ++i) {
        std::this_thread::sleep_for(25ms);
    }
    CHECK(msgCount.load() == 1);

    client->setSukiCommandEnabled(false);
    const auto disabled = buildPlainGroupPush(555001, 888001, "u_friend_888", 9103, "#suki");
    loopThread.getLoop()->runInLoop([&]() {
        mock.pushServerSso("trpc.msg.olpush.OlPushService.MsgPush", disabled);
    });
    for (int i = 0; i < 80 && msgCount.load() < 2; ++i) {
        std::this_thread::sleep_for(25ms);
    }
    CHECK(msgCount.load() == 2);
    CHECK(mock.sendMsgCount.load() == 1);

    std::promise<void> destroyPromise2;
    loopThread.getLoop()->runInLoop([&]() {
        client.reset();
        sess.reset();
        destroyPromise2.set_value();
    });
    REQUIRE(destroyPromise2.get_future().wait_for(3s) == std::future_status::ready);
}
