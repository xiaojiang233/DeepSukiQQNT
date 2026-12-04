#include "deepsuki/qqnt/milky/server.hpp"

#include "deepsuki/qqnt/net/http_ws_util.hpp"

#include <nlohmann/json.hpp>
#include <trantor/net/EventLoop.h>
#include <trantor/net/TcpConnection.h>
#include <trantor/net/TcpServer.h>

#include <atomic>
#include <ctime>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace deepsuki::qqnt::milky {
namespace {

uint64_t jU64(const nlohmann::json& j, const char* key, uint64_t def = 0) {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j.at(key);
    if (v.is_number_unsigned()) return v.get<uint64_t>();
    if (v.is_number_integer()) return v.get<int64_t>() >= 0 ? static_cast<uint64_t>(v.get<int64_t>()) : def;
    return def;
}

std::string jStr(const nlohmann::json& j, const char* key, std::string_view def = {}) {
    if (!j.is_object() || !j.contains(key)) return std::string(def);
    const auto& v = j.at(key);
    if (v.is_string()) return v.get<std::string>();
    return std::string(def);
}

bool jBool(const nlohmann::json& j, const char* key, bool def = false) {
    if (!j.is_object() || !j.contains(key)) return def;
    const auto& v = j.at(key);
    return v.is_boolean() ? v.get<bool>() : def;
}

nlohmann::json milkyOk(nlohmann::json data = nlohmann::json::object()) {
    return {{"status", "ok"}, {"retcode", 0}, {"message", nullptr}, {"data", std::move(data)}};
}

nlohmann::json milkyErr(int64_t retcode, std::string message) {
    return {{"status", "failed"}, {"retcode", retcode}, {"message", std::move(message)}, {"data", nullptr}};
}

std::expected<std::vector<protocol::MessageSegment>, std::string> parseMilkyOutgoingSegments(
    const nlohmann::json& arr) {
    if (!arr.is_array()) {
        return std::unexpected(std::string("'message' must be a JSON array"));
    }
    std::vector<protocol::MessageSegment> out;
    out.reserve(arr.size());
    for (const auto& item : arr) {
        if (!item.is_object() || !item.contains("type") || !item.at("type").is_string()) {
            return std::unexpected(std::string("Milky segment missing 'type'"));
        }
        const std::string type = item.at("type").get<std::string>();
        const nlohmann::json data =
            (item.contains("data") && item.at("data").is_object())
                ? item.at("data")
                : nlohmann::json::object();
        if (type == "text") {
            out.push_back(protocol::MessageSegment::makeText(jStr(data, "text")));
        } else if (type == "mention") {
            out.push_back(protocol::MessageSegment::makeMention(jU64(data, "user_id")));
        } else if (type == "mention_all") {
            out.push_back(protocol::MessageSegment::makeMentionAll());
        } else if (type == "face") {
            uint32_t id = static_cast<uint32_t>(jU64(data, "face_id"));
            if (id == 0) {
                const auto s = jStr(data, "face_id");
                id = static_cast<uint32_t>(std::strtoul(s.c_str(), nullptr, 10));
            }
            out.push_back(protocol::MessageSegment::makeFace(id, jBool(data, "is_large", false), false));
        } else if (type == "reply") {
            out.push_back(protocol::MessageSegment::makeReply(jU64(data, "message_seq"), 0));
        } else if (type == "light_app") {
            out.push_back(protocol::MessageSegment::makeLightApp(jStr(data, "json_payload")));
        } else {
            return std::unexpected("Unsupported Milky outgoing segment type: " + type);
        }
    }
    return out;
}

nlohmann::json toMilkySegments(const std::vector<protocol::MessageSegment>& segs) {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& s : segs) {
        switch (s.kind) {
            case protocol::SegmentKind::Text:
                arr.push_back({{"type", "text"}, {"data", {{"text", s.text}}}});
                break;
            case protocol::SegmentKind::Mention:
                if (s.mentionAll) {
                    arr.push_back({{"type", "mention_all"}, {"data", nlohmann::json::object()}});
                } else {
                    arr.push_back({{"type", "mention"}, {"data", {{"user_id", s.targetUin}, {"name", s.text}}}});
                }
                break;
            case protocol::SegmentKind::Face:
                arr.push_back({{"type", "face"}, {"data", {{"face_id", std::to_string(s.faceId)}, {"is_large", s.isLargeFace}}}});
                break;
            case protocol::SegmentKind::Reply:
                arr.push_back({{"type", "reply"}, {"data", {{"message_seq", s.replySeq}}}});
                break;
            case protocol::SegmentKind::Image:
                arr.push_back({
                    {"type", "image"},
                    {"data",
                     {{"resource_id", s.fileId},
                      {"temp_url", s.url},
                      {"width", s.width},
                      {"height", s.height},
                      {"summary", s.summary},
                      {"sub_type", s.subType == 0 ? "normal" : "sticker"}}},
                });
                break;
            case protocol::SegmentKind::Record:
                arr.push_back({{"type", "record"}, {"data", {{"resource_id", s.fileId}, {"temp_url", s.url}, {"duration", s.duration}}}});
                break;
            case protocol::SegmentKind::Video:
                arr.push_back({{"type", "video"}, {"data", {{"resource_id", s.fileId}, {"temp_url", s.url}, {"width", s.width}, {"height", s.height}, {"duration", s.duration}}}});
                break;
            case protocol::SegmentKind::LightApp:
                arr.push_back({{"type", "light_app"}, {"data", {{"app_name", ""}, {"json_payload", s.appPayload}}}});
                break;
            default:
                arr.push_back({{"type", "text"}, {"data", {{"text", s.text}}}});
                break;
        }
    }
    return arr;
}

