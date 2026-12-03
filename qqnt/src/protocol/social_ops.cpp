#include "deepsuki/qqnt/protocol/social_ops.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"

namespace deepsuki::qqnt::protocol {
namespace {

using codec::ProtoReader;
using codec::ProtoWriter;

template <typename Fn>
void eachField(std::span<const std::uint8_t> data, Fn&& fn) {
    ProtoReader reader(data);
    std::uint32_t field = 0;
    std::uint32_t wt = 0;
    while (!reader.done() && reader.nextField(field, wt)) {
        fn(reader, field, wt);
    }
}

std::expected<void, std::string> checkVoidOidb(
    std::span<const std::uint8_t> oidbPayload,
    std::string_view label) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            std::string(label) + " failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }
    return {};
}

}  // namespace

std::vector<std::uint8_t> buildSetGroupAdminOidb(
    std::uint64_t groupUin,
    std::string_view targetUid,
    bool isAdmin) {
    ProtoWriter body;
    body.varintField(1, groupUin);
    body.stringField(2, targetUid);
    body.boolField(3, isAdmin);
    return encodeOidb(0x1096, 1, body.data());
}

std::expected<void, std::string> parseSetGroupAdminOidb(std::span<const std::uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x1096_1");
}

std::vector<std::uint8_t> buildDeleteFriendOidb(std::string_view targetUid, bool block) {
    ProtoWriter body;
    body.nestedField(
        1,
        [&](ProtoWriter& outer) {
            outer.stringField(1, targetUid);
            outer.nestedField(
                2,
                [](ProtoWriter& source) {
                    source.varintField(1, 130);
                    source.varintField(2, 109);
                    source.nestedField(
                        3,
                        [](ProtoWriter& detail) {
                            detail.varintField(1, 8);
                            detail.varintField(2, 8);
                            detail.varintField(3, 50);
                        },
                        true);
                },
                true);
            outer.boolField(3, block);
            outer.boolField(4, true);
        },
        true);
    return encodeOidb(0x126b, 0, body.data());
}

std::expected<void, std::string> parseDeleteFriendOidb(std::span<const std::uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x126b_0");
}

std::vector<std::uint8_t> buildSetFriendRequestOidb(std::string_view targetUid, bool accept) {
    ProtoWriter body;
    body.varintField(1, accept ? 3U : 5U);
    body.stringField(2, targetUid);
    return encodeOidb(0xb5d, 44, body.data());
}

std::expected<void, std::string> parseSetFriendRequestOidb(std::span<const std::uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0xb5d_44");
}

std::vector<std::uint8_t> buildFriendLikeOidb(std::string_view targetUid, std::uint32_t count) {
    ProtoWriter body;
    body.stringField(11, targetUid);
    body.varintField(12, 71);
    body.varintField(13, count == 0 ? 1U : count);
    return encodeOidb(0x7e5, 104, body.data());
}

std::expected<void, std::string> parseFriendLikeOidb(std::span<const std::uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0x7e5_104");
}

std::expected<std::vector<std::uint8_t>, std::string> buildRecallNudgeOidb(const RecallNudgeRequest& request) {
    if (request.sequence == 0 || request.messageUid == 0) {
        return std::unexpected(
            std::string("poke recall needs the original message sequence and message uid"));
    }
    ProtoWriter body;
    if (request.group) {
        body.nestedField(
            2,
            [&](ProtoWriter& group) {
                group.varintField(1, request.peerUin);
                group.varintField(2, 5);
                group.varintField(3, request.sequence);
                group.varintField(4, request.time);
                group.varintField(5, request.messageUid);
                group.varintField(6, request.messageUid);
            },
            true);
    } else {
        body.nestedField(
            1,
            [&](ProtoWriter& c2c) {
                c2c.varintField(1, request.peerUin);
                c2c.varintField(2, 5);
                c2c.varintField(3, request.sequence);
                c2c.varintField(4, request.time);
                c2c.varintField(5, request.messageUid);
            },
            true);
    }
    body.nestedField(
        3,
        [&](ProtoWriter& tips) {
            tips.varintField(1, 1061);
            tips.varintField(2, request.tipsSeqId);
        },
        true);
    return encodeOidb(0xf51, 1, body.data());
}

