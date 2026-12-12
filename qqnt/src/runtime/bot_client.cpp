#include "deepsuki/qqnt/runtime/bot_client.hpp"
#include "deepsuki/qqnt/logging/console_logger.hpp"
#include "deepsuki/qqnt/runtime/media_pipeline.hpp"
#include "deepsuki/qqnt/version.hpp"

#include <atomic>
#include <chrono>
#include <ctime>
#include <iostream>
#include <random>
#include <utility>

namespace deepsuki::qqnt::runtime {
namespace {

constexpr int kMaxFriendPages = 64;
constexpr int kMaxGroupMemberPages = 128;

uint32_t nextRandomU32() {
    static thread_local std::mt19937 rng{std::random_device{}()};
    return rng();
}

std::string trimAscii(std::string_view text) {
    while (!text.empty() &&
           (text.front() == ' ' || text.front() == '\t' || text.front() == '\n' || text.front() == '\r')) {
        text.remove_prefix(1);
    }
    while (!text.empty() &&
           (text.back() == ' ' || text.back() == '\t' || text.back() == '\n' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return std::string(text);
}

bool isSukiCommand(const protocol::BotMessage& message) {
    std::string text;
    bool sawText = false;
    for (const auto& segment : message.segments) {
        if (segment.kind == protocol::SegmentKind::Reply) {
            continue;
        }
        if (segment.kind != protocol::SegmentKind::Text) {
            return false;
        }
        text += segment.text;
        sawText = true;
    }
    return sawText && trimAscii(text) == "#suki";
}

std::string formatOnlineDuration(std::chrono::seconds elapsed) {
    auto total = elapsed.count();
    if (total < 0) {
        total = 0;
    }
    const auto hours = total / 3600;
    const auto minutes = (total % 3600) / 60;
    const auto seconds = total % 60;
    std::string out;
    if (hours != 0) {
        out += std::to_string(hours) + "小时";
    }
    if (hours != 0 || minutes != 0) {
        out += std::to_string(minutes) + "分";
    }
    out += std::to_string(seconds) + "秒";
    return out;
}

msf::SsoRequestOptions makeDefaultSsoOptions(std::string command, std::vector<uint8_t> payload) {
    msf::SsoRequestOptions opts;
    opts.command = std::move(command);
    opts.payload = std::move(payload);
    opts.protocol = codec::ServiceProtocol::Protocol12;
    opts.encrypt = codec::EncryptType::D2Key;
    opts.signIfWhitelisted = true;
    return opts;
}

template <typename Fn>
bool hasCallback(const Fn& fn) noexcept {
    if constexpr (requires { static_cast<bool>(fn); }) {
        return static_cast<bool>(fn);
    } else {
        return true;
    }
}

template <typename CallbackFn, typename ParserFn>
void dispatchTypedSso(
    const std::shared_ptr<session::BotSession>& session,
    std::string command,
    std::vector<uint8_t> payload,
    ParserFn&& parser,
    CallbackFn&& callback) {
    if (!session || !session->isOnline()) {
        if (hasCallback(callback)) {
            callback(std::unexpected(std::string("BotSession is not online")));
        }
        return;
    }

    session->sendSsoRequest(
        makeDefaultSsoOptions(std::move(command), std::move(payload)),
        [parser = std::forward<ParserFn>(parser), callback = std::forward<CallbackFn>(callback)](
            std::expected<codec::SsoResponse, msf::SsoError> resp) mutable {
            if (!hasCallback(callback)) {
                return;
            }
            if (!resp.has_value()) {
                callback(std::unexpected(resp.error().message));
                return;
            }
            if (resp->retcode != 0) {
                callback(std::unexpected(
                    "SSO command " + resp->command + " failed with retcode " +
                    std::to_string(resp->retcode) +
                    (resp->extra.empty() ? "" : ": " + resp->extra)));
                return;
            }
            callback(parser(resp->payload));
        });
}

}  // namespace

void ContactCache::learnIdentity(uint64_t uin, std::string_view uid) {
    if (uin == 0 || uid.empty()) {
        return;
    }
    std::lock_guard lock(mutex_);
    std::string uidStr(uid);
    uinByUid_[uidStr] = uin;
    uidByUin_[uin] = std::move(uidStr);
}

void ContactCache::setFriends(
    std::vector<protocol::BotFriend> friends,
    std::vector<protocol::BotFriendCategory> categories) {
    std::lock_guard lock(mutex_);
    for (const auto& f : friends) {
        if (f.uin != 0 && !f.uid.empty()) {
            uinByUid_[f.uid] = f.uin;
            uidByUin_[f.uin] = f.uid;
        }
    }
    friends_ = std::move(friends);
    categories_ = std::move(categories);
    friendsLoaded_ = true;
}

void ContactCache::setGroups(std::vector<protocol::BotGroup> groups) {
    std::lock_guard lock(mutex_);
    groups_ = std::move(groups);
    groupsLoaded_ = true;
}

void ContactCache::setGroupMembers(uint64_t groupUin, std::vector<protocol::BotGroupMember> members) {
    std::lock_guard lock(mutex_);
    for (const auto& m : members) {
        if (m.uin != 0 && !m.uid.empty()) {
            uinByUid_[m.uid] = m.uin;
            uidByUin_[m.uin] = m.uid;
        }
    }
    groupMembers_[groupUin] = std::move(members);
}

void ContactCache::setStranger(const protocol::BotStranger& stranger) {
    if (stranger.uin == 0) {
        return;
    }
    std::lock_guard lock(mutex_);
    if (!stranger.uid.empty()) {
        uinByUid_[stranger.uid] = stranger.uin;
        uidByUin_[stranger.uin] = stranger.uid;
    }
    strangers_[stranger.uin] = stranger;
}

void ContactCache::clear() {
    std::lock_guard lock(mutex_);
    friendsLoaded_ = false;
    groupsLoaded_ = false;
    friends_.clear();
    categories_.clear();
    groups_.clear();
    groupMembers_.clear();
    strangers_.clear();
    uinByUid_.clear();
    uidByUin_.clear();
}

bool ContactCache::hasFriends() const {
    std::lock_guard lock(mutex_);
    return friendsLoaded_;
}

bool ContactCache::hasGroups() const {
    std::lock_guard lock(mutex_);
    return groupsLoaded_;
}

bool ContactCache::hasGroupMembers(uint64_t groupUin) const {
    std::lock_guard lock(mutex_);
    return groupMembers_.contains(groupUin);
}

uint64_t ContactCache::resolveUin(std::string_view uid) const {
    if (uid.empty()) {
        return 0;
    }
    std::lock_guard lock(mutex_);
    if (auto it = uinByUid_.find(std::string(uid)); it != uinByUid_.end()) {
        return it->second;
    }
    return 0;
}

std::string ContactCache::resolveUid(uint64_t uin) const {
    if (uin == 0) {
        return {};
    }
    std::lock_guard lock(mutex_);
    if (auto it = uidByUin_.find(uin); it != uidByUin_.end()) {
        return it->second;
    }
    return {};
}

std::vector<protocol::BotFriend> ContactCache::friends() const {
    std::lock_guard lock(mutex_);
    return friends_;
}

std::vector<protocol::BotFriendCategory> ContactCache::friendCategories() const {
    std::lock_guard lock(mutex_);
    return categories_;
}

std::vector<protocol::BotGroup> ContactCache::groups() const {
    std::lock_guard lock(mutex_);
    return groups_;
}

std::vector<protocol::BotGroupMember> ContactCache::groupMembers(uint64_t groupUin) const {
    std::lock_guard lock(mutex_);
    if (auto it = groupMembers_.find(groupUin); it != groupMembers_.end()) {
        return it->second;
    }
    return {};
}

std::optional<protocol::BotFriend> ContactCache::findFriend(uint64_t uin) const {
    std::lock_guard lock(mutex_);
    for (const auto& f : friends_) {
        if (f.uin == uin) {
            return f;
        }
    }
    return std::nullopt;
}

std::optional<protocol::BotGroup> ContactCache::findGroup(uint64_t groupUin) const {
    std::lock_guard lock(mutex_);
    for (const auto& g : groups_) {
        if (g.groupUin == groupUin) {
            return g;
        }
    }
    return std::nullopt;
}

std::optional<protocol::BotGroupMember> ContactCache::findGroupMember(
    uint64_t groupUin,
    uint64_t userUin) const {
    std::lock_guard lock(mutex_);
    auto it = groupMembers_.find(groupUin);
    if (it == groupMembers_.end()) {
        return std::nullopt;
    }
    for (const auto& m : it->second) {
        if (m.uin == userUin) {
            return m;
        }
    }
    return std::nullopt;
}

std::optional<protocol::BotStranger> ContactCache::findStranger(uint64_t userUin) const {
    std::lock_guard lock(mutex_);
    if (auto it = strangers_.find(userUin); it != strangers_.end()) {
        return it->second;
    }
    return std::nullopt;
}

MessageIdStore::MessageIdStore(size_t maxEntries)
    : maxEntries_(maxEntries == 0 ? 1 : maxEntries) {}

int64_t MessageIdStore::record(const protocol::BotMessage& message) {
    std::lock_guard lock(mutex_);

    const SeqKey seqKey{
        static_cast<uint8_t>(message.chatType),
        message.peerUin,
        message.sequence,
    };
    if (message.sequence != 0 && message.peerUin != 0) {
        if (auto it = idBySeq_.find(seqKey); it != idBySeq_.end()) {
            return it->second;
        }
    }

    const int64_t id = nextId_++;
    MessageRecord rec;
    rec.messageId = id;
    rec.chatType = message.chatType;
    rec.peerUin = message.peerUin;
    rec.peerUid = message.peerUid;
    rec.senderUin = message.senderUin;
    rec.senderUid = message.senderUid;
    rec.senderName = message.senderName;
    rec.sequence = message.sequence;
    rec.clientSequence = message.clientSequence;
    rec.random = message.random;
    rec.timestamp = message.timestamp;
    rec.qqMsgUid = message.messageUid;
    rec.segments = message.segments;

    byId_.emplace(id, std::move(rec));
    order_.push_back(id);
    if (message.sequence != 0 && message.peerUin != 0) {
        idBySeq_[seqKey] = id;
    }

    while (order_.size() > maxEntries_) {
        const int64_t oldestId = order_.front();
        order_.pop_front();
        if (auto oldIt = byId_.find(oldestId); oldIt != byId_.end()) {
            const SeqKey oldSeq{
                static_cast<uint8_t>(oldIt->second.chatType),
                oldIt->second.peerUin,
                oldIt->second.sequence,
            };
            if (auto sIt = idBySeq_.find(oldSeq); sIt != idBySeq_.end() && sIt->second == oldestId) {
                idBySeq_.erase(sIt);
            }
            byId_.erase(oldIt);
        }
    }
    return id;
}

void MessageIdStore::markRecalled(protocol::ChatType chatType, uint64_t peerUin, uint64_t sequence) {
    if (peerUin == 0 || sequence == 0) {
        return;
    }
    std::lock_guard lock(mutex_);
    const SeqKey key{static_cast<uint8_t>(chatType), peerUin, sequence};
    if (auto it = idBySeq_.find(key); it != idBySeq_.end()) {
        if (auto recIt = byId_.find(it->second); recIt != byId_.end()) {
            recIt->second.recalled = true;
        }
    }
}

void MessageIdStore::markRecalledById(int64_t messageId) {
    std::lock_guard lock(mutex_);
    if (auto it = byId_.find(messageId); it != byId_.end()) {
        it->second.recalled = true;
    }
}

void MessageIdStore::clear() {
    std::lock_guard lock(mutex_);
    order_.clear();
    byId_.clear();
    idBySeq_.clear();
}

std::optional<MessageIdStore::CachedImage> MessageIdStore::findImage(std::string_view fileId) const {
    std::lock_guard lock(mutex_);
    // Prefer the newest occurrence when the same image has been forwarded.
    for (auto it = order_.rbegin(); it != order_.rend(); ++it) {
        const auto& record = byId_.at(*it);
        if (record.recalled) continue;
        for (const auto& segment : record.segments) {
            if (segment.kind == protocol::SegmentKind::Image && segment.fileId == fileId) {
                return CachedImage{record.chatType, segment};
            }
        }
    }
    return std::nullopt;
}

std::optional<MessageRecord> MessageIdStore::findById(int64_t messageId) const {
    std::lock_guard lock(mutex_);
    if (auto it = byId_.find(messageId); it != byId_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<int64_t> MessageIdStore::findIdBySeq(
    protocol::ChatType chatType,
    uint64_t peerUin,
    uint64_t sequence) const {
    if (peerUin == 0 || sequence == 0) {
        return std::nullopt;
    }
    std::lock_guard lock(mutex_);
    const SeqKey key{static_cast<uint8_t>(chatType), peerUin, sequence};
    if (auto it = idBySeq_.find(key); it != idBySeq_.end()) {
        return it->second;
    }
    return std::nullopt;
}

struct BotClient::Impl {
    BotClient* owner{nullptr};
    std::shared_ptr<session::BotSession> session;
    ContactCache contacts;
    MessageIdStore messageStore;
    std::mutex cbMutex;
    std::map<uint64_t, BotClientCallbacks> listeners;
    uint64_t nextListenerId{1};
    std::atomic<uint64_t> clientSequence{1000};
    std::atomic<bool> sukiCommandEnabled{true};
    std::optional<std::chrono::steady_clock::time_point> onlineSince;
    mutable std::mutex rkeyMutex;
    std::string groupRKey;
    std::string privateRKey;
    std::chrono::steady_clock::time_point rkeyFetched{};
    std::chrono::seconds rkeyTtl{0};

    Impl(std::shared_ptr<session::BotSession> s, size_t maxMessageHistory)
        : session(std::move(s)), messageStore(maxMessageHistory) {}

    void replySuki(const protocol::BotMessage& message) {
        if (!owner || !session || !session->isOnline()) {
            return;
        }
        const auto elapsed = onlineSince
            ? std::chrono::duration_cast<std::chrono::seconds>(
                  std::chrono::steady_clock::now() - *onlineSince)
            : std::chrono::seconds{0};
        std::string text = "DeepSuki QQNT ";
        text.append(kFrameworkVersion);
        text += "\n在线时长 ";
        text += formatOnlineDuration(elapsed);
        std::vector<protocol::MessageSegment> segments{
            protocol::MessageSegment::makeText(std::move(text))};
        if (message.chatType == protocol::ChatType::Group) {
            if (message.peerUin != 0) {
                owner->sendGroupMessage(message.peerUin, std::move(segments), {});
            }
            return;
        }
        const uint64_t peer = message.peerUin != 0 ? message.peerUin : message.senderUin;
        if (peer != 0 && peer != session->uin()) {
            owner->sendPrivateMessage(peer, std::move(segments), {});
        }
    }

    std::vector<BotClientCallbacks> snapshotListeners() {
        std::lock_guard lock(cbMutex);
        std::vector<BotClientCallbacks> out;
        out.reserve(listeners.size());
        for (const auto& [id, cb] : listeners) {
            (void)id;
            out.push_back(cb);
        }
        return out;
    }

    void handlePushPacket(codec::SsoResponse packet) {
        if (packet.command != "trpc.msg.olpush.OlPushService.MsgPush") {
            for (const auto& cb : snapshotListeners()) {
                if (cb.onOtherPushPacket) {
                    cb.onOtherPushPacket(packet);
                }
            }
            return;
        }

        const uint64_t selfUin = session ? session->uin() : 0;
        auto parsedPacket = protocol::parseMsgPushPacket(packet.payload, selfUin);
        if (parsedPacket.pushFlag != 0 && !parsedPacket.pushToken.empty() &&
            session && session->isOnline()) {
            session->sendSsoRequest(
                makeDefaultSsoOptions(
                    "trpc.msg.olpush.OlPushService.SsoPushAck",
                    protocol::buildSsoPushAckRequest(parsedPacket.pushToken)),
                [](std::expected<codec::SsoResponse, msf::SsoError>) {});
        }
        auto& parsed = parsedPacket.event;
        if (!parsed.has_value()) {
            return;
        }

        if (auto* msg = std::get_if<protocol::BotMessage>(&*parsed)) {
            enrichMessage(*msg);
            const bool seen = msg->sequence != 0 && msg->peerUin != 0 &&
                messageStore.findIdBySeq(msg->chatType, msg->peerUin, msg->sequence).has_value();
            const int64_t msgId = messageStore.record(*msg);
            if (sukiCommandEnabled.load() && isSukiCommand(*msg)) {
                if (!seen) {
                    replySuki(*msg);
                }
                return;
            }
            for (const auto& cb : snapshotListeners()) {
                if (cb.onMessage) {
                    cb.onMessage(*msg, msgId);
                }
            }
            return;
        }

        enrichEvent(*parsed);
        const bool isRequest =
            std::holds_alternative<protocol::FriendRequestNotice>(*parsed) ||
            std::holds_alternative<protocol::GroupJoinRequestNotice>(*parsed) ||
            std::holds_alternative<protocol::GroupInviteNotice>(*parsed);

        for (const auto& cb : snapshotListeners()) {
            if (isRequest) {
                if (cb.onRequest) {
                    cb.onRequest(*parsed);
                }
            } else if (cb.onNotice) {
                cb.onNotice(*parsed);
            }
        }
    }

    void enrichMessage(protocol::BotMessage& msg) {
        contacts.learnIdentity(msg.senderUin, msg.senderUid);
        contacts.learnIdentity(msg.receiverUin, msg.receiverUid);

        if (msg.senderUin == 0 && !msg.senderUid.empty()) {
            msg.senderUin = contacts.resolveUin(msg.senderUid);
        }
        if (msg.peerUin == 0 && !msg.peerUid.empty()) {
            msg.peerUin = contacts.resolveUin(msg.peerUid);
        }

        if (msg.chatType == protocol::ChatType::Group && msg.senderName.empty() && msg.senderUin != 0) {
            if (auto member = contacts.findGroupMember(msg.peerUin, msg.senderUin); member.has_value()) {
                msg.senderCard = member->card;
                msg.senderName = !member->card.empty() ? member->card : member->nickname;
            }
        } else if (msg.chatType != protocol::ChatType::Group && msg.senderName.empty() && msg.senderUin != 0) {
            if (auto fr = contacts.findFriend(msg.senderUin); fr.has_value()) {
                msg.senderName = !fr->remark.empty() ? fr->remark : fr->nickname;
            }
        }

        for (auto& seg : msg.segments) {
            if (seg.kind == protocol::SegmentKind::Mention && !seg.mentionAll) {
                if (seg.targetUin == 0 && !seg.targetUid.empty()) {
                    seg.targetUin = contacts.resolveUin(seg.targetUid);
                } else if (seg.targetUin != 0 && !seg.targetUid.empty()) {
                    contacts.learnIdentity(seg.targetUin, seg.targetUid);
                }
            } else if (seg.kind == protocol::SegmentKind::Reply) {
                if (seg.replySenderUin == 0 && !seg.replySenderUid.empty()) {
                    seg.replySenderUin = contacts.resolveUin(seg.replySenderUid);
                }
            }
        }
    }

    void enrichEvent(protocol::PushEvent& ev) {
        if (auto* fr = std::get_if<protocol::FriendRecallNotice>(&ev)) {
            if (fr->fromUin == 0) {
                fr->fromUin = contacts.resolveUin(fr->fromUid);
            }
            if (fr->toUin == 0) {
                fr->toUin = contacts.resolveUin(fr->toUid);
            }
            const uint64_t peer = fr->fromUin != 0 ? fr->fromUin : fr->toUin;
            messageStore.markRecalled(protocol::ChatType::Private, peer, fr->sequence);
        } else if (auto* gr = std::get_if<protocol::GroupRecallNotice>(&ev)) {
            if (gr->operatorUin == 0) {
                gr->operatorUin = contacts.resolveUin(gr->operatorUid);
            }
            if (gr->authorUin == 0) {
                gr->authorUin = contacts.resolveUin(gr->authorUid);
            }
            messageStore.markRecalled(protocol::ChatType::Group, gr->groupUin, gr->sequence);
        } else if (auto* grx = std::get_if<protocol::GroupReactionNotice>(&ev)) {
            if (grx->operatorUin == 0) {
                grx->operatorUin = contacts.resolveUin(grx->operatorUid);
            }
        } else if (auto* mc = std::get_if<protocol::GroupMemberChangeNotice>(&ev)) {
            if (mc->memberUin == 0) {
                mc->memberUin = contacts.resolveUin(mc->memberUid);
            }
            if (mc->operatorUin == 0) {
                mc->operatorUin = contacts.resolveUin(mc->operatorUid);
            }
        } else if (auto* jr = std::get_if<protocol::GroupJoinRequestNotice>(&ev)) {
            if (jr->targetUin == 0) {
                jr->targetUin = contacts.resolveUin(jr->targetUid);
            }
        } else if (auto* inv = std::get_if<protocol::GroupInviteNotice>(&ev)) {
            if (inv->targetUin == 0) {
                inv->targetUin = contacts.resolveUin(inv->targetUid);
            }
            if (inv->invitorUin == 0) {
                inv->invitorUin = contacts.resolveUin(inv->invitorUid);
            }
        }
    }
};

BotClient::BotClient(
    std::shared_ptr<session::BotSession> session,
    size_t maxMessageHistory)
    : impl_(std::make_shared<Impl>(std::move(session), maxMessageHistory)) {
    impl_->owner = this;
    if (!impl_->session) {
        return;
    }

    std::weak_ptr<Impl> weakImpl = impl_;
    session::BotSessionCallbacks sessionCallbacks;
    sessionCallbacks.onQrCode = [weakImpl](std::vector<uint8_t> png, std::string url) {
        if (auto impl = weakImpl.lock()) {
            for (const auto& cb : impl->snapshotListeners()) {
                if (cb.onQrCode) {
                    cb.onQrCode(png, url);
                }
            }
        }
    };
    sessionCallbacks.onStateChanged = [weakImpl](session::QrLoginState state) {
        if (auto impl = weakImpl.lock()) {
            for (const auto& cb : impl->snapshotListeners()) {
                if (cb.onStateChanged) {
                    cb.onStateChanged(state);
                }
            }
        }
    };
    sessionCallbacks.onLoginResult = [weakImpl](bool ok, int rc, std::string msg) {
        if (auto impl = weakImpl.lock()) {
            for (const auto& cb : impl->snapshotListeners()) {
                if (cb.onLoginResult) {
                    cb.onLoginResult(ok, rc, msg);
                }
            }
        }
    };
    sessionCallbacks.onOnline = [weakImpl]() {
        if (auto impl = weakImpl.lock()) {
            impl->onlineSince = std::chrono::steady_clock::now();
            if (impl->session && impl->session->uin() != 0 && !impl->session->uid().empty()) {
                impl->contacts.learnIdentity(impl->session->uin(), impl->session->uid());
            }
            for (const auto& cb : impl->snapshotListeners()) {
                if (cb.onOnline) {
                    cb.onOnline();
                }
            }
            if (impl->owner) {
                impl->owner->fetchRKeys([weakImpl](auto res) {
                    if (auto current = weakImpl.lock(); current && current->owner && res.has_value()) {
                        current->owner->rememberRKeys(std::move(*res));
                    }
                });
            }
        }
    };
    sessionCallbacks.onOffline = [weakImpl](std::string reason, std::string title, std::string msg) {
        if (auto impl = weakImpl.lock()) {
            impl->onlineSince.reset();
            for (const auto& cb : impl->snapshotListeners()) {
                if (cb.onOffline) {
                    cb.onOffline(reason, title, msg);
                }
            }
        }
    };
    sessionCallbacks.onReconnect = [weakImpl](unsigned attempt, std::chrono::milliseconds delay, std::string reason) {
        if (auto impl = weakImpl.lock()) {
            for (const auto& cb : impl->snapshotListeners()) {
                if (cb.onReconnect) {
                    cb.onReconnect(attempt, delay, reason);
                }
            }
        }
    };
    sessionCallbacks.onDiagnostic = [weakImpl](std::string level, std::string message) {
        if (auto impl = weakImpl.lock()) {
            for (const auto& cb : impl->snapshotListeners()) {
                if (cb.onDiagnostic) cb.onDiagnostic(level, message);
            }
        }
    };
    sessionCallbacks.onPushPacket = [weakImpl](codec::SsoResponse packet) {
        if (auto impl = weakImpl.lock()) {
            impl->handlePushPacket(std::move(packet));
        }
    };

    impl_->session->setCallbacks(std::move(sessionCallbacks));
}

BotClient::~BotClient() {
    if (impl_ && impl_->session) {
        impl_->session->setCallbacks(session::BotSessionCallbacks{});
    }
}

std::shared_ptr<session::BotSession> BotClient::session() const noexcept { return impl_->session; }
ContactCache& BotClient::contacts() noexcept { return impl_->contacts; }
const ContactCache& BotClient::contacts() const noexcept { return impl_->contacts; }
MessageIdStore& BotClient::messageStore() noexcept { return impl_->messageStore; }
const MessageIdStore& BotClient::messageStore() const noexcept { return impl_->messageStore; }

void BotClient::setCallbacks(BotClientCallbacks callbacks) {
    std::lock_guard lock(impl_->cbMutex);
    impl_->listeners[0] = std::move(callbacks);
}

uint64_t BotClient::addListener(BotClientCallbacks callbacks) {
    std::lock_guard lock(impl_->cbMutex);
    const uint64_t id = impl_->nextListenerId++;
    impl_->listeners.emplace(id, std::move(callbacks));
    return id;
}

void BotClient::removeListener(uint64_t listenerId) {
    std::lock_guard lock(impl_->cbMutex);
    impl_->listeners.erase(listenerId);
}

void BotClient::setSukiCommandEnabled(bool enabled) {
    impl_->sukiCommandEnabled.store(enabled);
}

bool BotClient::sukiCommandEnabled() const noexcept {
    return impl_->sukiCommandEnabled.load();
}

void BotClient::sendGroupMessage(
    uint64_t groupUin,
    std::vector<protocol::MessageSegment> segments,
    std::function<void(std::expected<SentMessageInfo, std::string>)> callback) {
    if (!impl_->session || !impl_->session->isOnline()) {
        if (callback) {
            callback(std::unexpected(std::string("BotSession is not online")));
        }
        return;
    }

    auto fillSegmentUids = [groupUin](Impl& impl, std::vector<protocol::MessageSegment>& segs) -> bool {
        bool anyMissing = false;
        for (auto& seg : segs) {
            if (seg.kind == protocol::SegmentKind::Mention && !seg.mentionAll && seg.targetUin != 0) {
                if (seg.targetUid.empty()) {
                    seg.targetUid = (seg.targetUin == impl.session->uin() && !impl.session->uid().empty())
                                        ? impl.session->uid()
                                        : impl.contacts.resolveUid(seg.targetUin);
                }
                if (seg.text.empty()) {
                    if (auto member = impl.contacts.findGroupMember(groupUin, seg.targetUin)) {
                        const auto& name = member->card.empty() ? member->nickname : member->card;
                        if (!name.empty()) seg.text = name.front() == '@' ? name : "@" + name;
                    }
                }
                if (seg.targetUid.empty() || (seg.text.empty() && !impl.contacts.hasGroupMembers(groupUin))) {
                    anyMissing = true;
                }
            } else if (seg.kind == protocol::SegmentKind::Reply && seg.replySenderUin != 0 &&
                       seg.replySenderUid.empty()) {
                seg.replySenderUid =
                    (seg.replySenderUin == impl.session->uin() && !impl.session->uid().empty())
                        ? impl.session->uid()
                        : impl.contacts.resolveUid(seg.replySenderUin);
                if (seg.replySenderUid.empty()) {
                    anyMissing = true;
                }
            }
        }
        return anyMissing;
    };

    std::weak_ptr<Impl> weakImpl = impl_;
    auto performSend = std::make_shared<std::function<void(std::vector<protocol::MessageSegment>, bool)>>();
    const std::weak_ptr<std::function<void(std::vector<protocol::MessageSegment>, bool)>> weakSend = performSend;
    *performSend = [weakImpl, groupUin, callback, weakSend](
                       std::vector<protocol::MessageSegment> readySegs, bool prepared) mutable {
        auto impl = weakImpl.lock();
        if (!impl || !impl->session || !impl->session->isOnline()) {
            if (callback) {
                callback(std::unexpected(std::string("BotSession is not online")));
            }
            return;
        }
        if (!prepared) {
            auto performSend = weakSend.lock();
            if (!performSend) return;
            prepareOutboundSegments(
                impl->session,
                protocol::ChatType::Group,
                groupUin,
                {},
                std::move(readySegs),
                [impl](std::int64_t id) -> std::optional<CachedOutboundMessage> {
                    auto rec = impl->messageStore.findById(id);
                    if (!rec.has_value()) {
                        return std::nullopt;
                    }
                    CachedOutboundMessage cached;
                    cached.senderUin = rec->senderUin;
                    cached.senderUid = rec->senderUid;
                    cached.senderName = rec->senderName;
                    cached.time = rec->timestamp;
                    cached.segments = rec->segments;
                    return cached;
                },
                [performSend, callback](std::expected<PreparedOutbound, std::string> preparedSegs) {
                    if (!preparedSegs.has_value()) {
                        if (callback) {
                            callback(std::unexpected(preparedSegs.error()));
                        }
                        return;
                    }
                    if (preparedSegs->alreadySent.has_value() && preparedSegs->segments.empty()) {
                        if (callback) {
                            SentMessageInfo info;
                            info.protocolResult = *preparedSegs->alreadySent;
                            callback(std::move(info));
                        }
                        return;
                    }
                    (*performSend)(std::move(preparedSegs->segments), true);
                });
            return;
        }

        const uint64_t clientSeq = ++impl->clientSequence;
        const uint32_t random = nextRandomU32();
        protocol::OutboundMessageTarget target;
        target.chatType = protocol::ChatType::Group;
        target.groupUin = groupUin;

        auto payload = protocol::buildSendMsgRequest(target, readySegs, clientSeq, random);
        impl->session->sendSsoRequest(
            makeDefaultSsoOptions("MessageSvc.PbSendMsg", std::move(payload)),
            [weakImpl, groupUin, readySegs = std::move(readySegs), clientSeq, random,
             callback = std::move(callback)](
                std::expected<codec::SsoResponse, msf::SsoError> resp) mutable {
                if (!callback) {
                    return;
                }
                auto locked = weakImpl.lock();
                if (!locked) {
                    return;
                }
                if (!resp.has_value()) {
                    callback(std::unexpected(resp.error().message));
                    return;
                }
                if (resp->retcode != 0) {
                    callback(std::unexpected("PbSendMsg failed with retcode " + std::to_string(resp->retcode)));
                    return;
                }
                auto parsed = protocol::parseSendMsgResponse(resp->payload);
                if (!parsed.has_value()) {
                    callback(std::unexpected(parsed.error()));
                    return;
                }
                if (parsed->result != 0) {
                    callback(std::unexpected(
                        "PbSendMsg rejected with result " + std::to_string(parsed->result) +
                        (parsed->errorMessage.empty() ? "" : ": " + parsed->errorMessage)));
                    return;
                }
                parsed->random = random;
                if (parsed->clientSequence == 0) {
                    parsed->clientSequence = clientSeq;
                }
                if (parsed->timestamp == 0) {
                    parsed->timestamp = static_cast<uint64_t>(std::time(nullptr));
                }

                protocol::BotMessage localMsg;
                localMsg.chatType = protocol::ChatType::Group;
                localMsg.peerUin = groupUin;
                localMsg.senderUin = locked->session->uin();
                localMsg.senderUid = locked->session->uid();
                localMsg.sequence = parsed->sequence;
                localMsg.clientSequence = parsed->clientSequence;
                localMsg.random = random;
                localMsg.timestamp = parsed->timestamp;
                localMsg.isOutgoing = true;
                localMsg.segments = std::move(readySegs);

                SentMessageInfo out;
                out.messageId = locked->messageStore.record(localMsg);
                out.protocolResult = *parsed;
                callback(std::move(out));
            });
    };

    const bool missingUids = fillSegmentUids(*impl_, segments);
    if (missingUids && !impl_->contacts.hasGroupMembers(groupUin)) {
        fetchGroupMembers(
            groupUin,
            false,
            [weakImpl, segments = std::move(segments), fillSegmentUids, performSend](
                std::expected<std::vector<protocol::BotGroupMember>, std::string>) mutable {
                if (auto impl = weakImpl.lock()) {
                    (void)fillSegmentUids(*impl, segments);
                    (*performSend)(std::move(segments), false);
                }
            });
        return;
    }

    (*performSend)(std::move(segments), false);
}

void BotClient::sendPrivateMessage(
    uint64_t userUin,
    std::vector<protocol::MessageSegment> segments,
    std::function<void(std::expected<SentMessageInfo, std::string>)> callback) {
    if (!impl_->session || !impl_->session->isOnline()) {
        if (callback) {
            callback(std::unexpected(std::string("BotSession is not online")));
        }
        return;
    }

    auto resolvePeerUid = [](Impl& impl, uint64_t uin) -> std::string {
        if (uin == impl.session->uin() && !impl.session->uid().empty()) {
            return impl.session->uid();
        }
        return impl.contacts.resolveUid(uin);
    };

    std::weak_ptr<Impl> weakImpl = impl_;
    auto performSend = std::make_shared<std::function<void(std::string, std::vector<protocol::MessageSegment>, bool)>>();
    const std::weak_ptr<std::function<void(std::string, std::vector<protocol::MessageSegment>, bool)>> weakSend = performSend;
    *performSend = [weakImpl, userUin, callback, weakSend](
                       std::string peerUid,
                       std::vector<protocol::MessageSegment> readySegs,
                       bool prepared) mutable {
        auto impl = weakImpl.lock();
        if (!impl || !impl->session || !impl->session->isOnline()) {
            if (callback) {
                callback(std::unexpected(std::string("BotSession is not online")));
            }
            return;
        }
        if (peerUid.empty()) {
            if (callback) {
                callback(std::unexpected(
                    "Cannot resolve UID for user UIN " + std::to_string(userUin)));
            }
            return;
        }
        if (!prepared) {
            auto performSend = weakSend.lock();
            if (!performSend) return;
            prepareOutboundSegments(
                impl->session,
                protocol::ChatType::Private,
                userUin,
                peerUid,
                std::move(readySegs),
                [impl](std::int64_t id) -> std::optional<CachedOutboundMessage> {
                    auto rec = impl->messageStore.findById(id);
                    if (!rec.has_value()) {
                        return std::nullopt;
                    }
                    CachedOutboundMessage cached;
                    cached.senderUin = rec->senderUin;
                    cached.senderUid = rec->senderUid;
                    cached.senderName = rec->senderName;
                    cached.time = rec->timestamp;
                    cached.segments = rec->segments;
                    return cached;
                },
                [performSend, peerUid, callback](std::expected<PreparedOutbound, std::string> preparedSegs) {
                    if (!preparedSegs.has_value()) {
                        if (callback) {
                            callback(std::unexpected(preparedSegs.error()));
                        }
                        return;
                    }
                    if (preparedSegs->alreadySent.has_value() && preparedSegs->segments.empty()) {
                        if (callback) {
                            SentMessageInfo info;
                            info.protocolResult = *preparedSegs->alreadySent;
                            callback(std::move(info));
                        }
                        return;
                    }
                    (*performSend)(peerUid, std::move(preparedSegs->segments), true);
                });
            return;
        }

        const uint64_t clientSeq = ++impl->clientSequence;
        const uint32_t random = nextRandomU32();
        protocol::OutboundMessageTarget target;
        target.chatType = protocol::ChatType::Private;
        target.peerUin = userUin;
        target.peerUid = peerUid;

        auto payload = protocol::buildSendMsgRequest(target, readySegs, clientSeq, random);
        impl->session->sendSsoRequest(
            makeDefaultSsoOptions("MessageSvc.PbSendMsg", std::move(payload)),
            [weakImpl, userUin, peerUid, readySegs = std::move(readySegs), clientSeq, random,
             callback = std::move(callback)](
                std::expected<codec::SsoResponse, msf::SsoError> resp) mutable {
                if (!callback) {
                    return;
                }
                auto locked = weakImpl.lock();
                if (!locked) {
                    return;
                }
                if (!resp.has_value()) {
                    callback(std::unexpected(resp.error().message));
                    return;
                }
                if (resp->retcode != 0) {
                    callback(std::unexpected("PbSendMsg failed with retcode " + std::to_string(resp->retcode)));
                    return;
                }
                auto parsed = protocol::parseSendMsgResponse(resp->payload);
                if (!parsed.has_value()) {
                    callback(std::unexpected(parsed.error()));
                    return;
                }
                if (parsed->result != 0) {
                    callback(std::unexpected(
                        "PbSendMsg rejected with result " + std::to_string(parsed->result) +
                        (parsed->errorMessage.empty() ? "" : ": " + parsed->errorMessage)));
                    return;
                }
                parsed->random = random;
                if (parsed->clientSequence == 0) {
                    parsed->clientSequence = clientSeq;
                }
                if (parsed->timestamp == 0) {
                    parsed->timestamp = static_cast<uint64_t>(std::time(nullptr));
                }

                protocol::BotMessage localMsg;
                localMsg.chatType = protocol::ChatType::Private;
                localMsg.peerUin = userUin;
                localMsg.peerUid = peerUid;
                localMsg.senderUin = locked->session->uin();
                localMsg.senderUid = locked->session->uid();
                localMsg.receiverUin = userUin;
                localMsg.receiverUid = peerUid;
                localMsg.sequence = parsed->sequence;
                localMsg.clientSequence = parsed->clientSequence;
                localMsg.random = random;
                localMsg.timestamp = parsed->timestamp;
                localMsg.isOutgoing = true;
                localMsg.segments = std::move(readySegs);

                SentMessageInfo out;
                out.messageId = locked->messageStore.record(localMsg);
                out.protocolResult = *parsed;
                callback(std::move(out));
            });
    };

    std::string cachedUid = resolvePeerUid(*impl_, userUin);
    if (!cachedUid.empty()) {
        (*performSend)(std::move(cachedUid), std::move(segments), false);
        return;
    }

    fetchFriends(
        false,
        [weakImpl, userUin, resolvePeerUid, segments = std::move(segments), performSend](
            std::expected<std::vector<protocol::BotFriend>, std::string> fr) mutable {
            auto impl = weakImpl.lock();
            if (!impl) {
                return;
            }
            if (!fr.has_value()) {
                (*performSend)(std::string{}, std::move(segments), false);
                return;
            }
            std::string uid = resolvePeerUid(*impl, userUin);
            (*performSend)(std::move(uid), std::move(segments), false);
        });
}

void BotClient::recallMessageById(
    int64_t messageId,
    std::function<void(std::expected<void, std::string>)> callback) {
    auto rec = impl_->messageStore.findById(messageId);
    if (!rec.has_value()) {
        if (callback) {
            callback(std::unexpected("Unknown message_id: " + std::to_string(messageId)));
        }
        return;
    }
    std::weak_ptr<Impl> weakImpl = impl_;
    if (rec->chatType == protocol::ChatType::Group) {
        recallGroupMessage(
            rec->peerUin,
            rec->sequence,
            [weakImpl, messageId, callback = std::move(callback)](
                std::expected<void, std::string> res) {
                if (res.has_value()) {
                    if (auto impl = weakImpl.lock()) {
                        impl->messageStore.markRecalledById(messageId);
                    }
                }
                if (callback) {
                    callback(std::move(res));
                }
            });
        return;
    }

    recallPrivateMessage(
        rec->peerUin,
        rec->sequence,
        rec->random,
        static_cast<uint32_t>(rec->timestamp),
        rec->clientSequence,
        [weakImpl, messageId, callback = std::move(callback)](std::expected<void, std::string> res) {
            if (res.has_value()) {
                if (auto impl = weakImpl.lock()) {
                    impl->messageStore.markRecalledById(messageId);
                }
            }
            if (callback) {
                callback(std::move(res));
            }
        });
}

void BotClient::recallGroupMessage(
    uint64_t groupUin,
    uint64_t sequence,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "trpc.msg.msg_svc.MsgService.SsoGroupRecallMsg",
        protocol::buildGroupRecallMsgRequest(groupUin, sequence),
        [](std::span<const uint8_t>) -> std::expected<void, std::string> { return {}; },
        std::move(callback));
}

void BotClient::recallPrivateMessage(
    uint64_t userUin,
    uint64_t sequence,
    uint32_t random,
    uint32_t timestamp,
    uint64_t clientSequence,
    std::function<void(std::expected<void, std::string>)> callback) {
    std::string uid = impl_->contacts.resolveUid(userUin);
    if (uid.empty()) {
        if (callback) {
            callback(std::unexpected(
                "Cannot recall C2C message: UID unavailable for UIN " + std::to_string(userUin)));
        }
        return;
    }

    dispatchTypedSso(
        impl_->session,
        "trpc.msg.msg_svc.MsgService.SsoC2CRecallMsg",
        protocol::buildC2CRecallMsgRequest(uid, sequence, random, timestamp, clientSequence),
        [](std::span<const uint8_t>) -> std::expected<void, std::string> { return {}; },
        std::move(callback));
}

void BotClient::setEssenceMessage(
    uint64_t groupUin,
    uint64_t sequence,
    uint32_t random,
    bool enable,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        enable ? "OidbSvcTrpcTcp.0xeac_1" : "OidbSvcTrpcTcp.0xeac_2",
        protocol::buildSetEssenceOidb(groupUin, sequence, random, enable),
        protocol::parseSetEssenceOidb,
        std::move(callback));
}

void BotClient::getGroupHistory(
    uint64_t groupUin,
    uint64_t startSequence,
    uint64_t endSequence,
    std::function<void(std::expected<std::vector<protocol::BotMessage>, std::string>)> callback) {
    const uint64_t selfUin = impl_->session ? impl_->session->uin() : 0;
    std::weak_ptr<Impl> weakImpl = impl_;
    dispatchTypedSso(
        impl_->session,
        "trpc.msg.register_proxy.RegisterProxy.SsoGetGroupMsg",
        protocol::buildGetGroupMsgRequest(groupUin, startSequence, endSequence),
        [selfUin, weakImpl](std::span<const uint8_t> data)
            -> std::expected<std::vector<protocol::BotMessage>, std::string> {
            auto res = protocol::parseGetGroupMsgResponse(data, selfUin);
            if (res.has_value()) {
                if (auto impl = weakImpl.lock()) {
                    for (auto& msg : *res) {
                        impl->enrichMessage(msg);
                        (void)impl->messageStore.record(msg);
                    }
                }
            }
            return res;
        },
        std::move(callback));
}

void BotClient::getC2CHistory(
    uint64_t userUin,
    uint64_t startSequence,
    uint64_t endSequence,
    std::function<void(std::expected<std::vector<protocol::BotMessage>, std::string>)> callback) {
    std::string uid = impl_->contacts.resolveUid(userUin);
    if (uid.empty()) {
        if (callback) {
            callback(std::unexpected("Cannot get C2C history: UID unavailable for UIN " + std::to_string(userUin)));
        }
        return;
    }
    const uint64_t selfUin = impl_->session ? impl_->session->uin() : 0;
    std::weak_ptr<Impl> weakImpl = impl_;
    dispatchTypedSso(
        impl_->session,
        "trpc.msg.register_proxy.RegisterProxy.SsoGetC2cMsg",
        protocol::buildGetC2CMsgRequest(uid, startSequence, endSequence, userUin),
        [selfUin, weakImpl](std::span<const uint8_t> data)
            -> std::expected<std::vector<protocol::BotMessage>, std::string> {
            auto res = protocol::parseGetC2CMsgResponse(data, selfUin);
            if (res.has_value()) {
                if (auto impl = weakImpl.lock()) {
                    for (auto& msg : *res) {
                        impl->enrichMessage(msg);
                        (void)impl->messageStore.record(msg);
                    }
                }
            }
            return res;
        },
        std::move(callback));
}

void BotClient::getRoamHistory(
    uint64_t userUin,
    uint32_t time,
    uint32_t count,
    std::function<void(std::expected<std::vector<protocol::BotMessage>, std::string>)> callback) {
    std::string uid = impl_->contacts.resolveUid(userUin);
    if (uid.empty()) {
        if (callback) {
            callback(std::unexpected("Cannot get roam history: UID unavailable for UIN " + std::to_string(userUin)));
        }
        return;
    }
    const uint64_t selfUin = impl_->session ? impl_->session->uin() : 0;
    std::weak_ptr<Impl> weakImpl = impl_;
    dispatchTypedSso(
        impl_->session,
        "trpc.msg.register_proxy.RegisterProxy.SsoGetRoamMsg",
        protocol::buildGetRoamMsgRequest(uid, time, count),
        [selfUin, weakImpl](std::span<const uint8_t> data)
            -> std::expected<std::vector<protocol::BotMessage>, std::string> {
            auto res = protocol::parseGetRoamMsgResponse(data, selfUin);
            if (res.has_value()) {
                if (auto impl = weakImpl.lock()) {
                    for (auto& msg : *res) {
                        impl->enrichMessage(msg);
                        (void)impl->messageStore.record(msg);
                    }
                }
            }
            return res;
        },
        std::move(callback));
}

void BotClient::fetchFriends(
    bool forceRefresh,
    std::function<void(std::expected<std::vector<protocol::BotFriend>, std::string>)> callback) {
    if (!forceRefresh && impl_->contacts.hasFriends()) {
        if (callback) {
            callback(impl_->contacts.friends());
        }
        return;
    }

    struct PageState {
        std::vector<protocol::BotFriend> friends;
        std::vector<protocol::BotFriendCategory> categories;
        int pages{0};
    };
    auto pageState = std::make_shared<PageState>();
    auto fetchPage = std::make_shared<std::function<void(std::vector<uint8_t>)>>();
    const std::weak_ptr<std::function<void(std::vector<uint8_t>)>> weakPage = fetchPage;
    std::weak_ptr<Impl> weakImpl = impl_;

    *fetchPage = [weakImpl, pageState, weakPage, callback = std::move(callback)](
                     std::vector<uint8_t> cookie) mutable {
        auto impl = weakImpl.lock();
        auto fetchPage = weakPage.lock();
        if (!impl || !fetchPage) return;
        dispatchTypedSso(
            impl->session,
            "OidbSvcTrpcTcp.0xfd4_1",
            protocol::buildFetchFriendsOidb(13, 0, cookie),
            protocol::parseFetchFriendsOidb,
            [weakImpl, pageState, fetchPage, callback](
                std::expected<protocol::FetchFriendsPage, std::string> page) mutable {
                auto locked = weakImpl.lock();
                if (!locked) return;
                if (!page.has_value()) {
                    if (callback) {
                        callback(std::unexpected(page.error()));
                    }
                    return;
                }
                pageState->friends.insert(
                    pageState->friends.end(),
                    std::make_move_iterator(page->friends.begin()),
                    std::make_move_iterator(page->friends.end()));
                if (!page->categories.empty()) {
                    pageState->categories = std::move(page->categories);
                }
                ++pageState->pages;
                if (!page->isEnd && !page->nextCookie.empty() && pageState->pages < kMaxFriendPages) {
                    (*fetchPage)(std::move(page->nextCookie));
                    return;
                }
                locked->contacts.setFriends(pageState->friends, std::move(pageState->categories));
                if (callback) {
                    callback(std::move(pageState->friends));
                }
            });
    };
    (*fetchPage)({});
}

void BotClient::fetchGroups(
    bool forceRefresh,
    std::function<void(std::expected<std::vector<protocol::BotGroup>, std::string>)> callback) {
    if (!forceRefresh && impl_->contacts.hasGroups()) {
        if (callback) {
            callback(impl_->contacts.groups());
        }
        return;
    }

    std::weak_ptr<Impl> weakImpl = impl_;
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0xfe5_2",
        protocol::buildFetchGroupsOidb(),
        [weakImpl](std::span<const uint8_t> data)
            -> std::expected<std::vector<protocol::BotGroup>, std::string> {
            auto parsed = protocol::parseFetchGroupsOidb(data);
            if (parsed.has_value()) {
                if (auto impl = weakImpl.lock()) {
                    impl->contacts.setGroups(*parsed);
                }
            }
            return parsed;
        },
        std::move(callback));
}

void BotClient::fetchGroupMembers(
    uint64_t groupUin,
    bool forceRefresh,
    std::function<void(std::expected<std::vector<protocol::BotGroupMember>, std::string>)> callback) {
    if (!forceRefresh && impl_->contacts.hasGroupMembers(groupUin)) {
        if (callback) {
            callback(impl_->contacts.groupMembers(groupUin));
        }
        return;
    }

    struct PageState {
        std::vector<protocol::BotGroupMember> members;
        int pages{0};
    };
    auto pageState = std::make_shared<PageState>();
    auto fetchPage = std::make_shared<std::function<void(std::vector<uint8_t>)>>();
    const std::weak_ptr<std::function<void(std::vector<uint8_t>)>> weakPage = fetchPage;
    std::weak_ptr<Impl> weakImpl = impl_;

    *fetchPage = [weakImpl, groupUin, pageState, weakPage, callback = std::move(callback)](
                     std::vector<uint8_t> cookie) mutable {
        auto impl = weakImpl.lock();
        auto fetchPage = weakPage.lock();
        if (!impl || !fetchPage) return;
        dispatchTypedSso(
            impl->session,
            "OidbSvcTrpcTcp.0xfe7_3",
            protocol::buildFetchGroupMembersOidb(groupUin, cookie),
            protocol::parseFetchGroupMembersOidb,
            [weakImpl, groupUin, pageState, fetchPage, callback](
                std::expected<protocol::FetchGroupMembersPage, std::string> page) mutable {
                auto locked = weakImpl.lock();
                if (!locked) return;
                if (!page.has_value()) {
                    if (callback) {
                        callback(std::unexpected(page.error()));
                    }
                    return;
                }
                pageState->members.insert(
                    pageState->members.end(),
                    std::make_move_iterator(page->members.begin()),
                    std::make_move_iterator(page->members.end()));
                ++pageState->pages;
                if (!page->nextCookie.empty() && pageState->pages < kMaxGroupMemberPages) {
                    (*fetchPage)(std::move(page->nextCookie));
                    return;
                }
                locked->contacts.setGroupMembers(groupUin, pageState->members);
                if (callback) {
                    callback(std::move(pageState->members));
                }
            });
    };
    (*fetchPage)({});
}

void BotClient::fetchStranger(
    uint64_t userUin,
    std::function<void(std::expected<protocol::BotStranger, std::string>)> callback) {
    std::weak_ptr<Impl> weakImpl = impl_;
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0xfe1_2",
        protocol::buildFetchStrangerByUinOidb(userUin),
        [weakImpl](std::span<const uint8_t> data)
            -> std::expected<protocol::BotStranger, std::string> {
            auto res = protocol::parseFetchStrangerOidb(data);
            if (res.has_value()) {
                if (auto impl = weakImpl.lock()) {
                    impl->contacts.setStranger(*res);
                }
            }
            return res;
        },
        std::move(callback));
}

void BotClient::loadSelfProfile(std::function<void(std::string nickname)> callback) {
    if (!impl_->session || impl_->session->uin() == 0) {
        if (callback) callback({});
        return;
    }
    if (auto prof = impl_->session->accountProfile(); prof && !prof->nickname.empty()) {
        if (callback) callback(prof->nickname);
        return;
    }
    if (!impl_->session->isOnline()) {
        if (callback) callback({});
        return;
    }
    const uint64_t uin = impl_->session->uin();
    std::weak_ptr<session::BotSession> weakSession = impl_->session;
    fetchStranger(uin, [weakSession, callback = std::move(callback)](auto res) {
        std::string nick;
        if (res.has_value() && !res->nickname.empty()) {
            nick = res->nickname;
            if (auto session = weakSession.lock()) {
                auto profile = session->accountProfile().value_or(session::AccountProfile{});
                profile.nickname = nick;
                if (res->age <= 255) {
                    profile.age = static_cast<std::uint8_t>(res->age);
                }
                session->setAccountProfile(std::move(profile));
            }
        }
        if (callback) callback(std::move(nick));
    });
}

void BotClient::fetchGroupExtra(
    uint64_t groupUin,
    std::function<void(std::expected<protocol::BotGroupExtra, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x88d_0",
        protocol::buildFetchGroupExtraOidb(groupUin),
        protocol::parseFetchGroupExtraOidb,
        std::move(callback));
}

void BotClient::fetchFriendRequests(
    std::function<void(std::expected<std::vector<protocol::BotFriendRequest>, std::string>)> callback) {
    const std::string selfUid = impl_->session ? impl_->session->uid() : std::string{};
    const uint64_t selfUin = impl_->session ? impl_->session->uin() : 0;
    std::weak_ptr<Impl> weakImpl = impl_;
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x5cf_11",
        protocol::buildFetchFriendRequestsOidb(selfUid),
        [weakImpl, selfUid, selfUin](std::span<const uint8_t> data)
            -> std::expected<std::vector<protocol::BotFriendRequest>, std::string> {
            auto res = protocol::parseFetchFriendRequestsOidb(data);
            if (res.has_value()) {
                if (auto impl = weakImpl.lock()) {
                    for (auto& item : *res) {
                        item.initiatorUin = (item.initiatorUid == selfUid)
                                                ? selfUin
                                                : impl->contacts.resolveUin(item.initiatorUid);
                        item.targetUin = (item.targetUid == selfUid)
                                             ? selfUin
                                             : impl->contacts.resolveUin(item.targetUid);
                    }
                }
            }
            return res;
        },
        std::move(callback));
}

