#include "deepsuki/qqnt/protocol/contact_services.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"

#include <array>
#include <limits>
#include <random>
#include <unordered_map>

namespace deepsuki::qqnt::protocol {
namespace {

using codec::ProtoReader;
using codec::ProtoWriter;

using ProtoWireType = uint32_t;
namespace Wire {
constexpr uint32_t Varint = 0;
constexpr uint32_t LengthDelimited = 2;
}  // namespace Wire

constexpr uint32_t kCmdFetchFriends = 0xfd4;
constexpr uint32_t kSvcFetchFriends = 1;

constexpr uint32_t kCmdFetchGroups = 0xfe5;
constexpr uint32_t kSvcFetchGroups = 2;

constexpr uint32_t kCmdFetchGroupMembers = 0xfe7;
constexpr uint32_t kSvcFetchGroupMembers = 3;

constexpr uint32_t kCmdFetchStranger = 0xfe1;
constexpr uint32_t kSvcFetchStranger = 2;

constexpr uint32_t kCmdFetchGroupExtra = 0x88d;
constexpr uint32_t kSvcFetchGroupExtra = 0;

constexpr uint32_t kCmdFetchFriendRequests = 0x5cf;
constexpr uint32_t kSvcFetchFriendRequests = 11;

constexpr uint32_t kCmdFetchGroupNotifications = 0x10c0;
constexpr uint32_t kSvcFetchGroupNotificationsNormal = 1;
constexpr uint32_t kSvcFetchGroupNotificationsFiltered = 2;

constexpr uint32_t kCmdSetGroupNotification = 0x10c8;
constexpr uint32_t kSvcSetGroupNotification = 1;

void appendRawVarint(std::vector<uint8_t>& out, uint64_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<uint8_t>((value & 0x7FU) | 0x80U));
        value >>= 7;
    }
    out.push_back(static_cast<uint8_t>(value));
}

void writePackedU32Field(ProtoWriter& writer, uint32_t fieldNumber, std::span<const uint32_t> values) {
    if (values.empty()) {
        return;
    }
    std::vector<uint8_t> packed;
    packed.reserve(values.size() * 3);
    for (uint32_t value : values) {
        appendRawVarint(packed, value);
    }
    writer.bytesField(fieldNumber, packed);
}

void readPackedOrSingleU32(ProtoReader& reader, ProtoWireType wireType, std::vector<uint32_t>& out) {
    if (wireType == Wire::Varint) {
        uint64_t v = 0;
        if (reader.readVarint(v)) {
            out.push_back(static_cast<uint32_t>(v));
        }
        return;
    }
    if (wireType == Wire::LengthDelimited) {
        std::span<const uint8_t> packed;
        if (!reader.readBytes(packed)) {
            return;
        }
        size_t pos = 0;
        while (pos < packed.size()) {
            uint64_t v = 0;
            unsigned shift = 0;
            while (pos < packed.size()) {
                const uint8_t byte = packed[pos++];
                v |= static_cast<uint64_t>(byte & 0x7FU) << shift;
                if ((byte & 0x80U) == 0) {
                    break;
                }
                shift += 7;
                if (shift >= 64) {
                    return;
                }
            }
            out.push_back(static_cast<uint32_t>(v));
        }
        return;
    }
    (void)reader.skipField(wireType);
}

BotGender toBotGender(uint64_t raw) noexcept {
    if (raw == 1) {
        return BotGender::Male;
    }
    if (raw == 2) {
        return BotGender::Female;
    }
    return BotGender::Unknown;
}

GroupMemberPermission toMemberPermission(uint64_t raw) noexcept {
    switch (raw) {
        case 1:
            return GroupMemberPermission::Owner;
        case 2:
            return GroupMemberPermission::Admin;
        default:
            return GroupMemberPermission::Member;
    }
}

BotGroupNotificationKind toGroupNotificationKind(uint64_t rawType) noexcept {
    switch (rawType) {
        case 1:
            return BotGroupNotificationKind::JoinRequest;
        case 3:
            return BotGroupNotificationKind::AdminSet;
        case 6:
        case 7:
            return BotGroupNotificationKind::Kick;
        case 13:
            return BotGroupNotificationKind::Quit;
        case 16:
            return BotGroupNotificationKind::AdminUnset;
        case 22:
            return BotGroupNotificationKind::InviteOther;
        default:
            return BotGroupNotificationKind::Unknown;
    }
}

