#include "deepsuki/qqnt/protocol/group_operations.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"

#include <array>
#include <charconv>
#include <ctime>
#include <limits>

namespace deepsuki::qqnt::protocol {
namespace {

using codec::ProtoReader;
using codec::ProtoWriter;

namespace Wire {
constexpr uint32_t Varint = 0;
constexpr uint32_t Fixed64 = 1;
constexpr uint32_t LengthDelimited = 2;
constexpr uint32_t Fixed32 = 5;
}  // namespace Wire

template <typename Fn>
void parseProtoLoop(std::span<const uint8_t> data, Fn&& handler) {
    ProtoReader reader(data);
    uint32_t field = 0;
    uint32_t wt = Wire::Varint;
    while (!reader.done() && reader.nextField(field, wt)) {
        handler(reader, field, wt);
    }
}

std::expected<OidbEnvelope, std::string> checkSimpleOidb(
    std::span<const uint8_t> oidbPayload,
    std::string_view cmdLabel) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            std::string(cmdLabel) + " failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }
    return oidb;
}

std::expected<void, std::string> checkVoidOidb(
    std::span<const uint8_t> oidbPayload,
    std::string_view cmdLabel) {
    auto res = checkSimpleOidb(oidbPayload, cmdLabel);
    if (!res.has_value()) {
        return std::unexpected(res.error());
    }
    return {};
}

std::vector<uint8_t> build0x8FcSingleMemberOidb(
    uint32_t service,
    uint64_t groupUin,
    std::string_view targetUid,
    uint32_t fieldTag,
    std::string_view utf8Value) {
    ProtoWriter body;
    body.varintField(1, groupUin);
    body.nestedField(
        3,
        [&](ProtoWriter& mi) {
            mi.stringFieldAlways(1, targetUid);
            mi.bytesField(
                fieldTag,
                std::span<const uint8_t>(
                    reinterpret_cast<const uint8_t*>(utf8Value.data()),
                    utf8Value.size()));
        },
        true);
    return encodeOidb(0x8fc, service, body.data());
}

std::vector<uint8_t> bigEndianTsBytes(int32_t ts) {
    if (ts == 0) {
        ts = static_cast<int32_t>(std::time(nullptr));
    }
    const uint32_t u = static_cast<uint32_t>(ts);
    return {
        static_cast<uint8_t>((u >> 24) & 0xFFU),
        static_cast<uint8_t>((u >> 16) & 0xFFU),
        static_cast<uint8_t>((u >> 8) & 0xFFU),
        static_cast<uint8_t>(u & 0xFFU),
    };
}

std::string formatIpv4HostOrderOrBe(uint32_t raw) {
    // SubCmd0x501 IpAddr encodes fixed32 little-endian uint32 where byte 0 is MSB/LSB per QQ convention:
    // The address is stored least-significant byte first.
    return std::to_string(raw & 0xFFU) + "." +
           std::to_string((raw >> 8) & 0xFFU) + "." +
           std::to_string((raw >> 16) & 0xFFU) + "." +
           std::to_string((raw >> 24) & 0xFFU);
}

void writePackedU32(ProtoWriter& writer, uint32_t field, std::span<const uint32_t> vals) {
    if (vals.empty()) {
        return;
    }
    std::vector<uint8_t> packed;
    for (uint32_t v : vals) {
        while (v >= 0x80U) {
            packed.push_back(static_cast<uint8_t>((v & 0x7FU) | 0x80U));
            v >>= 7;
        }
        packed.push_back(static_cast<uint8_t>(v));
    }
    writer.bytesField(field, packed);
}

}  // namespace

std::vector<uint8_t> buildGroupMuteGlobalOidb(uint64_t groupUin, bool isMute) {
    ProtoWriter body;
    body.varintField(1, groupUin);
    body.nestedField(
        2,
        [&](ProtoWriter& info) {
            info.varintField(17, isMute ? std::numeric_limits<uint32_t>::max() : 0U);
        },
        true);
    return encodeOidb(0x89a, 0, body.data());
}

std::expected<void, std::string> parseGroupMuteGlobalOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x89a_0");
}

std::vector<uint8_t> buildGroupMuteMemberOidb(
    uint64_t groupUin,
    std::string_view targetUid,
    uint32_t durationSeconds) {
    ProtoWriter body;
    body.varintField(1, groupUin);
    body.varintField(2, 1);
    body.nestedField(
        3,
        [&](ProtoWriter& mute) {
            mute.stringFieldAlways(1, targetUid);
            mute.varintField(2, durationSeconds);
        },
        true);
    return encodeOidb(0x1253, 1, body.data());
}