void BotClient::fetchGroupNotifications(
    uint64_t count,
    bool filtered,
    std::function<void(std::expected<std::vector<protocol::BotGroupNotification>, std::string>)> callback) {
    std::weak_ptr<Impl> weakImpl = impl_;
    dispatchTypedSso(
        impl_->session,
        filtered ? "OidbSvcTrpcTcp.0x10c0_2" : "OidbSvcTrpcTcp.0x10c0_1",
        protocol::buildFetchGroupNotificationsOidb(count, 0, filtered),
        [weakImpl, filtered](std::span<const uint8_t> data)
            -> std::expected<std::vector<protocol::BotGroupNotification>, std::string> {
            auto res = protocol::parseFetchGroupNotificationsOidb(data, filtered);
            if (res.has_value()) {
                if (auto impl = weakImpl.lock()) {
                    for (auto& item : *res) {
                        item.targetUin = impl->contacts.resolveUin(item.targetUid);
                        item.initiatorUin = impl->contacts.resolveUin(item.initiatorUid);
                        item.operatorUin = impl->contacts.resolveUin(item.operatorUid);
                    }
                }
            }
            return res;
        },
        std::move(callback));
}

void BotClient::setGroupNotification(
    uint64_t sequence,
    uint64_t subType,
    uint64_t groupUin,
    protocol::GroupNotificationOperate operate,
    std::string message,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x10c8_1",
        protocol::buildSetGroupNotificationOidb(sequence, subType, groupUin, operate, message),
        protocol::parseSetGroupNotificationOidb,
        std::move(callback));
}