std::expected<void, std::string> parseRecallNudgeOidb(std::span<const std::uint8_t> oidbPayload) {
    return checkVoidOidb(oidbPayload, "OidbSvcTrpcTcp.0xf51_1");
}

std::vector<std::uint8_t> buildImageOcrOidb(std::string_view imageUrl) {
    ProtoWriter body;
    body.varintField(1, 1);
    body.varintField(2, 0);
    body.varintField(3, 1);
    body.nestedField(
        10,
        [&](ProtoWriter& ocr) {
            ocr.stringField(1, imageUrl);
            ocr.boolField(15, false);
        },
        true);
    return encodeOidb(0xe07, 0, body.data());
}

std::expected<OcrResult, std::string> parseImageOcrOidb(std::span<const std::uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected("OidbSvcTrpcTcp.0xe07_0 failed with result " + std::to_string(oidb->result));
    }
    OcrResult out;
    std::int32_t retCode = 0;
    std::string wording;
    eachField(oidb->body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 1 && wt == 0) {
            std::uint32_t value = 0;
            if (reader.readU32(value)) {
                retCode = static_cast<std::int32_t>(value);
            }
        } else if (field == 3 && wt == 2) {
            (void)reader.readString(wording);
        } else if (field == 10 && wt == 2) {
            std::span<const std::uint8_t> rsp;
            if (!reader.readBytes(rsp)) {
                return;
            }
            eachField(rsp, [&](ProtoReader& rr, std::uint32_t rf, std::uint32_t rwt) {
                if (rf == 2 && rwt == 2) {
                    (void)rr.readString(out.language);
                    return;
                }
                if (rf != 1 || rwt != 2) {
                    (void)rr.skipField(rwt);
                    return;
                }
                std::span<const std::uint8_t> detection;
                if (!rr.readBytes(detection)) {
                    return;
                }
                OcrText text;
                eachField(detection, [&](ProtoReader& tr, std::uint32_t tf, std::uint32_t twt) {
                    if (tf == 1 && twt == 2) {
                        (void)tr.readString(text.text);
                    } else if (tf == 2 && twt == 0) {
                        std::uint32_t confidence = 0;
                        if (tr.readU32(confidence)) {
                            text.confidence = static_cast<std::int32_t>(confidence);
                        }
                    } else if (tf == 3 && twt == 2) {
                        std::span<const std::uint8_t> polygon;
                        if (!tr.readBytes(polygon)) {
                            return;
                        }
                        eachField(polygon, [&](ProtoReader& pr, std::uint32_t pf, std::uint32_t pwt) {
                            if (pf != 1 || pwt != 2) {
                                (void)pr.skipField(pwt);
                                return;
                            }
                            std::span<const std::uint8_t> point;
                            if (!pr.readBytes(point)) {
                                return;
                            }
                            OcrPoint xy;
                            eachField(point, [&](ProtoReader& cr, std::uint32_t cf, std::uint32_t cwt) {
                                std::uint32_t value = 0;
                                if (cwt == 0 && cr.readU32(value)) {
                                    if (cf == 1) {
                                        xy.x = static_cast<std::int32_t>(value);
                                    } else if (cf == 2) {
                                        xy.y = static_cast<std::int32_t>(value);
                                    }
                                } else {
                                    (void)cr.skipField(cwt);
                                }
                            });
                            text.points.push_back(xy);
                        });
                    } else {
                        (void)tr.skipField(twt);
                    }
                });
                out.texts.push_back(std::move(text));
            });
        } else {
            (void)reader.skipField(wt);
        }
    });
    if (!wording.empty()) {
        return std::unexpected(wording);
    }
    if (retCode != 0) {
        return std::unexpected("image OCR rejected with code " + std::to_string(retCode));
    }
    return out;
}

}  // namespace deepsuki::qqnt::protocol