std::expected<void, std::string> parseGroupMuteMemberOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x1253_1");
}

std::vector<uint8_t> buildGroupKickMemberOidb(
    uint64_t groupUin,
    std::string_view targetUid,
    bool rejectAddRequest,
    std::string_view reason) {
    ProtoWriter body;
    body.varintField(1, groupUin);
    body.stringFieldAlways(3, targetUid);
    body.boolField(4, rejectAddRequest);
    if (!reason.empty()) {
        body.stringField(5, reason);
    }
    return encodeOidb(0x8a0, 1, body.data());
}

std::expected<void, std::string> parseGroupKickMemberOidb(std::span<const uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        std::string errMsg = oidb->message;
        parseProtoLoop(oidb->body, [&](ProtoReader& r, uint32_t f, uint32_t wt) {
            if (f == 2 && wt == Wire::LengthDelimited) {
                (void)r.readString(errMsg);
            } else {
                (void)r.skipField(wt);
            }
        });
        return std::unexpected(
            "OidbSvcTrpcTcp.0x8a0_1 failed with result " + std::to_string(oidb->result) +
            (errMsg.empty() ? "" : ": " + errMsg));
    }
    return {};
}

std::vector<uint8_t> buildGroupRenameOidb(uint64_t groupUin, std::string_view groupName) {
    ProtoWriter body;
    body.varintField(1, groupUin);
    body.nestedField(
        2,
        [&](ProtoWriter& info) {
            info.stringFieldAlways(3, groupName);
        },
        true);
    return encodeOidb(0x89a, 15, body.data());
}

std::expected<void, std::string> parseGroupRenameOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x89a_15");
}

std::vector<uint8_t> buildGroupMemberCardOidb(
    uint64_t groupUin,
    std::string_view targetUid,
    std::string_view card) {
    return build0x8FcSingleMemberOidb(3, groupUin, targetUid, 8, card);
}

std::expected<void, std::string> parseGroupMemberCardOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x8fc_3");
}

std::vector<uint8_t> buildGroupSpecialTitleOidb(
    uint64_t groupUin,
    std::string_view targetUid,
    std::string_view title) {
    return build0x8FcSingleMemberOidb(2, groupUin, targetUid, 5, title);
}

std::expected<void, std::string> parseGroupSpecialTitleOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x8fc_2");
}

std::vector<uint8_t> buildGroupQuitOidb(uint64_t groupUin) {
    ProtoWriter body;
    body.varintField(1, groupUin);
    return encodeOidb(0x1097, 1, body.data());
}

std::expected<void, std::string> parseGroupQuitOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x1097_1");
}

std::vector<uint8_t> buildGroupTransferOidb(
    uint64_t groupUin,
    uint64_t oldOwnerUin,
    uint64_t newOwnerUin) {
    ProtoWriter body;
    body.varintField(1, groupUin);
    body.varintField(2, oldOwnerUin);
    body.varintField(3, newOwnerUin);
    return encodeOidb(0x89e, 0, body.data());
}

std::expected<void, std::string> parseGroupTransferOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x89e_0");
}

std::vector<uint8_t> buildGroupRemarkOidb(uint64_t groupUin, std::string_view remark) {
    ProtoWriter body;
    body.nestedField(
        1,
        [&](ProtoWriter& info) {
            info.varintField(1, groupUin);
            info.bytesField(
                3,
                std::span<const uint8_t>(
                    reinterpret_cast<const uint8_t*>(remark.data()),
                    remark.size()));
        },
        true);
    return encodeOidb(0xf16, 1, body.data());
}

std::expected<void, std::string> parseGroupRemarkOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0xf16_1");
}

std::vector<uint8_t> buildGroupClockInOidb(
    uint64_t botUin,
    uint64_t groupUin,
    std::string_view clientVersion) {
    ProtoWriter body;
    body.nestedField(
        2,
        [&](ProtoWriter& req) {
            req.stringField(1, std::to_string(botUin));
            req.stringField(2, std::to_string(groupUin));
            req.stringField(3, clientVersion);
        },
        true);
    return encodeOidb(0xeb7, 1, body.data());
}