void BotClient::setOnlineStatus(
    protocol::SetStatusRequest req,
    std::function<void(std::expected<protocol::SetStatusResult, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "trpc.qq_new_tech.status_svc.StatusService.SetStatus",
        protocol::buildSetStatusRequest(req),
        protocol::parseSetStatusResponse,
        std::move(callback));
}

void BotClient::fetchCookies(
    std::vector<std::string> domains,
    std::function<void(std::expected<std::map<std::string, std::string>, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x102a_0",
        protocol::buildFetchCookiesOidb(domains),
        protocol::parseFetchCookiesOidb,
        std::move(callback));
}

void BotClient::fetchClientKey(
    std::function<void(std::expected<protocol::ClientKeyResult, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x102a_1",
        protocol::buildFetchClientKeyOidb(),
        protocol::parseFetchClientKeyOidb,
        std::move(callback));
}

void BotClient::muteGroupGlobal(
    uint64_t groupUin,
    bool isMute,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x89a_0",
        protocol::buildGroupMuteGlobalOidb(groupUin, isMute),
        protocol::parseGroupMuteGlobalOidb,
        std::move(callback));
}

void BotClient::muteGroupMember(
    uint64_t groupUin,
    uint64_t userUin,
    uint32_t durationSeconds,
    std::function<void(std::expected<void, std::string>)> callback) {
    std::weak_ptr<Impl> weakImpl = impl_;
    auto dispatchWithUid = [weakImpl, groupUin, userUin, durationSeconds, callback](const std::string& uid) mutable {
        auto impl = weakImpl.lock();
        if (!impl) return;
        if (uid.empty()) {
            if (callback) callback(std::unexpected("Cannot resolve UID for member " + std::to_string(userUin)));
            return;
        }
        dispatchTypedSso(
            impl->session,
            "OidbSvcTrpcTcp.0x1253_1",
            protocol::buildGroupMuteMemberOidb(groupUin, uid, durationSeconds),
            protocol::parseGroupMuteMemberOidb,
            std::move(callback));
    };
    if (std::string uid = impl_->contacts.resolveUid(userUin); !uid.empty()) {
        dispatchWithUid(uid);
        return;
    }
    fetchGroupMembers(groupUin, false, [weakImpl, userUin, dispatchWithUid = std::move(dispatchWithUid)](auto) mutable {
        if (auto impl = weakImpl.lock()) {
            dispatchWithUid(impl->contacts.resolveUid(userUin));
        }
    });
}