template <typename Fn>
void parseProtoLoop(std::span<const uint8_t> data, Fn&& handler) {
    ProtoReader reader(data);
    uint32_t field = 0;
    ProtoWireType wireType = Wire::Varint;
    while (!reader.done() && reader.nextField(field, wireType)) {
        handler(reader, field, wireType);
    }
}

std::string bytesToUtf8(std::span<const uint8_t> bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

void writeFriendBiz(ProtoWriter& parent, int32_t bizType, std::span<const uint32_t> keys) {
    parent.nestedField(
        10001,
        [&](ProtoWriter& biz) {
            biz.varintField(1, static_cast<uint64_t>(bizType));
            biz.nestedField(2, [&](ProtoWriter& busi) {
                writePackedU32Field(busi, 1, keys);
            });
        },
        true);
}

void parseIncPullSubBiz(
    std::span<const uint8_t> data,
    std::unordered_map<int32_t, int32_t>& numData,
    std::unordered_map<int32_t, std::string>& strData) {
    parseProtoLoop(data, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> entry;
            if (!reader.readBytes(entry)) {
                return;
            }
            int32_t k = 0;
            int32_t v = 0;
            parseProtoLoop(entry, [&](ProtoReader& er, uint32_t ef, ProtoWireType ewt) {
                if (ef == 1 && ewt == Wire::Varint) {
                    (void)er.readI32(k);
                } else if (ef == 2 && ewt == Wire::Varint) {
                    (void)er.readI32(v);
                } else {
                    (void)er.skipField(ewt);
                }
            });
            numData[k] = v;
        } else if (field == 2 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> entry;
            if (!reader.readBytes(entry)) {
                return;
            }
            int32_t k = 0;
            std::string v;
            parseProtoLoop(entry, [&](ProtoReader& er, uint32_t ef, ProtoWireType ewt) {
                if (ef == 1 && ewt == Wire::Varint) {
                    (void)er.readI32(k);
                } else if (ef == 2 && ewt == Wire::LengthDelimited) {
                    (void)er.readString(v);
                } else {
                    (void)er.skipField(ewt);
                }
            });
            strData[k] = std::move(v);
        } else {
            (void)reader.skipField(wt);
        }
    });
}

BotFriend parseIncPullFriend(std::span<const uint8_t> data) {
    BotFriend friendInfo;
    parseProtoLoop(data, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::LengthDelimited) {
            (void)reader.readString(friendInfo.uid);
        } else if (field == 2 && wt == Wire::Varint) {
            (void)reader.readI32(friendInfo.categoryId);
        } else if (field == 3 && wt == Wire::Varint) {
            (void)reader.readU64(friendInfo.uin);
        } else if (field == 10001 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> entry;
            if (!reader.readBytes(entry)) {
                return;
            }
            int32_t bizType = 0;
            std::span<const uint8_t> subBizSpan;
            parseProtoLoop(entry, [&](ProtoReader& er, uint32_t ef, ProtoWireType ewt) {
                if (ef == 1 && ewt == Wire::Varint) {
                    (void)er.readI32(bizType);
                } else if (ef == 2 && ewt == Wire::LengthDelimited) {
                    (void)er.readBytes(subBizSpan);
                } else {
                    (void)er.skipField(ewt);
                }
            });
            if (bizType == 1 && !subBizSpan.empty()) {
                std::unordered_map<int32_t, int32_t> nums;
                std::unordered_map<int32_t, std::string> strs;
                parseIncPullSubBiz(subBizSpan, nums, strs);
                if (auto it = strs.find(20002); it != strs.end()) {
                    friendInfo.nickname = it->second;
                }
                if (auto it = strs.find(102); it != strs.end()) {
                    friendInfo.signature = it->second;
                }
                if (auto it = strs.find(103); it != strs.end()) {
                    friendInfo.remark = it->second;
                }
                if (auto it = strs.find(27394); it != strs.end()) {
                    friendInfo.qid = it->second;
                }
                if (auto it = nums.find(20009); it != nums.end()) {
                    friendInfo.gender = toBotGender(static_cast<uint64_t>(it->second));
                }
                if (auto it = nums.find(20037); it != nums.end()) {
                    friendInfo.age = it->second >= 0 ? static_cast<uint32_t>(it->second) : 0;
                }
            }
        } else {
            (void)reader.skipField(wt);
        }
    });
    return friendInfo;
}

