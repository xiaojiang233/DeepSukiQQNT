#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace deepsuki::qqnt::protocol {

enum class BotGender : uint8_t {
    Unknown = 0,
    Male = 1,
    Female = 2,
};

enum class GroupMemberPermission : uint8_t {
    Member = 0,
    Owner = 1,
    Admin = 2,
};

struct BotFriendCategory {
    int32_t id{0};
    std::string name;
    int32_t memberCount{0};
    int32_t sortId{0};
};

struct BotFriend {
    uint64_t uin{0};
    std::string uid;
    std::string qid;
    std::string nickname;
    std::string remark;
    std::string signature;
    BotGender gender{BotGender::Unknown};
    uint32_t age{0};
    int32_t categoryId{0};
};

struct BotGroup {
    uint64_t groupUin{0};
    std::string groupName;
    std::string remark;
    std::string ownerUid;
    std::string description;
    std::string question;
    std::string announcement;
    uint32_t memberCount{0};
    uint32_t maxMemberCount{0};
    uint64_t createdTime{0};
    uint64_t lastSpeakTime{0};
    uint64_t latestMessageSeq{0};
};

struct BotGroupMember {
    uint64_t groupUin{0};
    uint64_t uin{0};
    std::string uid;
    std::string nickname;
    std::string card;
    uint32_t level{0};
    std::string specialTitle;
    GroupMemberPermission permission{GroupMemberPermission::Member};
    uint64_t joinTime{0};
    uint64_t lastMsgTime{0};
    uint64_t shutUpTimestamp{0};
};

struct BotStranger {
    uint64_t uin{0};
    std::string uid;
    std::string qid;
    std::string nickname;
    std::string remark;
    std::string signature;
    BotGender gender{BotGender::Unknown};
    uint32_t age{0};
    uint32_t level{0};
    std::string country;
    std::string province;
    std::string city;
};

struct BotGroupExtra {
    uint64_t groupUin{0};
    uint64_t latestMessageSeq{0};
    uint64_t lastMessageTime{0};
    uint32_t memberCount{0};
    uint32_t maxMemberCount{0};
    std::string groupName;
    std::string announcement;
    uint64_t ownerUin{0};
    uint64_t createdTime{0};
};

struct BotFriendRequest {
    uint64_t initiatorUin{0};
    std::string initiatorUid;
    uint64_t targetUin{0};
    std::string targetUid;
    std::string message;
    std::string source;
    uint64_t timestamp{0};
    uint32_t state{0};
    bool isFiltered{false};
};

enum class BotGroupNotificationKind : uint8_t {
    Unknown = 0,
    JoinRequest = 1,
    InviteSelf = 2,
    InviteOther = 3,
    AdminSet = 4,
    AdminUnset = 5,
    Kick = 6,
    Quit = 7,
    Transfer = 8,
};

struct BotGroupNotification {
    uint64_t sequence{0};
    BotGroupNotificationKind kind{BotGroupNotificationKind::Unknown};
    uint32_t subType{0};
    uint64_t groupUin{0};
    std::string groupName;
    uint64_t initiatorUin{0};
    std::string initiatorUid;
    uint64_t targetUin{0};
    std::string targetUid;
    uint64_t operatorUin{0};
    std::string operatorUid;
    std::string comment;
    uint32_t state{0};
    bool isFiltered{false};
};

enum class ChatType : uint8_t {
    Private = 0,
    Group = 1,
    Temp = 2,
};

enum class SegmentKind : uint8_t {
    Text = 0,
    Mention,
    Face,
    Reply,
    Image,
    Record,
    Video,
    File,
    MarketFace,
    LightApp,
    Forward,
    Poke,
    Raw,
    Dice,
    Rps,
};

struct MessageSegment {
    SegmentKind kind{SegmentKind::Text};
    std::string text;

    // Mention
    uint64_t targetUin{0};
    std::string targetUid;
    bool mentionAll{false};

    // Face
    uint32_t faceId{0};
    bool isLargeFace{false};
    bool isEmojiFace{false};
    std::string summary;

    // Reply
    uint64_t replySeq{0};
    uint64_t replyClientSeq{0};
    uint64_t replySenderUin{0};
    std::string replySenderUid;
    uint64_t replyTime{0};
    uint64_t replyMsgUid{0};
    std::string replyPreview;

    // Rich Media / MarketFace / LightApp
    std::string fileId;
    std::string fileName;
    std::string fileMd5;
    std::string fileSha1;
    std::string url;
    uint64_t fileSize{0};
    uint32_t width{0};
    uint32_t height{0};
    uint32_t duration{0};
    uint32_t subType{0};
    uint32_t busiType{0};
    uint32_t storeId{0};
    uint32_t packageId{0};
    uint32_t keyId{0};
    std::string key;
    std::string appPayload;
    std::string coverRef;
    std::vector<uint8_t> rawElem;
    std::vector<std::vector<uint8_t>> preparedElems;

    static MessageSegment makeText(std::string value) {
        MessageSegment seg;
        seg.kind = SegmentKind::Text;
        seg.text = std::move(value);
        return seg;
    }

    static MessageSegment makeMention(uint64_t uin, std::string uid = {}, std::string display = {}) {
        MessageSegment seg;
        seg.kind = SegmentKind::Mention;
        seg.targetUin = uin;
        seg.targetUid = std::move(uid);
        seg.text = std::move(display);
        seg.mentionAll = (uin == 0);
        return seg;
    }

    static MessageSegment makeMentionAll(std::string display = "@全体成员") {
        MessageSegment seg;
        seg.kind = SegmentKind::Mention;
        seg.targetUin = 0;
        seg.mentionAll = true;
        seg.text = std::move(display);
        return seg;
    }