void BotClient::kickGroupMember(
    uint64_t groupUin,
    uint64_t userUin,
    bool rejectAddRequest,
    std::string reason,
    std::function<void(std::expected<void, std::string>)> callback) {
    std::weak_ptr<Impl> weakImpl = impl_;
    auto dispatchWithUid = [weakImpl, groupUin, userUin, rejectAddRequest, reason = std::move(reason), callback](
                               const std::string& uid) mutable {
        auto impl = weakImpl.lock();
        if (!impl) return;
        if (uid.empty()) {
            if (callback) callback(std::unexpected("Cannot resolve UID for member " + std::to_string(userUin)));
            return;
        }
        dispatchTypedSso(
            impl->session,
            "OidbSvcTrpcTcp.0x8a0_1",
            protocol::buildGroupKickMemberOidb(groupUin, uid, rejectAddRequest, reason),
            protocol::parseGroupKickMemberOidb,
            std::move(callback));
    };
    if (std::string uid = impl_->contacts.resolveUid(userUin); !uid.empty()) {
        dispatchWithUid(uid);
        return;
    }
    fetchGroupMembers(groupUin, false, [weakImpl, userUin, dispatchWithUid = std::move(dispatchWithUid)](auto) mutable {
        if (auto impl = weakImpl.lock()) {
            dispatchWithUid(impl->contacts.resolveUid(userUin));
        }
    });
}