nlohmann::json toMilkyIncomingMessage(const protocol::BotMessage& msg) {
    const std::string scene =
        msg.chatType == protocol::ChatType::Group ? "group"
        : (msg.chatType == protocol::ChatType::Temp ? "temp" : "friend");
    const uint64_t seq =
        msg.chatType == protocol::ChatType::Group ? msg.sequence : msg.clientSequence;
    return {
        {"message_scene", scene},
        {"peer_id", msg.peerUin},
        {"message_seq", seq},
        {"sender_id", msg.senderUin},
        {"time", msg.timestamp},
        {"segments", toMilkySegments(msg.segments)},
    };
}

struct MilkyConnState {
    bool isWs{false};
    std::string buffer;
    net::WsReaderState wsState;
};

}  // namespace

struct MilkyServer::Impl {
    trantor::EventLoop* loop{nullptr};
    std::shared_ptr<runtime::BotClient> client;
    MilkyConfig config;

    std::atomic<bool> running{false};
    std::atomic<uint16_t> boundPort{0};
    std::unique_ptr<trantor::TcpServer> server;
    uint64_t listenerId{0};
    std::weak_ptr<Impl> selfWeak;

    std::mutex wsMutex;
    std::unordered_set<trantor::TcpConnectionPtr> wsClients;

    Impl(trantor::EventLoop* l, std::shared_ptr<runtime::BotClient> c, MilkyConfig cfg)
        : loop(l), client(std::move(c)), config(std::move(cfg)) {}

    uint64_t selfId() const noexcept {
        return (client && client->session()) ? client->session()->uin() : 0;
    }

    void broadcastEvent(std::string_view eventType, nlohmann::json data) {
        const std::string payload = nlohmann::json{
            {"time", static_cast<int64_t>(std::time(nullptr))},
            {"self_id", selfId()},
            {"event_type", std::string(eventType)},
            {"data", std::move(data)},
        }.dump();
        std::vector<trantor::TcpConnectionPtr> targets;
        {
            std::lock_guard lock(wsMutex);
            targets.assign(wsClients.begin(), wsClients.end());
        }
        for (const auto& conn : targets) {
            net::sendWsText(conn, payload, false);
        }
    }