std::expected<BotGroupClockInResult, std::string> parseGroupClockInOidb(
    std::span<const uint8_t> oidbPayload) {
    auto oidb = checkSimpleOidb(oidbPayload, "OidbSvcTrpcTcp.0xeb7_1");
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }

    std::span<const uint8_t> writeSpan;
    parseProtoLoop(oidb->body, [&](ProtoReader& r, uint32_t f, uint32_t wt) {
        if (f == 2 && wt == Wire::LengthDelimited) {
            (void)r.readBytes(writeSpan);
        } else {
            (void)r.skipField(wt);
        }
    });
    if (writeSpan.empty()) {
        return std::unexpected("Group clock-in result was not returned");
    }

    int32_t retCode = 0;
    std::string retMsg;
    std::span<const uint8_t> doneSpan;
    parseProtoLoop(writeSpan, [&](ProtoReader& wr, uint32_t wf, uint32_t wwt) {
        if (wf == 1 && wwt == Wire::LengthDelimited) {
            std::span<const uint8_t> retSpan;
            if (wr.readBytes(retSpan)) {
                parseProtoLoop(retSpan, [&](ProtoReader& rr, uint32_t rf, uint32_t rwt) {
                    if (rf == 1 && rwt == Wire::Varint) {
                        (void)rr.readI32(retCode);
                    } else if (rf == 2 && rwt == Wire::LengthDelimited) {
                        (void)rr.readString(retMsg);
                    } else {
                        (void)rr.skipField(rwt);
                    }
                });
            }
        } else if (wf == 2 && wwt == Wire::LengthDelimited) {
            (void)wr.readBytes(doneSpan);
        } else {
            (void)wr.skipField(wwt);
        }
    });
    if (retCode != 0) {
        return std::unexpected("Group clock-in failed (" + std::to_string(retCode) + "): " + retMsg);
    }

    BotGroupClockInResult result;
    result.isSuccess = true;
    std::vector<std::string> words;
    parseProtoLoop(doneSpan, [&](ProtoReader& dr, uint32_t df, uint32_t dwt) {
        if (df == 1 && dwt == Wire::LengthDelimited) {
            (void)dr.readString(result.title);
        } else if (df == 2 && dwt == Wire::LengthDelimited) {
            (void)dr.readString(result.keepDayText);
        } else if (df == 3 && dwt == Wire::LengthDelimited) {
            std::string w;
            if (dr.readString(w)) {
                words.push_back(std::move(w));
            }
        } else if (df == 4 && dwt == Wire::LengthDelimited) {
            (void)dr.readString(result.detailUrl);
        } else {
            (void)dr.skipField(dwt);
        }
    });
    if (!words.empty()) {
        result.groupRankText = words[0];
    }
    if (words.size() > 1) {
        int64_t ts = 0;
        const auto& s = words[1];
        auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), ts);
        if (ec == std::errc{} && ptr == s.data() + s.size()) {
            result.clockInTime = ts;
        }
    }
    return result;
}

std::vector<uint8_t> buildNudgeOidb(uint64_t peerUin, uint64_t targetUin, bool isGroup) {
    ProtoWriter body;
    body.varintField(1, targetUin);
    if (isGroup) {
        body.varintField(2, peerUin);
    } else {
        body.varintField(5, peerUin);
    }
    return encodeOidb(0xed3, 1, body.data());
}

std::expected<void, std::string> parseNudgeOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0xed3_1");
}

std::vector<uint8_t> buildGroupReactionOidb(
    uint64_t groupUin,
    uint64_t sequence,
    std::string_view code,
    bool isAdd) {
    ProtoWriter body;
    body.varintField(2, groupUin);
    body.varintField(3, sequence);
    body.stringField(4, code);
    body.varintField(5, code.size() <= 3 ? 1ULL : 2ULL);
    return encodeOidb(0x9082, isAdd ? 1U : 2U, body.data());
}

std::expected<void, std::string> parseGroupReactionOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x9082");
}

std::vector<uint8_t> buildPinGroupOidb(uint64_t groupUin, bool isPin, int32_t timestampSec) {
    const std::vector<uint8_t> tsBytes = isPin ? bigEndianTsBytes(timestampSec) : std::vector<uint8_t>{};
    ProtoWriter body;
    body.varintField(1, 0);
    body.nestedField(
        2,
        [&](ProtoWriter& buf) {
            buf.varintField(2, groupUin);
            buf.nestedField(
                400,
                [&](ProtoWriter& item) {
                    item.varintField(1, 13569);
                    item.messageField(2, tsBytes);
                },
                true);
        },
        true);
    body.varintField(3, 11);
    return encodeOidb(0x5d6, 1, body.data());
}