void BotClient::renameGroup(
    uint64_t groupUin,
    std::string name,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x89a_15",
        protocol::buildGroupRenameOidb(groupUin, name),
        protocol::parseGroupRenameOidb,
        std::move(callback));
}

void BotClient::setGroupMemberCard(
    uint64_t groupUin,
    uint64_t userUin,
    std::string card,
    std::function<void(std::expected<void, std::string>)> callback) {
    std::weak_ptr<Impl> weakImpl = impl_;
    auto dispatchWithUid = [weakImpl, groupUin, userUin, card = std::move(card), callback](
                               const std::string& uid) mutable {
        auto impl = weakImpl.lock();
        if (!impl) return;
        if (uid.empty()) {
            if (callback) callback(std::unexpected("Cannot resolve UID for member " + std::to_string(userUin)));
            return;
        }
        dispatchTypedSso(
            impl->session,
            "OidbSvcTrpcTcp.0x8fc_3",
            protocol::buildGroupMemberCardOidb(groupUin, uid, card),
            protocol::parseGroupMemberCardOidb,
            std::move(callback));
    };
    if (std::string uid = impl_->contacts.resolveUid(userUin); !uid.empty()) {
        dispatchWithUid(uid);
        return;
    }
    fetchGroupMembers(groupUin, false, [weakImpl, userUin, dispatchWithUid = std::move(dispatchWithUid)](auto) mutable {
        if (auto impl = weakImpl.lock()) {
            dispatchWithUid(impl->contacts.resolveUid(userUin));
        }
    });
}