    void hookBotClient() {
        if (!client) return;
        std::weak_ptr<Impl> weakThis = selfWeak;
        runtime::BotClientCallbacks cbs;
        cbs.onMessage = [weakThis](const protocol::BotMessage& msg, int64_t) {
            if (auto self = weakThis.lock(); self && self->running.load()) {
                if (msg.isOutgoing && !self->config.reportSelfMessage) {
                    return;
                }
                self->broadcastEvent("message_receive", toMilkyIncomingMessage(msg));
            }
        };
        cbs.onNotice = [weakThis](const protocol::PushEvent& notice) {
            auto self = weakThis.lock();
            if (!self || !self->running.load()) return;
            if (const auto* gr = std::get_if<protocol::GroupRecallNotice>(&notice)) {
                self->broadcastEvent("message_recall", {
                    {"message_scene", "group"},
                    {"peer_id", gr->groupUin},
                    {"message_seq", gr->sequence},
                    {"sender_id", gr->authorUin},
                    {"operator_id", gr->operatorUin},
                });
            } else if (const auto* fr = std::get_if<protocol::FriendRecallNotice>(&notice)) {
                self->broadcastEvent("message_recall", {
                    {"message_scene", "friend"},
                    {"peer_id", fr->fromUin},
                    {"message_seq", fr->sequence},
                    {"sender_id", fr->fromUin},
                    {"operator_id", fr->fromUin},
                });
            } else if (const auto* nudge = std::get_if<protocol::GroupNudgeNotice>(&notice)) {
                self->broadcastEvent("group_nudge", {
                    {"group_id", nudge->groupUin},
                    {"sender_id", nudge->operatorUin},
                    {"receiver_id", nudge->targetUin},
                    {"display_action", nudge->action},
                    {"display_suffix", nudge->suffix},
                });
            } else if (const auto* react = std::get_if<protocol::GroupReactionNotice>(&notice)) {
                self->broadcastEvent("group_message_reaction", {
                    {"group_id", react->groupUin},
                    {"user_id", react->operatorUin},
                    {"message_seq", react->sequence},
                    {"face_id", react->code},
                    {"is_add", react->isAdd},
                });
            } else if (const auto* mc = std::get_if<protocol::GroupMemberChangeNotice>(&notice)) {
                self->broadcastEvent(mc->isIncrease ? "group_member_increase" : "group_member_decrease", {
                    {"group_id", mc->groupUin},
                    {"user_id", mc->memberUin},
                    {"operator_id", mc->operatorUin},
                });
            }
        };
        cbs.onRequest = [weakThis](const protocol::PushEvent& req) {
            auto self = weakThis.lock();
            if (!self || !self->running.load()) return;
            if (const auto* fr = std::get_if<protocol::FriendRequestNotice>(&req)) {
                self->broadcastEvent("friend_request", {
                    {"initiator_id", fr->sourceUin},
                    {"initiator_uid", fr->sourceUid},
                    {"comment", fr->message},
                    {"via", fr->source},
                });
            } else if (const auto* jr = std::get_if<protocol::GroupJoinRequestNotice>(&req)) {
                self->broadcastEvent("group_join_request", {
                    {"group_id", jr->groupUin},
                    {"initiator_id", jr->targetUin},
                    {"comment", jr->comment},
                });
            }
        };
        if (listenerId != 0) {
            client->removeListener(listenerId);
        }
        listenerId = client->addListener(std::move(cbs));
    }