    static MessageSegment makeFace(uint32_t id, bool large = false, bool emoji = false, std::string faceSummary = {}) {
        MessageSegment seg;
        seg.kind = SegmentKind::Face;
        seg.faceId = id;
        seg.isLargeFace = large;
        seg.isEmojiFace = emoji;
        seg.summary = std::move(faceSummary);
        return seg;
    }

    static MessageSegment makeReply(
        uint64_t seq,
        uint64_t senderUin,
        std::string senderUid = {},
        uint64_t time = 0,
        uint64_t msgUid = 0,
        std::string preview = {}) {
        MessageSegment seg;
        seg.kind = SegmentKind::Reply;
        seg.replySeq = seq;
        seg.replySenderUin = senderUin;
        seg.replySenderUid = std::move(senderUid);
        seg.replyTime = time;
        seg.replyMsgUid = msgUid;
        seg.replyPreview = std::move(preview);
        return seg;
    }

    static MessageSegment makeLightApp(std::string jsonPayload) {
        MessageSegment seg;
        seg.kind = SegmentKind::LightApp;
        seg.appPayload = std::move(jsonPayload);
        return seg;
    }

    static MessageSegment makeImageRef(
        std::string fileRef,
        std::string urlValue = {},
        std::string md5 = {},
        uint64_t size = 0,
        uint32_t imgWidth = 0,
        uint32_t imgHeight = 0) {
        MessageSegment seg;
        seg.kind = SegmentKind::Image;
        seg.fileId = std::move(fileRef);
        seg.url = std::move(urlValue);
        seg.fileMd5 = std::move(md5);
        seg.fileSize = size;
        seg.width = imgWidth;
        seg.height = imgHeight;
        return seg;
    }
};

struct BotMessage {
    ChatType chatType{ChatType::Group};
    uint64_t peerUin{0};
    std::string peerUid;
    uint64_t senderUin{0};
    std::string senderUid;
    std::string senderName;
    std::string senderCard;
    std::string groupName;
    uint64_t receiverUin{0};
    std::string receiverUid;

    uint64_t sequence{0};
    uint64_t clientSequence{0};
    uint32_t random{0};
    uint64_t timestamp{0};
    uint64_t messageUid{0};
    uint32_t contentType{0};
    uint32_t subType{0};
    bool isOutgoing{false};

    std::vector<MessageSegment> segments;
};

struct SendMessageResult {
    int32_t result{0};
    std::string errorMessage;
    uint64_t sequence{0};
    uint64_t clientSequence{0};
    uint32_t random{0};
    uint64_t timestamp{0};
    uint32_t messageInfoFlag{0};
};

struct FriendRecallNotice {
    uint64_t fromUin{0};
    std::string fromUid;
    uint64_t toUin{0};
    std::string toUid;
    uint64_t sequence{0};
    uint64_t timestamp{0};
    uint32_t random{0};
    uint64_t messageUid{0};
    std::string tip;
};

struct GroupRecallNotice {
    uint64_t groupUin{0};
    uint64_t operatorUin{0};
    std::string operatorUid;
    uint64_t authorUin{0};
    std::string authorUid;
    uint64_t sequence{0};
    uint64_t timestamp{0};
    uint32_t random{0};
    std::string tip;
};

struct GroupNudgeNotice {
    uint64_t groupUin{0};
    uint64_t operatorUin{0};
    std::string operatorUid;
    uint64_t targetUin{0};
    std::string targetUid;
    std::string action;
    std::string suffix;
};

struct FriendNudgeNotice {
    uint64_t operatorUin{0};
    uint64_t targetUin{0};
    std::string action;
    std::string suffix;
};

struct GroupReactionNotice {
    uint64_t groupUin{0};
    uint64_t sequence{0};
    uint64_t operatorUin{0};
    std::string operatorUid;
    std::string code;
    bool isAdd{true};
    uint32_t count{0};
};

struct GroupMemberChangeNotice {
    uint64_t groupUin{0};
    uint64_t memberUin{0};
    std::string memberUid;
    uint64_t operatorUin{0};
    std::string operatorUid;
    bool isIncrease{true};
    uint32_t subType{0};
};

struct GroupMuteNotice {
    uint64_t groupUin{0};
    uint64_t operatorUin{0};
    uint64_t targetUin{0};
    uint32_t duration{0};
};

struct GroupAdminNotice {
    uint64_t groupUin{0};
    uint64_t targetUin{0};
    bool isSet{true};
};

struct FriendRequestNotice {
    uint64_t sourceUin{0};
    std::string sourceUid;
    std::string message;
    std::string source;
};

struct GroupJoinRequestNotice {
    uint64_t groupUin{0};
    uint64_t targetUin{0};
    std::string targetUid;
    uint64_t invitorUin{0};
    std::string invitorUid;
    std::string comment;
};

struct GroupInviteNotice {
    uint64_t groupUin{0};
    uint64_t invitorUin{0};
    std::string invitorUid;
    uint64_t targetUin{0};
    std::string targetUid;
};

using PushEvent = std::variant<
    BotMessage,
    FriendRecallNotice,
    GroupRecallNotice,
    GroupNudgeNotice,
    FriendNudgeNotice,
    GroupReactionNotice,
    GroupMemberChangeNotice,
    GroupMuteNotice,
    GroupAdminNotice,
    FriendRequestNotice,
    GroupJoinRequestNotice,
    GroupInviteNotice>;

}  // namespace deepsuki::qqnt::protocol