void BotClient::setGroupMemberSpecialTitle(
    uint64_t groupUin,
    uint64_t userUin,
    std::string title,
    std::function<void(std::expected<void, std::string>)> callback) {
    std::weak_ptr<Impl> weakImpl = impl_;
    auto dispatchWithUid = [weakImpl, groupUin, userUin, title = std::move(title), callback](
                               const std::string& uid) mutable {
        auto impl = weakImpl.lock();
        if (!impl) return;
        if (uid.empty()) {
            if (callback) callback(std::unexpected("Cannot resolve UID for member " + std::to_string(userUin)));
            return;
        }
        dispatchTypedSso(
            impl->session,
            "OidbSvcTrpcTcp.0x8fc_2",
            protocol::buildGroupSpecialTitleOidb(groupUin, uid, title),
            protocol::parseGroupSpecialTitleOidb,
            std::move(callback));
    };
    if (std::string uid = impl_->contacts.resolveUid(userUin); !uid.empty()) {
        dispatchWithUid(uid);
        return;
    }
    fetchGroupMembers(groupUin, false, [weakImpl, userUin, dispatchWithUid = std::move(dispatchWithUid)](auto) mutable {
        if (auto impl = weakImpl.lock()) {
            dispatchWithUid(impl->contacts.resolveUid(userUin));
        }
    });
}