BotFriendCategory parseIncPullCategory(std::span<const uint8_t> data) {
    BotFriendCategory cat;
    parseProtoLoop(data, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::Varint) {
            (void)reader.readI32(cat.id);
        } else if (field == 2 && wt == Wire::LengthDelimited) {
            (void)reader.readString(cat.name);
        } else if (field == 3 && wt == Wire::Varint) {
            (void)reader.readI32(cat.memberCount);
        } else if (field == 4 && wt == Wire::Varint) {
            (void)reader.readI32(cat.sortId);
        } else {
            (void)reader.skipField(wt);
        }
    });
    return cat;
}

void writeStrangerKeys(ProtoWriter& req) {
    static constexpr std::array<uint64_t, 19> kStrangerKeys = {
        101, 102, 103, 104, 105, 107,
        20002, 20003, 20004, 20006, 20009, 20011, 20016, 20020, 20021, 20026, 20031, 20037, 27394,
    };
    for (uint64_t key : kStrangerKeys) {
        req.nestedField(
            3,
            [key](ProtoWriter& kw) {
                kw.varintField(1, key);
            },
            true);
    }
}

}  // namespace

std::vector<uint8_t> buildFetchFriendsOidb(
    uint32_t localSeq,
    int64_t time,
    std::span<const uint8_t> cookie) {
    ProtoWriter body;
    body.varintField(2, 300);
    if (time != 0) {
        body.signedVarintField(3, time);
    }
    body.varintField(4, localSeq);
    if (!cookie.empty()) {
        body.bytesField(5, cookie);
    }
    body.varintField(6, 1);
    body.varintField(7, static_cast<uint64_t>(std::numeric_limits<int32_t>::max()));

    static constexpr std::array<uint32_t, 6> kBiz1Keys = {103, 102, 20002, 27394, 20009, 20037};
    static constexpr std::array<uint32_t, 3> kBiz4Keys = {100, 101, 102};
    static constexpr std::array<uint32_t, 5> kExtSnsKeys = {13578, 13579, 13573, 13572, 13568};
    static constexpr std::array<uint32_t, 1> kExtPrivateKeys = {4051};

    writeFriendBiz(body, 1, kBiz1Keys);
    writeFriendBiz(body, 4, kBiz4Keys);
    writePackedU32Field(body, 10002, kExtSnsKeys);
    writePackedU32Field(body, 10003, kExtPrivateKeys);

    return encodeOidb(kCmdFetchFriends, kSvcFetchFriends, body.data());
}

std::expected<FetchFriendsPage, std::string> parseFetchFriendsOidb(std::span<const uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "OidbSvcTrpcTcp.0xfd4_1 failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }

    FetchFriendsPage page;
    parseProtoLoop(oidb->body, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::Varint) {
            (void)reader.readU32(page.seq);
        } else if (field == 2 && wt == Wire::LengthDelimited) {
            (void)reader.readBytesVec(page.nextCookie);
        } else if (field == 3 && wt == Wire::Varint) {
            (void)reader.readBool(page.isEnd);
        } else if (field == 101 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> span;
            if (reader.readBytes(span)) {
                page.friends.push_back(parseIncPullFriend(span));
            }
        } else if (field == 102 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> span;
            if (reader.readBytes(span)) {
                page.categories.push_back(parseIncPullCategory(span));
            }
        } else {
            (void)reader.skipField(wt);
        }
    });
    return page;
}

std::vector<uint8_t> buildFetchGroupsOidb() {
    static constexpr std::array<uint32_t, 32> kConfig1Tags = {
        1,  2,  3,  4,  5,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18,
        19, 20, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 5001, 5002, 5003,
    };
    static constexpr std::array<uint32_t, 8> kConfig2Tags = {1, 2, 3, 4, 5, 6, 7, 8};
    static constexpr std::array<uint32_t, 2> kConfig3Tags = {5, 6};

    ProtoWriter body;
    body.nestedField(
        1,
        [&](ProtoWriter& config) {
            config.nestedField(
                1,
                [](ProtoWriter& c1) {
                    for (uint32_t tag : kConfig1Tags) {
                        c1.boolField(tag, true);
                    }
                },
                true);
            config.nestedField(
                2,
                [](ProtoWriter& c2) {
                    for (uint32_t tag : kConfig2Tags) {
                        c2.boolField(tag, true);
                    }
                },
                true);
            config.nestedField(
                3,
                [](ProtoWriter& c3) {
                    for (uint32_t tag : kConfig3Tags) {
                        c3.boolField(tag, true);
                    }
                },
                true);
        },
        true);

    return encodeOidb(kCmdFetchGroups, kSvcFetchGroups, body.data());
}