std::vector<uint8_t> buildPinFriendOidb(
    std::string_view friendUid,
    bool isPin,
    int32_t timestampSec) {
    const std::vector<uint8_t> tsBytes = isPin ? bigEndianTsBytes(timestampSec) : std::vector<uint8_t>{};
    ProtoWriter body;
    body.varintField(1, 0);
    body.nestedField(
        2,
        [&](ProtoWriter& buf) {
            buf.stringField(1, friendUid);
            buf.nestedField(
                400,
                [&](ProtoWriter& item) {
                    item.varintField(1, 13578);
                    item.messageField(2, tsBytes);
                },
                true);
        },
        true);
    body.varintField(3, 1);
    return encodeOidb(0x5d6, 18, body.data());
}

std::expected<void, std::string> parsePinOidb(std::span<const uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x5d6");
}

std::vector<uint8_t> buildHighwaySessionReq(std::span<const uint8_t> a2Ticket) {
    static constexpr std::array<uint32_t, 4> kServiceTypes = {1, 5, 10, 21};
    ProtoWriter req;
    req.nestedField(
        1281,
        [&](ProtoWriter& sub) {
            sub.varintField(1, 0);
            sub.varintField(2, 0);
            sub.varintField(3, 16);
            sub.varintField(4, 0);
            sub.bytesField(5, a2Ticket);
            sub.varintField(6, 3);
            writePackedU32(sub, 7, kServiceTypes);
            sub.varintField(9, 2);
            sub.varintField(10, 9);
            sub.varintField(11, 8);
            sub.stringField(15, "1.0.1");
        },
        true);
    return req.take();
}

std::expected<HighwaySessionResult, std::string> parseHighwaySessionResp(
    std::span<const uint8_t> payload,
    uint64_t botUin) {
    if (payload.empty()) {
        return std::unexpected("Empty HttpConn.0x6ff_501 response");
    }
    HighwaySessionResult out;
    std::span<const uint8_t> subSpan;
    parseProtoLoop(payload, [&](ProtoReader& r, uint32_t f, uint32_t wt) {
        if (f == 1281 && wt == Wire::LengthDelimited) {
            (void)r.readBytes(subSpan);
        } else {
            (void)r.skipField(wt);
        }
    });
    if (subSpan.empty()) {
        return std::unexpected("Missing field 1281 in HttpConn.0x6ff_501 response");
    }

    const std::string uinStr = std::to_string(botUin);
    parseProtoLoop(subSpan, [&](ProtoReader& sr, uint32_t sf, uint32_t swt) {
        if (sf == 1 && swt == Wire::LengthDelimited) {
            (void)sr.readBytesVec(out.sigSession);
        } else if (sf == 2 && swt == Wire::LengthDelimited) {
            (void)sr.readBytesVec(out.sessionKey);
        } else if (sf == 3 && swt == Wire::LengthDelimited) {
            std::span<const uint8_t> srvSpan;
            if (!sr.readBytes(srvSpan)) {
                return;
            }
            uint32_t serviceType = 0;
            std::vector<std::string> urls;
            parseProtoLoop(srvSpan, [&](ProtoReader& vr, uint32_t vf, uint32_t vwt) {
                if (vf == 1 && vwt == Wire::Varint) {
                    (void)vr.readU32(serviceType);
                } else if (vf == 2 && vwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> addrSpan;
                    if (!vr.readBytes(addrSpan)) {
                        return;
                    }
                    uint32_t ip = 0;
                    uint32_t port = 0;
                    parseProtoLoop(addrSpan, [&](ProtoReader& ar, uint32_t af, uint32_t awt) {
                        if (af == 2 && awt == Wire::Fixed32) {
                            (void)ar.readFixed32(ip);
                        } else if (af == 3 && awt == Wire::Varint) {
                            (void)ar.readU32(port);
                        } else {
                            (void)ar.skipField(awt);
                        }
                    });
                    if (ip != 0 && port != 0) {
                        urls.push_back(
                            formatIpv4HostOrderOrBe(ip) + ":" + std::to_string(port) +
                            "/cgi-bin/httpconn?htcmd=0x6FF0087&uin=" + uinStr);
                    }
                } else {
                    (void)vr.skipField(vwt);
                }
            });
            out.serversByServiceType[serviceType] = std::move(urls);
        } else {
            (void)sr.skipField(swt);
        }
    });
    return out;
}

}  // namespace deepsuki::qqnt::protocol