void BotClient::quitGroup(
    uint64_t groupUin,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x1097_1",
        protocol::buildGroupQuitOidb(groupUin),
        protocol::parseGroupQuitOidb,
        std::move(callback));
}

void BotClient::transferGroupOwner(
    uint64_t groupUin,
    uint64_t newOwnerUin,
    std::function<void(std::expected<void, std::string>)> callback) {
    const uint64_t oldOwner = impl_->session ? impl_->session->uin() : 0;
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x89e_0",
        protocol::buildGroupTransferOidb(groupUin, oldOwner, newOwnerUin),
        protocol::parseGroupTransferOidb,
        std::move(callback));
}

void BotClient::setGroupRemark(
    uint64_t groupUin,
    std::string remark,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0xf16_1",
        protocol::buildGroupRemarkOidb(groupUin, remark),
        protocol::parseGroupRemarkOidb,
        std::move(callback));
}

void BotClient::groupClockIn(
    uint64_t groupUin,
    std::function<void(std::expected<protocol::BotGroupClockInResult, std::string>)> callback) {
    const uint64_t selfUin = impl_->session ? impl_->session->uin() : 0;
    const std::string ver = impl_->session ? impl_->session->clientProfile().version : std::string{};
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0xeb7_1",
        protocol::buildGroupClockInOidb(selfUin, groupUin, ver),
        protocol::parseGroupClockInOidb,
        std::move(callback));
}

void BotClient::sendNudge(
    uint64_t peerUin,
    uint64_t targetUin,
    bool isGroup,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0xed3_1",
        protocol::buildNudgeOidb(peerUin, targetUin, isGroup),
        protocol::parseNudgeOidb,
        std::move(callback));
}

void BotClient::setGroupAdmin(
    uint64_t groupUin,
    uint64_t userUin,
    bool isAdmin,
    std::function<void(std::expected<void, std::string>)> callback) {
    std::weak_ptr<Impl> weakImpl = impl_;
    auto dispatchWithUid = [weakImpl, groupUin, userUin, isAdmin, callback](const std::string& uid) mutable {
        auto impl = weakImpl.lock();
        if (!impl) return;
        if (uid.empty()) {
            if (callback) callback(std::unexpected("Cannot resolve UID for member " + std::to_string(userUin)));
            return;
        }
        dispatchTypedSso(
            impl->session,
            "OidbSvcTrpcTcp.0x1096_1",
            protocol::buildSetGroupAdminOidb(groupUin, uid, isAdmin),
            protocol::parseSetGroupAdminOidb,
            std::move(callback));
    };
    if (std::string uid = impl_->contacts.resolveUid(userUin); !uid.empty()) {
        dispatchWithUid(uid);
        return;
    }
    fetchGroupMembers(groupUin, false, [weakImpl, userUin, dispatchWithUid = std::move(dispatchWithUid)](auto) mutable {
        if (auto impl = weakImpl.lock()) {
            dispatchWithUid(impl->contacts.resolveUid(userUin));
        }
    });
}

void BotClient::deleteFriend(
    uint64_t userUin,
    bool block,
    std::function<void(std::expected<void, std::string>)> callback) {
    std::weak_ptr<Impl> weakImpl = impl_;
    auto dispatchWithUid = [weakImpl, userUin, block, callback](const std::string& uid) mutable {
        auto impl = weakImpl.lock();
        if (!impl) return;
        if (uid.empty()) {
            if (callback) callback(std::unexpected("Cannot resolve UID for user " + std::to_string(userUin)));
            return;
        }
        dispatchTypedSso(
            impl->session,
            "OidbSvcTrpcTcp.0x126b_0",
            protocol::buildDeleteFriendOidb(uid, block),
            protocol::parseDeleteFriendOidb,
            std::move(callback));
    };
    if (std::string uid = impl_->contacts.resolveUid(userUin); !uid.empty()) {
        dispatchWithUid(uid);
        return;
    }
    fetchFriends(false, [weakImpl, userUin, dispatchWithUid = std::move(dispatchWithUid)](auto) mutable {
        if (auto impl = weakImpl.lock()) {
            dispatchWithUid(impl->contacts.resolveUid(userUin));
        }
    });
}