    void dispatchApi(
        const std::string& name,
        const nlohmann::json& req,
        std::function<void(nlohmann::json)> reply) {
        if (!client) {
            reply(milkyErr(-500, "BotClient is not configured"));
            return;
        }

        auto voidDone = [reply](std::expected<void, std::string> res) {
            reply(res.has_value() ? milkyOk() : milkyErr(-500, res.error()));
        };

        if (name == "get_login_info") {
            if (!client->session() || client->session()->uin() == 0) {
                reply(milkyErr(-500, "BotSession not authenticated"));
                return;
            }
            const auto uin = client->session()->uin();
            client->loadSelfProfile([reply, uin](std::string nick) {
                reply(milkyOk({{"uin", uin}, {"nickname", std::move(nick)}}));
            });
            return;
        }

        if (name == "send_private_message" || name == "send_group_message") {
            auto segs = parseMilkyOutgoingSegments(req.contains("message") ? req.at("message") : nlohmann::json{});
            if (!segs.has_value()) {
                reply(milkyErr(-400, segs.error()));
                return;
            }
            if (name == "send_group_message") {
                const uint64_t groupId = jU64(req, "group_id");
                if (groupId == 0) { reply(milkyErr(-400, "Missing group_id")); return; }
                client->sendGroupMessage(groupId, std::move(*segs), [reply](auto res) {
                    if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                    reply(milkyOk({
                        {"message_seq", res->protocolResult.sequence},
                        {"time", res->protocolResult.timestamp},
                    }));
                });
            } else {
                const uint64_t userId = jU64(req, "user_id");
                if (userId == 0) { reply(milkyErr(-400, "Missing user_id")); return; }
                client->sendPrivateMessage(userId, std::move(*segs), [reply](auto res) {
                    if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                    reply(milkyOk({
                        {"message_seq", res->protocolResult.clientSequence},
                        {"time", res->protocolResult.timestamp},
                    }));
                });
            }
            return;
        }

        if (name == "recall_group_message") {
            client->recallGroupMessage(jU64(req, "group_id"), jU64(req, "message_seq"), voidDone);
            return;
        }

        if (name == "get_history_messages") {
            const std::string scene = jStr(req, "message_scene");
            const uint64_t peerId = jU64(req, "peer_id");
            const uint64_t limit = std::min<uint64_t>(std::max<uint64_t>(jU64(req, "limit", 20), 1), 100);
            if (scene != "group" || peerId == 0) {
                reply(milkyErr(-400, "Only 'group' history with valid 'peer_id' is supported without start_message_seq"));
                return;
            }
            auto fetchWithEnd = [this, peerId, limit, reply](uint64_t endSeq) {
                const uint64_t startSeq = (endSeq >= limit) ? (endSeq - limit + 1) : 1;
                client->getGroupHistory(peerId, startSeq, endSeq, [reply](auto res) {
                    if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                    nlohmann::json arr = nlohmann::json::array();
                    uint64_t minSeq = UINT64_MAX;
                    for (const auto& m : *res) {
                        minSeq = std::min(minSeq, m.sequence);
                        arr.push_back(toMilkyIncomingMessage(m));
                    }
                    nlohmann::json nextSeq = nullptr;
                    if (minSeq != UINT64_MAX && minSeq > 1) {
                        nextSeq = minSeq - 1;
                    }
                    reply(milkyOk({{"messages", std::move(arr)}, {"next_message_seq", nextSeq}}));
                });
            };
            if (req.contains("start_message_seq") && !req.at("start_message_seq").is_null()) {
                fetchWithEnd(jU64(req, "start_message_seq"));
            } else {
                client->fetchGroupExtra(peerId, [fetchWithEnd, reply](auto res) {
                    if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                    fetchWithEnd(res->latestMessageSeq);
                });
            }
            return;
        }

        if (name == "get_friend_list") {
            client->fetchFriends(jBool(req, "no_cache", false), [reply](auto res) {
                if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                nlohmann::json arr = nlohmann::json::array();
                for (const auto& f : *res) {
                    arr.push_back({{"user_id", f.uin}, {"nickname", f.nickname}, {"remark", f.remark}});
                }
                reply(milkyOk({{"friends", std::move(arr)}}));
            });
            return;
        }

        if (name == "get_friend_info") {
            const uint64_t userId = jU64(req, "user_id");
            client->fetchFriends(jBool(req, "no_cache", false), [userId, reply](auto res) {
                if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                for (const auto& f : *res) {
                    if (f.uin == userId) {
                        reply(milkyOk({{"friend", {{"user_id", f.uin}, {"nickname", f.nickname}, {"remark", f.remark}}}}));
                        return;
                    }
                }
                reply(milkyErr(404, "Friend not found"));
            });
            return;
        }

        if (name == "get_group_list") {
            client->fetchGroups(jBool(req, "no_cache", false), [reply](auto res) {
                if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                nlohmann::json arr = nlohmann::json::array();
                for (const auto& g : *res) {
                    arr.push_back({
                        {"group_id", g.groupUin},
                        {"group_name", g.groupName},
                        {"member_count", g.memberCount},
                        {"max_member_count", g.maxMemberCount},
                    });
                }
                reply(milkyOk({{"groups", std::move(arr)}}));
            });
            return;
        }

        if (name == "get_group_info") {
            const uint64_t groupId = jU64(req, "group_id");
            client->fetchGroups(jBool(req, "no_cache", false), [groupId, reply](auto res) {
                if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                for (const auto& g : *res) {
                    if (g.groupUin == groupId) {
                        reply(milkyOk({{"group", {
                            {"group_id", g.groupUin},
                            {"group_name", g.groupName},
                            {"member_count", g.memberCount},
                            {"max_member_count", g.maxMemberCount},
                        }}}));
                        return;
                    }
                }
                reply(milkyErr(404, "Group not found"));
            });
            return;
        }

        if (name == "get_group_member_list") {
            const uint64_t groupId = jU64(req, "group_id");
            client->fetchGroupMembers(groupId, jBool(req, "no_cache", false), [reply](auto res) {
                if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                nlohmann::json arr = nlohmann::json::array();
                for (const auto& m : *res) {
                    arr.push_back({
                        {"group_id", m.groupUin},
                        {"user_id", m.uin},
                        {"nickname", m.nickname},
                        {"card", m.card},
                        {"title", m.specialTitle},
                        {"level", m.level},
                    });
                }
                reply(milkyOk({{"members", std::move(arr)}}));
            });
            return;
        }

        if (name == "get_group_member_info") {
            const uint64_t groupId = jU64(req, "group_id");
            const uint64_t userId = jU64(req, "user_id");
            client->fetchGroupMembers(groupId, jBool(req, "no_cache", false), [userId, reply](auto res) {
                if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                for (const auto& m : *res) {
                    if (m.uin == userId) {
                        reply(milkyOk({{"member", {
                            {"group_id", m.groupUin},
                            {"user_id", m.uin},
                            {"nickname", m.nickname},
                            {"card", m.card},
                            {"title", m.specialTitle},
                            {"level", m.level},
                        }}}));
                        return;
                    }
                }
                reply(milkyErr(404, "Group member not found"));
            });
            return;
        }

        if (name == "set_group_essence_message") {
            client->setEssenceMessage(jU64(req, "group_id"), jU64(req, "message_seq"), 0, jBool(req, "is_set", true), voidDone);
            return;
        }

        if (name == "set_group_name") {
            client->renameGroup(jU64(req, "group_id"), jStr(req, "new_group_name"), voidDone);
            return;
        }
        if (name == "set_group_member_card") {
            client->setGroupMemberCard(jU64(req, "group_id"), jU64(req, "user_id"), jStr(req, "card"), voidDone);
            return;
        }
        if (name == "set_group_member_special_title") {
            client->setGroupMemberSpecialTitle(jU64(req, "group_id"), jU64(req, "user_id"), jStr(req, "special_title"), voidDone);
            return;
        }
        if (name == "set_group_member_mute") {
            client->muteGroupMember(jU64(req, "group_id"), jU64(req, "user_id"), static_cast<uint32_t>(jU64(req, "duration", 0)), voidDone);
            return;
        }
        if (name == "set_group_whole_mute") {
            client->muteGroupGlobal(jU64(req, "group_id"), jBool(req, "is_mute", true), voidDone);
            return;
        }
        if (name == "kick_group_member") {
            client->kickGroupMember(jU64(req, "group_id"), jU64(req, "user_id"), jBool(req, "reject_add_request", false), jStr(req, "reason"), voidDone);
            return;
        }
        if (name == "quit_group") {
            client->quitGroup(jU64(req, "group_id"), voidDone);
            return;
        }
        if (name == "send_group_message_reaction") {
            client->setGroupReaction(jU64(req, "group_id"), jU64(req, "message_seq"), jStr(req, "reaction"), jBool(req, "is_add", true), voidDone);
            return;
        }
        if (name == "send_group_nudge") {
            client->sendNudge(jU64(req, "group_id"), jU64(req, "user_id"), true, voidDone);
            return;
        }
        if (name == "send_friend_nudge") {
            const uint64_t uid = jU64(req, "user_id");
            client->sendNudge(uid, uid, false, voidDone);
            return;
        }
        if (name == "get_group_notifications") {
            client->fetchGroupNotifications(jU64(req, "limit", 20), jBool(req, "is_filtered", false), [reply](auto res) {
                if (!res.has_value()) { reply(milkyErr(-500, res.error())); return; }
                nlohmann::json arr = nlohmann::json::array();
                for (const auto& n : *res) {
                    arr.push_back({
                        {"notification_seq", n.sequence},
                        {"group_id", n.groupUin},
                        {"target_user_id", n.targetUin},
                        {"comment", n.comment},
                        {"state", n.state},
                        {"type", n.subType},
                    });
                }
                reply(milkyOk({{"notifications", std::move(arr)}}));
            });
            return;
        }
        if (name == "accept_group_request" || name == "reject_group_request") {
            const auto op = (name == "accept_group_request")
                                ? protocol::GroupNotificationOperate::Accept
                                : protocol::GroupNotificationOperate::Reject;
            client->setGroupNotification(jU64(req, "notification_seq"), jU64(req, "notification_type", 1), jU64(req, "group_id"), op, jStr(req, "reason"), voidDone);
            return;
        }

        reply(milkyErr(404, "Unsupported Milky API: " + name));
    }