std::expected<std::vector<BotGroup>, std::string> parseFetchGroupsOidb(std::span<const uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "OidbSvcTrpcTcp.0xfe5_2 failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }

    std::vector<BotGroup> groups;
    parseProtoLoop(oidb->body, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 2 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> groupSpan;
            if (!reader.readBytes(groupSpan)) {
                return;
            }
            BotGroup group;
            parseProtoLoop(groupSpan, [&](ProtoReader& gr, uint32_t gf, ProtoWireType gwt) {
                if (gf == 3 && gwt == Wire::Varint) {
                    (void)gr.readU64(group.groupUin);
                } else if (gf == 4 && gwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> infoSpan;
                    if (!gr.readBytes(infoSpan)) {
                        return;
                    }
                    parseProtoLoop(infoSpan, [&](ProtoReader& ir, uint32_t infField, ProtoWireType iwt) {
                        if (infField == 1 && iwt == Wire::LengthDelimited) {
                            std::span<const uint8_t> ownerSpan;
                            if (!ir.readBytes(ownerSpan)) {
                                return;
                            }
                            parseProtoLoop(ownerSpan, [&](ProtoReader& ordr, uint32_t of, ProtoWireType owt) {
                                if (of == 2 && owt == Wire::LengthDelimited) {
                                    (void)ordr.readString(group.ownerUid);
                                } else {
                                    (void)ordr.skipField(owt);
                                }
                            });
                        } else if (infField == 2 && iwt == Wire::Varint) {
                            (void)ir.readU64(group.createdTime);
                        } else if (infField == 3 && iwt == Wire::Varint) {
                            (void)ir.readU32(group.maxMemberCount);
                        } else if (infField == 4 && iwt == Wire::Varint) {
                            (void)ir.readU32(group.memberCount);
                        } else if (infField == 5 && iwt == Wire::LengthDelimited) {
                            (void)ir.readString(group.groupName);
                        } else if (infField == 18 && iwt == Wire::LengthDelimited) {
                            (void)ir.readString(group.description);
                        } else if (infField == 19 && iwt == Wire::LengthDelimited) {
                            (void)ir.readString(group.question);
                        } else if (infField == 30 && iwt == Wire::LengthDelimited) {
                            (void)ir.readString(group.announcement);
                        } else {
                            (void)ir.skipField(iwt);
                        }
                    });
                } else if (gf == 5 && gwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> customSpan;
                    if (!gr.readBytes(customSpan)) {
                        return;
                    }
                    parseProtoLoop(customSpan, [&](ProtoReader& cr, uint32_t cf, ProtoWireType cwt) {
                        if (cf == 1 && cwt == Wire::Varint) {
                            (void)cr.readU64(group.lastSpeakTime);
                        } else if (cf == 3 && cwt == Wire::LengthDelimited) {
                            (void)cr.readString(group.remark);
                        } else if (cf == 5 && cwt == Wire::Varint) {
                            (void)cr.readU64(group.latestMessageSeq);
                        } else {
                            (void)cr.skipField(cwt);
                        }
                    });
                } else {
                    (void)gr.skipField(gwt);
                }
            });
            groups.push_back(std::move(group));
        } else {
            (void)reader.skipField(wt);
        }
    });
    return groups;
}

std::vector<uint8_t> buildFetchGroupMembersOidb(uint64_t groupUin, std::span<const uint8_t> cookie) {
    static constexpr std::array<uint32_t, 19> kMemberBodyTags = {
        10, 11, 12, 13, 16, 17, 18, 20, 21, 100, 101, 102, 103, 104, 105, 106, 107, 200, 201,
    };

    ProtoWriter body;
    body.varintField(1, groupUin);
    body.varintField(2, 5);
    body.varintField(3, 2);
    body.nestedField(
        4,
        [](ProtoWriter& bw) {
            for (uint32_t tag : kMemberBodyTags) {
                bw.boolField(tag, true);
            }
        },
        true);
    if (!cookie.empty()) {
        body.bytesField(15, cookie);
    }

    return encodeOidb(kCmdFetchGroupMembers, kSvcFetchGroupMembers, body.data());
}