void BotClient::setFriendRequest(
    std::string targetUid,
    bool accept,
    std::function<void(std::expected<void, std::string>)> callback) {
    if (targetUid.empty()) {
        if (callback) callback(std::unexpected(std::string("Friend request uid is empty")));
        return;
    }
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0xb5d_44",
        protocol::buildSetFriendRequestOidb(targetUid, accept),
        protocol::parseSetFriendRequestOidb,
        std::move(callback));
}

void BotClient::sendFriendLike(
    uint64_t userUin,
    uint32_t count,
    std::function<void(std::expected<void, std::string>)> callback) {
    std::weak_ptr<Impl> weakImpl = impl_;
    auto dispatchWithUid = [weakImpl, userUin, count, callback](const std::string& uid) mutable {
        auto impl = weakImpl.lock();
        if (!impl) return;
        if (uid.empty()) {
            if (callback) callback(std::unexpected("Cannot resolve UID for user " + std::to_string(userUin)));
            return;
        }
        dispatchTypedSso(
            impl->session,
            "OidbSvcTrpcTcp.0x7e5_104",
            protocol::buildFriendLikeOidb(uid, count),
            protocol::parseFriendLikeOidb,
            std::move(callback));
    };
    if (std::string uid = impl_->contacts.resolveUid(userUin); !uid.empty()) {
        dispatchWithUid(uid);
        return;
    }
    fetchFriends(false, [weakImpl, userUin, dispatchWithUid = std::move(dispatchWithUid)](auto) mutable {
        if (auto impl = weakImpl.lock()) {
            dispatchWithUid(impl->contacts.resolveUid(userUin));
        }
    });
}

void BotClient::recallNudge(
    protocol::RecallNudgeRequest request,
    std::function<void(std::expected<void, std::string>)> callback) {
    auto payload = protocol::buildRecallNudgeOidb(request);
    if (!payload.has_value()) {
        if (callback) callback(std::unexpected(payload.error()));
        return;
    }
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0xf51_1",
        std::move(*payload),
        protocol::parseRecallNudgeOidb,
        std::move(callback));
}

void BotClient::fetchRKeys(
    std::function<void(std::expected<std::vector<protocol::RKeyEntry>, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x9067_202",
        protocol::buildFetchRKeyOidb(),
        protocol::parseFetchRKeyOidb,
        std::move(callback));
}

void BotClient::rememberRKeys(std::vector<protocol::RKeyEntry> keys) {
    std::string groupKey;
    std::string privateKey;
    std::uint64_t ttl = 0;
    for (auto& key : keys) {
        if (key.rkey.empty()) {
            continue;
        }
        if (key.ttlSeconds > 0 && (ttl == 0 || key.ttlSeconds < ttl)) {
            ttl = key.ttlSeconds;
        }
        if (key.type == 20) {
            groupKey = std::move(key.rkey);
        } else if (key.type == 10) {
            privateKey = std::move(key.rkey);
        } else if (groupKey.empty()) {
            groupKey = key.rkey;
        }
    }
    std::lock_guard lock(impl_->rkeyMutex);
    if (!groupKey.empty()) {
        impl_->groupRKey = std::move(groupKey);
    }
    if (!privateKey.empty()) {
        impl_->privateRKey = std::move(privateKey);
    }
    impl_->rkeyFetched = std::chrono::steady_clock::now();
    impl_->rkeyTtl = std::chrono::seconds{ttl == 0 ? 600 : ttl};
}

bool BotClient::hasFreshRKeys() const {
    std::lock_guard lock(impl_->rkeyMutex);
    if (impl_->groupRKey.empty() && impl_->privateRKey.empty()) {
        return false;
    }
    return std::chrono::steady_clock::now() - impl_->rkeyFetched < impl_->rkeyTtl;
}

std::string BotClient::imageDownloadUrl(std::string_view fileId, bool isGroup) const {
    std::lock_guard lock(impl_->rkeyMutex);
    const std::string& preferred = isGroup ? impl_->groupRKey : impl_->privateRKey;
    const std::string& fallback = isGroup ? impl_->privateRKey : impl_->groupRKey;
    const std::string& rkey = !preferred.empty() ? preferred : fallback;
    return protocol::ntImageDownloadUrl(fileId, rkey, isGroup);
}

void BotClient::resolveImageDownloadUrl(
    bool isGroup,
    protocol::MessageSegment segment,
    std::function<void(std::string url)> callback) {
    if (!segment.url.empty() && segment.url.find("&rkey=") != std::string::npos) {
        if (callback) callback(std::move(segment.url));
        return;
    }
    if (segment.fileId.empty() || !impl_ || !impl_->session || !impl_->session->isOnline()) {
        if (callback) callback({});
        return;
    }
    const std::string selfUid = impl_->session->uid();
    if (!isGroup && selfUid.empty()) {
        logging::console().warn("image", "download url failed: self uid is empty");
        if (callback) callback({});
        return;
    }
    const auto command = protocol::oidbTrpcCommand(
        protocol::richDownloadCommand(protocol::RichMediaKind::Image, isGroup), 200);
    const auto fileSize = segment.fileSize > 0xffffffffull
        ? 0u
        : static_cast<uint32_t>(segment.fileSize);
    auto payload = protocol::buildRichDownloadOidb(
        protocol::RichMediaKind::Image,
        isGroup,
        selfUid,
        segment.fileId,
        segment.fileMd5,
        segment.fileSha1,
        segment.fileName,
        fileSize,
        segment.storeId,
        segment.subType);
    dispatchTypedSso(
        impl_->session,
        command,
        std::move(payload),
        protocol::parseRichDownloadOidb,
        [callback = std::move(callback)](std::expected<protocol::DownloadUrl, std::string> res) {
            if (!callback) {
                return;
            }
            if (!res.has_value()) {
                logging::console().warn("image", "download url failed: " + res.error());
                callback({});
                return;
            }
            if (res->url.empty()) {
                logging::console().warn("image", "download url missing");
                callback({});
                return;
            }
            logging::console().success("image", "download url ready");
            callback(std::move(res->url));
        });
}

void BotClient::ocrImage(
    std::string imageUrl,
    std::function<void(std::expected<protocol::OcrResult, std::string>)> callback) {
    if (imageUrl.empty()) {
        if (callback) callback(std::unexpected(std::string("image URL is empty")));
        return;
    }
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0xe07_0",
        protocol::buildImageOcrOidb(imageUrl),
        protocol::parseImageOcrOidb,
        std::move(callback));
}

void BotClient::setGroupReaction(
    uint64_t groupUin,
    uint64_t sequence,
    std::string code,
    bool isAdd,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        isAdd ? "OidbSvcTrpcTcp.0x9082_1" : "OidbSvcTrpcTcp.0x9082_2",
        protocol::buildGroupReactionOidb(groupUin, sequence, code, isAdd),
        protocol::parseGroupReactionOidb,
        std::move(callback));
}

void BotClient::setPinGroup(
    uint64_t groupUin,
    bool isPin,
    std::function<void(std::expected<void, std::string>)> callback) {
    dispatchTypedSso(
        impl_->session,
        "OidbSvcTrpcTcp.0x5d6_1",
        protocol::buildPinGroupOidb(groupUin, isPin),
        protocol::parsePinOidb,
        std::move(callback));
}

void BotClient::setPinFriend(
    uint64_t userUin,
    bool isPin,
    std::function<void(std::expected<void, std::string>)> callback) {
    auto dispatchWithUid = [this, userUin, isPin, callback](const std::string& uid) mutable {
        if (uid.empty()) {
            if (callback) callback(std::unexpected("Cannot resolve UID for friend " + std::to_string(userUin)));
            return;
        }
        dispatchTypedSso(
            impl_->session,
            "OidbSvcTrpcTcp.0x5d6_18",
            protocol::buildPinFriendOidb(uid, isPin),
            protocol::parsePinOidb,
            std::move(callback));
    };
    if (std::string uid = impl_->contacts.resolveUid(userUin); !uid.empty()) {
        dispatchWithUid(uid);
        return;
    }
    std::weak_ptr<Impl> weakImpl = impl_;
    fetchFriends(false, [weakImpl, userUin, dispatchWithUid = std::move(dispatchWithUid)](auto) mutable {
        if (auto impl = weakImpl.lock()) {
            dispatchWithUid(impl->contacts.resolveUid(userUin));
        }
    });
}

void BotClient::fetchHighwaySession(
    std::function<void(std::expected<protocol::HighwaySessionResult, std::string>)> callback) {
    if (!impl_->session || !impl_->session->isOnline()) {
        if (callback) callback(std::unexpected(std::string("BotSession is not online")));
        return;
    }
    const uint64_t botUin = impl_->session->uin();
    impl_->session->sendHighwaySessionRequest(
        [botUin, callback = std::move(callback)](
            std::expected<codec::SsoResponse, msf::SsoError> resp) mutable {
            if (!callback) return;
            if (!resp.has_value()) {
                callback(std::unexpected(resp.error().message));
                return;
            }
            if (resp->retcode != 0) {
                callback(std::unexpected("HttpConn.0x6ff_501 failed with retcode " + std::to_string(resp->retcode)));
                return;
            }
            callback(protocol::parseHighwaySessionResp(resp->payload, botUin));
        });
}

}  // namespace deepsuki::qqnt::runtime