    void handleRecv(const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* msgBuf) {
        auto ctx = conn->getContext<MilkyConnState>();
        if (!ctx) {
            ctx = std::make_shared<MilkyConnState>();
            conn->setContext(ctx);
        }
        ctx->buffer.append(msgBuf->peek(), msgBuf->readableBytes());
        msgBuf->retrieveAll();

        if (ctx->isWs) {
            net::drainWsFrames(conn, ctx->buffer, ctx->wsState, false, nullptr);
            return;
        }

        bool malformed = false;
        auto reqOpt = net::tryConsumeHttpRequest(ctx->buffer, malformed);
        if (malformed) {
            net::sendHttpJsonResponse(conn, 400, "Bad Request", milkyErr(400, "Malformed HTTP request").dump(), true);
            return;
        }
        if (!reqOpt.has_value()) {
            return;
        }

        const auto& req = *reqOpt;
        if (req.method == "options") {
            std::string resp =
                "HTTP/1.1 204 No Content\r\n"
                "Access-Control-Allow-Origin: " + config.allowCorsOrigins + "\r\n"
                "Access-Control-Allow-Methods: OPTIONS, POST, GET\r\n"
                "Access-Control-Allow-Headers: *\r\n"
                "Connection: close\r\n\r\n";
            conn->send(resp);
            conn->shutdown();
            return;
        }

        int authStatus = 401;
        if (!net::checkBearerOrQueryToken(req, config.accessToken, authStatus)) {
            net::sendHttpJsonResponse(
                conn,
                authStatus,
                authStatus == 401 ? "Unauthorized" : "Forbidden",
                milkyErr(authStatus, "Invalid or missing access_token").dump(),
                true);
            return;
        }

        const auto upIt = req.headers.find("upgrade");
        if (upIt != req.headers.end() && net::toLowerAscii(upIt->second) == "websocket") {
            if (req.path != "/event" && req.path != "/event/") {
                net::sendHttpJsonResponse(conn, 404, "Not Found", milkyErr(404, "Milky WebSocket endpoint is /event").dump(), true);
                return;
            }
            const auto keyIt = req.headers.find("sec-websocket-key");
            if (keyIt == req.headers.end()) {
                net::sendHttpJsonResponse(conn, 400, "Bad Request", milkyErr(400, "Missing Sec-WebSocket-Key").dump(), true);
                return;
            }
            const std::string handshake =
                "HTTP/1.1 101 Switching Protocols\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Accept: " + net::computeWsAcceptKey(keyIt->second) + "\r\n\r\n";
            conn->send(handshake);
            ctx->isWs = true;
            {
                std::lock_guard lock(wsMutex);
                wsClients.insert(conn);
            }
            return;
        }

        if (req.method != "post" || req.path.rfind("/api/", 0) != 0) {
            net::sendHttpJsonResponse(conn, 404, "Not Found", milkyErr(404, "Expected POST /api/{endpoint}").dump(), true);
            return;
        }

        const std::string endpoint = req.path.substr(5);
        auto bodyJson = req.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(req.body, nullptr, false);
        if (bodyJson.is_discarded() || !bodyJson.is_object()) {
            net::sendHttpJsonResponse(conn, 400, "Bad Request", milkyErr(400, "Invalid JSON body").dump(), true);
            return;
        }

        std::weak_ptr<trantor::TcpConnection> weakConn = conn;
        dispatchApi(endpoint, bodyJson, [weakConn](nlohmann::json resp) {
            if (auto locked = weakConn.lock(); locked && locked->connected()) {
                net::sendHttpJsonResponse(locked, 200, "OK", resp.dump(), true);
            }
        });
    }
};