std::expected<FetchGroupMembersPage, std::string> parseFetchGroupMembersOidb(
    std::span<const uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "OidbSvcTrpcTcp.0xfe7_3 failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }

    FetchGroupMembersPage page;
    parseProtoLoop(oidb->body, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::Varint) {
            (void)reader.readU64(page.groupUin);
        } else if (field == 2 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> mSpan;
            if (!reader.readBytes(mSpan)) {
                return;
            }
            BotGroupMember member;
            member.groupUin = page.groupUin;
            parseProtoLoop(mSpan, [&](ProtoReader& mr, uint32_t mf, ProtoWireType mwt) {
                if (mf == 1 && mwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> idSpan;
                    if (!mr.readBytes(idSpan)) {
                        return;
                    }
                    parseProtoLoop(idSpan, [&](ProtoReader& ir, uint32_t idf, ProtoWireType iwt) {
                        if (idf == 2 && iwt == Wire::LengthDelimited) {
                            (void)ir.readString(member.uid);
                        } else if (idf == 4 && iwt == Wire::Varint) {
                            (void)ir.readU64(member.uin);
                        } else {
                            (void)ir.skipField(iwt);
                        }
                    });
                } else if (mf == 10 && mwt == Wire::LengthDelimited) {
                    (void)mr.readString(member.nickname);
                } else if (mf == 11 && mwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> cardSpan;
                    if (!mr.readBytes(cardSpan)) {
                        return;
                    }
                    parseProtoLoop(cardSpan, [&](ProtoReader& cr, uint32_t cf, ProtoWireType cwt) {
                        if (cf == 2 && cwt == Wire::LengthDelimited) {
                            (void)cr.readString(member.card);
                        } else {
                            (void)cr.skipField(cwt);
                        }
                    });
                } else if (mf == 12 && mwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> lvlSpan;
                    if (!mr.readBytes(lvlSpan)) {
                        return;
                    }
                    parseProtoLoop(lvlSpan, [&](ProtoReader& lr, uint32_t lf, ProtoWireType lwt) {
                        if (lf == 2 && lwt == Wire::Varint) {
                            (void)lr.readU32(member.level);
                        } else {
                            (void)lr.skipField(lwt);
                        }
                    });
                } else if (mf == 17 && mwt == Wire::LengthDelimited) {
                    (void)mr.readString(member.specialTitle);
                } else if (mf == 100 && mwt == Wire::Varint) {
                    (void)mr.readU64(member.joinTime);
                } else if (mf == 101 && mwt == Wire::Varint) {
                    (void)mr.readU64(member.lastMsgTime);
                } else if (mf == 102 && mwt == Wire::Varint) {
                    (void)mr.readU64(member.shutUpTimestamp);
                } else if (mf == 107 && mwt == Wire::Varint) {
                    uint64_t perm = 0;
                    if (mr.readVarint(perm)) {
                        member.permission = toMemberPermission(perm);
                    }
                } else {
                    (void)mr.skipField(mwt);
                }
            });
            page.members.push_back(std::move(member));
        } else if (field == 3 && wt == Wire::Varint) {
            (void)reader.readU32(page.memberCount);
        } else if (field == 15 && wt == Wire::LengthDelimited) {
            (void)reader.readBytesVec(page.nextCookie);
        } else {
            (void)reader.skipField(wt);
        }
    });

    for (auto& m : page.members) {
        if (m.groupUin == 0) {
            m.groupUin = page.groupUin;
        }
    }
    return page;
}

std::vector<uint8_t> buildFetchStrangerByUinOidb(uint64_t uin) {
    ProtoWriter body;
    body.varintField(1, uin);
    writeStrangerKeys(body);
    return encodeOidb(kCmdFetchStranger, kSvcFetchStranger, body.data(), 1);
}

std::vector<uint8_t> buildFetchStrangerByUidOidb(std::string_view uid) {
    ProtoWriter body;
    body.stringField(1, uid);
    writeStrangerKeys(body);
    return encodeOidb(kCmdFetchStranger, kSvcFetchStranger, body.data(), 0);
}

std::expected<BotStranger, std::string> parseFetchStrangerOidb(std::span<const uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "OidbSvcTrpcTcp.0xfe1_2 failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }

    BotStranger stranger;
    std::unordered_map<uint64_t, uint64_t> nums;
    std::unordered_map<uint64_t, std::vector<uint8_t>> bytes;

    parseProtoLoop(oidb->body, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> bodySpan;
            if (!reader.readBytes(bodySpan)) {
                return;
            }
            parseProtoLoop(bodySpan, [&](ProtoReader& br, uint32_t bf, ProtoWireType bwt) {
                if (bf == 2 && bwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> propsSpan;
                    if (!br.readBytes(propsSpan)) {
                        return;
                    }
                    parseProtoLoop(propsSpan, [&](ProtoReader& pr, uint32_t pf, ProtoWireType pwt) {
                        if (pf == 1 && pwt == Wire::LengthDelimited) {
                            std::span<const uint8_t> entry;
                            if (!pr.readBytes(entry)) {
                                return;
                            }
                            uint64_t k = 0;
                            uint64_t v = 0;
                            parseProtoLoop(entry, [&](ProtoReader& er, uint32_t ef, ProtoWireType ewt) {
                                if (ef == 1 && ewt == Wire::Varint) {
                                    (void)er.readVarint(k);
                                } else if (ef == 2 && ewt == Wire::Varint) {
                                    (void)er.readVarint(v);
                                } else {
                                    (void)er.skipField(ewt);
                                }
                            });
                            nums[k] = v;
                        } else if (pf == 2 && pwt == Wire::LengthDelimited) {
                            std::span<const uint8_t> entry;
                            if (!pr.readBytes(entry)) {
                                return;
                            }
                            uint64_t k = 0;
                            std::vector<uint8_t> v;
                            parseProtoLoop(entry, [&](ProtoReader& er, uint32_t ef, ProtoWireType ewt) {
                                if (ef == 1 && ewt == Wire::Varint) {
                                    (void)er.readVarint(k);
                                } else if (ef == 2 && ewt == Wire::LengthDelimited) {
                                    (void)er.readBytesVec(v);
                                } else {
                                    (void)er.skipField(ewt);
                                }
                            });
                            bytes[k] = std::move(v);
                        } else {
                            (void)pr.skipField(pwt);
                        }
                    });
                } else if (bf == 3 && bwt == Wire::Varint) {
                    (void)br.readU64(stranger.uin);
                } else {
                    (void)br.skipField(bwt);
                }
            });
        } else {
            (void)reader.skipField(wt);
        }
    });

    auto nickIt = bytes.find(20002);
    if (nickIt == bytes.end()) {
        return std::unexpected("Stranger nickname missing in 0xfe1_2 response");
    }
    stranger.nickname = bytesToUtf8(nickIt->second);
    if (auto it = bytes.find(102); it != bytes.end()) {
        stranger.signature = bytesToUtf8(it->second);
    }
    if (auto it = bytes.find(103); it != bytes.end()) {
        stranger.remark = bytesToUtf8(it->second);
    }
    if (auto it = bytes.find(27394); it != bytes.end()) {
        stranger.qid = bytesToUtf8(it->second);
    }
    if (auto it = bytes.find(20003); it != bytes.end()) {
        stranger.country = bytesToUtf8(it->second);
    }
    if (auto it = bytes.find(20020); it != bytes.end()) {
        stranger.province = bytesToUtf8(it->second);
    }
    if (auto it = bytes.find(20004); it != bytes.end()) {
        stranger.city = bytesToUtf8(it->second);
    }
    if (auto it = nums.find(105); it != nums.end()) {
        stranger.level = static_cast<uint32_t>(it->second);
    }
    if (auto it = nums.find(20009); it != nums.end()) {
        stranger.gender = toBotGender(it->second);
    }
    if (auto it = nums.find(20037); it != nums.end()) {
        stranger.age = static_cast<uint32_t>(it->second);
    }
    return stranger;
}