MilkyServer::MilkyServer(
    trantor::EventLoop* loop,
    std::shared_ptr<runtime::BotClient> client,
    MilkyConfig config)
    : impl_(std::make_shared<Impl>(loop, std::move(client), std::move(config))) {
    impl_->selfWeak = impl_;
}

MilkyServer::~MilkyServer() {
    stop();
}

void MilkyServer::start() {
    if (!impl_->loop || impl_->running.exchange(true)) {
        return;
    }
    impl_->hookBotClient();
    impl_->server = std::make_unique<trantor::TcpServer>(
        impl_->loop,
        trantor::InetAddress(impl_->config.host, impl_->config.port),
        "MilkyHTTP",
        true,
        false);
    impl_->server->setConnectionCallback([impl = impl_](const trantor::TcpConnectionPtr& conn) {
        if (!conn->connected()) {
            std::lock_guard lock(impl->wsMutex);
            impl->wsClients.erase(conn);
        }
    });
    impl_->server->setRecvMessageCallback(
        [impl = impl_](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
            impl->handleRecv(conn, buf);
        });
    impl_->server->start();
    impl_->boundPort.store(impl_->server->address().toPort());
}

void MilkyServer::stop() {
    if (!impl_ || !impl_->running.exchange(false)) {
        return;
    }
    if (impl_->client && impl_->listenerId != 0) {
        impl_->client->removeListener(impl_->listenerId);
        impl_->listenerId = 0;
    }
    std::vector<trantor::TcpConnectionPtr> toClose;
    {
        std::lock_guard lock(impl_->wsMutex);
        toClose.assign(impl_->wsClients.begin(), impl_->wsClients.end());
        impl_->wsClients.clear();
    }
    for (const auto& conn : toClose) {
        if (conn && conn->connected()) {
            conn->forceClose();
        }
    }
    if (impl_->server) {
        impl_->server->stop();
        impl_->server.reset();
    }
    impl_->boundPort.store(0);
}

bool MilkyServer::isRunning() const noexcept { return impl_ && impl_->running.load(); }
uint16_t MilkyServer::port() const noexcept { return impl_ ? impl_->boundPort.load() : 0; }
size_t MilkyServer::wsClientCount() const noexcept {
    if (!impl_) return 0;
    std::lock_guard lock(impl_->wsMutex);
    return impl_->wsClients.size();
}

}  // namespace deepsuki::qqnt::milky