std::vector<uint8_t> buildFetchGroupExtraOidb(uint64_t groupUin, uint64_t random) {
    if (random == 0) {
        std::random_device rd;
        std::mt19937_64 gen(rd());
        random = gen();
    }

    ProtoWriter body;
    body.varintField(1, random);
    body.nestedField(
        2,
        [groupUin](ProtoWriter& cfg) {
            cfg.varintField(1, groupUin);
            cfg.nestedField(
                2,
                [](ProtoWriter& flags) {
                    flags.boolField(22, true);
                },
                true);
        },
        true);

    return encodeOidb(kCmdFetchGroupExtra, kSvcFetchGroupExtra, body.data());
}

std::expected<BotGroupExtra, std::string> parseFetchGroupExtraOidb(std::span<const uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "OidbSvcTrpcTcp.0x88d_0 failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }

    BotGroupExtra extra;
    parseProtoLoop(oidb->body, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> infoSpan;
            if (!reader.readBytes(infoSpan)) {
                return;
            }
            parseProtoLoop(infoSpan, [&](ProtoReader& ir, uint32_t infField, ProtoWireType iwt) {
                if (infField == 1 && iwt == Wire::Varint) {
                    (void)ir.readU64(extra.groupUin);
                } else if (infField == 3 && iwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> resSpan;
                    if (!ir.readBytes(resSpan)) {
                        return;
                    }
                    parseProtoLoop(resSpan, [&](ProtoReader& rr, uint32_t rf, ProtoWireType rwt) {
                        if (rf == 22 && rwt == Wire::Varint) {
                            (void)rr.readU64(extra.latestMessageSeq);
                        } else {
                            (void)rr.skipField(rwt);
                        }
                    });
                } else {
                    (void)ir.skipField(iwt);
                }
            });
        } else {
            (void)reader.skipField(wt);
        }
    });
    return extra;
}

std::vector<uint8_t> buildFetchFriendRequestsOidb(std::string_view selfUid, uint32_t requestCount) {
    ProtoWriter body;
    body.varintField(1, 1);
    body.varintField(3, 6);
    body.stringField(4, selfUid);
    body.varintField(6, requestCount);
    body.varintField(8, 2);
    body.varintField(12, 1);
    body.varintField(22, 1);

    return encodeOidb(kCmdFetchFriendRequests, kSvcFetchFriendRequests, body.data());
}

std::expected<std::vector<BotFriendRequest>, std::string> parseFetchFriendRequestsOidb(
    std::span<const uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "OidbSvcTrpcTcp.0x5cf_11 failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }

    std::vector<BotFriendRequest> requests;
    bool hasSuccessRead = false;
    parseProtoLoop(oidb->body, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 3 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> successSpan;
            if (!reader.readBytes(successSpan)) {
                return;
            }
            hasSuccessRead = true;
            parseProtoLoop(successSpan, [&](ProtoReader& sr, uint32_t sf, ProtoWireType swt) {
                if (sf == 7 && swt == Wire::LengthDelimited) {
                    std::span<const uint8_t> itemSpan;
                    if (!sr.readBytes(itemSpan)) {
                        return;
                    }
                    std::string selfUid;
                    std::string friendUid;
                    bool isInitiator = false;
                    BotFriendRequest req;
                    parseProtoLoop(itemSpan, [&](ProtoReader& ir, uint32_t infField, ProtoWireType iwt) {
                        if (infField == 1 && iwt == Wire::LengthDelimited) {
                            (void)ir.readString(selfUid);
                        } else if (infField == 2 && iwt == Wire::LengthDelimited) {
                            (void)ir.readString(friendUid);
                        } else if (infField == 3 && iwt == Wire::Varint) {
                            (void)ir.readU32(req.state);
                        } else if (infField == 4 && iwt == Wire::Varint) {
                            (void)ir.readU64(req.timestamp);
                        } else if (infField == 5 && iwt == Wire::LengthDelimited) {
                            (void)ir.readString(req.message);
                        } else if (infField == 6 && iwt == Wire::LengthDelimited) {
                            (void)ir.readString(req.source);
                        } else if (infField == 20 && iwt == Wire::Varint) {
                            (void)ir.readBool(isInitiator);
                        } else {
                            (void)ir.skipField(iwt);
                        }
                    });
                    if (isInitiator) {
                        req.initiatorUid = std::move(selfUid);
                        req.targetUid = std::move(friendUid);
                    } else {
                        req.initiatorUid = std::move(friendUid);
                        req.targetUid = std::move(selfUid);
                    }
                    requests.push_back(std::move(req));
                } else {
                    (void)sr.skipField(swt);
                }
            });
        } else {
            (void)reader.skipField(wt);
        }
    });

    if (!hasSuccessRead && requests.empty()) {
        return std::unexpected("Friend request list was not returned in 0x5cf_11");
    }
    return requests;
}

std::vector<uint8_t> buildFetchGroupNotificationsOidb(
    uint64_t count,
    uint64_t startSequence,
    bool filtered) {
    ProtoWriter body;
    body.varintField(1, count);
    if (startSequence != 0) {
        body.varintField(2, startSequence);
    }
    return encodeOidb(
        kCmdFetchGroupNotifications,
        filtered ? kSvcFetchGroupNotificationsFiltered : kSvcFetchGroupNotificationsNormal,
        body.data());
}

std::expected<std::vector<BotGroupNotification>, std::string> parseFetchGroupNotificationsOidb(
    std::span<const uint8_t> oidbPayload,
    bool filtered) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "OidbSvcTrpcTcp.0x10c0 failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }

    std::vector<BotGroupNotification> list;
    parseProtoLoop(oidb->body, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> itemSpan;
            if (!reader.readBytes(itemSpan)) {
                return;
            }
            BotGroupNotification notif;
            notif.isFiltered = filtered;
            uint64_t rawType = 0;
            parseProtoLoop(itemSpan, [&](ProtoReader& nr, uint32_t nf, ProtoWireType nwt) {
                if (nf == 1 && nwt == Wire::Varint) {
                    (void)nr.readU64(notif.sequence);
                } else if (nf == 2 && nwt == Wire::Varint) {
                    (void)nr.readVarint(rawType);
                } else if (nf == 3 && nwt == Wire::Varint) {
                    (void)nr.readU32(notif.state);
                } else if (nf == 4 && nwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> grp;
                    if (nr.readBytes(grp)) {
                        parseProtoLoop(grp, [&](ProtoReader& gr, uint32_t gf, ProtoWireType gwt) {
                            if (gf == 1 && gwt == Wire::Varint) {
                                (void)gr.readU64(notif.groupUin);
                            } else {
                                (void)gr.skipField(gwt);
                            }
                        });
                    }
                } else if ((nf == 5 || nf == 6 || nf == 7) && nwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> user;
                    if (nr.readBytes(user)) {
                        std::string uid;
                        parseProtoLoop(user, [&](ProtoReader& ur, uint32_t uf, ProtoWireType uwt) {
                            if (uf == 1 && uwt == Wire::LengthDelimited) {
                                (void)ur.readString(uid);
                            } else {
                                (void)ur.skipField(uwt);
                            }
                        });
                        if (nf == 5) {
                            notif.targetUid = std::move(uid);
                        } else if (nf == 6) {
                            notif.initiatorUid = std::move(uid);
                        } else {
                            notif.operatorUid = std::move(uid);
                        }
                    }
                } else if (nf == 10 && nwt == Wire::LengthDelimited) {
                    (void)nr.readString(notif.comment);
                } else {
                    (void)nr.skipField(nwt);
                }
            });
            notif.subType = static_cast<uint32_t>(rawType);
            notif.kind = toGroupNotificationKind(rawType);
            list.push_back(std::move(notif));
        } else {
            (void)reader.skipField(wt);
        }
    });
    return list;
}

std::vector<uint8_t> buildSetGroupNotificationOidb(
    uint64_t sequence,
    uint64_t subType,
    uint64_t groupUin,
    GroupNotificationOperate operate,
    std::string_view message) {
    ProtoWriter body;
    body.varintField(1, static_cast<uint64_t>(operate));
    body.nestedField(
        2,
        [&](ProtoWriter& sub) {
            sub.varintField(1, sequence);
            sub.varintField(2, subType);
            sub.varintField(3, groupUin);
            sub.stringFieldAlways(4, message);
        },
        true);

    return encodeOidb(kCmdSetGroupNotification, kSvcSetGroupNotification, body.data());
}

std::expected<void, std::string> parseSetGroupNotificationOidb(std::span<const uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "OidbSvcTrpcTcp.0x10c8_1 failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }
    return {};
}

}  // namespace deepsuki::qqnt::protocol
