#include "deepsuki/qqnt/protocol/message_codec.hpp"
#include "deepsuki/qqnt/protocol/rich_media.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/codec/sso.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"

#include <ctime>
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

constexpr uint32_t kCmdEssence = 0xeac;

template <typename Fn>
void parseProtoLoop(std::span<const uint8_t> data, Fn&& handler) {
    ProtoReader reader(data);
    uint32_t field = 0;
    ProtoWireType wireType = Wire::Varint;
    while (!reader.done() && reader.nextField(field, wireType)) {
        handler(reader, field, wireType);
    }
}

void appendRawVarint(std::vector<uint8_t>& out, uint64_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<uint8_t>((value & 0x7FU) | 0x80U));
        value >>= 7;
    }
    out.push_back(static_cast<uint8_t>(value));
}

void readPackedOrSingleU64(ProtoReader& reader, ProtoWireType wt, std::vector<uint64_t>& out) {
    if (wt == Wire::Varint) {
        uint64_t v = 0;
        if (reader.readVarint(v)) {
            out.push_back(v);
        }
        return;
    }
    if (wt == Wire::LengthDelimited) {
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
            out.push_back(v);
        }
        return;
    }
    (void)reader.skipField(wt);
}

std::string bytesToHexLower(std::span<const uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes) {
        out.push_back(kHex[(b >> 4) & 0x0FU]);
        out.push_back(kHex[b & 0x0FU]);
    }
    return out;
}

std::string bytesToUtf8(std::span<const uint8_t> bytes) {
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::string toAbsolutePicUrl(const std::string& pathOrUrl, const std::string& domain = {}) {
    if (pathOrUrl.empty()) {
        return {};
    }
    if (pathOrUrl.rfind("http://", 0) == 0 || pathOrUrl.rfind("https://", 0) == 0) {
        return pathOrUrl;
    }
    if (!domain.empty()) {
        return "https://" + domain + pathOrUrl;
    }
    if (pathOrUrl.front() == '/') {
        return "https://gchat.qpic.cn" + pathOrUrl;
    }
    return pathOrUrl;
}

uint32_t readBigEndianU32(std::span<const uint8_t> data, size_t offset) noexcept {
    return (static_cast<uint32_t>(data[offset]) << 24) |
           (static_cast<uint32_t>(data[offset + 1]) << 16) |
           (static_cast<uint32_t>(data[offset + 2]) << 8) |
           static_cast<uint32_t>(data[offset + 3]);
}

uint16_t readBigEndianU16(std::span<const uint8_t> data, size_t offset) noexcept {
    return static_cast<uint16_t>((static_cast<uint16_t>(data[offset]) << 8) | data[offset + 1]);
}

struct ParsedTextResvAttr {
    uint32_t atType{0};
    uint64_t atMemberUin{0};
    std::string atMemberUid;
};

ParsedTextResvAttr parseTextResvAttr(std::span<const uint8_t> data) {
    ParsedTextResvAttr attr;
    parseProtoLoop(data, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 3 && wt == Wire::Varint) {
            (void)reader.readU32(attr.atType);
        } else if (field == 4 && wt == Wire::Varint) {
            (void)reader.readU64(attr.atMemberUin);
        } else if (field == 9 && wt == Wire::LengthDelimited) {
            (void)reader.readString(attr.atMemberUid);
        } else {
            (void)reader.skipField(wt);
        }
    });
    return attr;
}

std::optional<MessageSegment> parseSingleElem(std::span<const uint8_t> elemBytes, uint32_t& outCommonServiceType, uint32_t& outCommonBusiType) {
    outCommonServiceType = 0;
    outCommonBusiType = 0;

    std::optional<MessageSegment> result;
    parseProtoLoop(elemBytes, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (wt != Wire::LengthDelimited) {
            (void)reader.skipField(wt);
            return;
        }
        std::span<const uint8_t> subSpan;
        if (!reader.readBytes(subSpan)) {
            return;
        }

        if (field == 1) {  // Text
            std::string textMsg;
            std::vector<uint8_t> attr6Buf;
            std::vector<uint8_t> pbReserve;
            parseProtoLoop(subSpan, [&](ProtoReader& tr, uint32_t tf, ProtoWireType twt) {
                if (tf == 1 && twt == Wire::LengthDelimited) {
                    (void)tr.readString(textMsg);
                } else if (tf == 3 && twt == Wire::LengthDelimited) {
                    (void)tr.readBytesVec(attr6Buf);
                } else if (tf == 12 && twt == Wire::LengthDelimited) {
                    (void)tr.readBytesVec(pbReserve);
                } else {
                    (void)tr.skipField(twt);
                }
            });
            if (!pbReserve.empty()) {
                auto attr = parseTextResvAttr(pbReserve);
                if (attr.atType == 1 || attr.atType == 2) {
                    MessageSegment seg;
                    seg.kind = SegmentKind::Mention;
                    seg.mentionAll = (attr.atType == 1);
                    seg.targetUin = (attr.atType == 1) ? 0 : attr.atMemberUin;
                    seg.targetUid = attr.atMemberUid;
                    seg.text = std::move(textMsg);
                    result = std::move(seg);
                    return;
                }
            }
            if (!textMsg.empty() || !result.has_value()) {
                result = MessageSegment::makeText(std::move(textMsg));
            }
        } else if (field == 2) {  // Face
            uint32_t index = 0;
            parseProtoLoop(subSpan, [&](ProtoReader& fr, uint32_t ff, ProtoWireType fwt) {
                if (ff == 1 && fwt == Wire::Varint) {
                    (void)fr.readU32(index);
                } else {
                    (void)fr.skipField(fwt);
                }
            });
            result = MessageSegment::makeFace(index, false, false);
        } else if (field == 4) {  // NotOnlineImage
            MessageSegment seg;
            seg.kind = SegmentKind::Image;
            std::vector<uint8_t> md5Bytes;
            std::vector<uint8_t> filePathBytes;
            std::vector<uint8_t> dlPathBytes;
            std::string thumbUrl;
            std::string bigUrl;
            std::string origUrl;
            uint32_t len = 0;
            parseProtoLoop(subSpan, [&](ProtoReader& ir, uint32_t infField, ProtoWireType iwt) {
                if (infField == 1 && iwt == Wire::LengthDelimited) {
                    (void)ir.readBytesVec(filePathBytes);
                } else if (infField == 2 && iwt == Wire::Varint) {
                    (void)ir.readU32(len);
                } else if (infField == 3 && iwt == Wire::LengthDelimited) {
                    (void)ir.readBytesVec(dlPathBytes);
                } else if (infField == 7 && iwt == Wire::LengthDelimited) {
                    (void)ir.readBytesVec(md5Bytes);
                } else if (infField == 8 && iwt == Wire::Varint) {
                    (void)ir.readU32(seg.height);
                } else if (infField == 9 && iwt == Wire::Varint) {
                    (void)ir.readU32(seg.width);
                } else if (infField == 12 && iwt == Wire::LengthDelimited) {
                    (void)ir.readString(thumbUrl);
                } else if (infField == 14 && iwt == Wire::LengthDelimited) {
                    (void)ir.readString(bigUrl);
                } else if (infField == 15 && iwt == Wire::LengthDelimited) {
                    (void)ir.readString(origUrl);
                } else {
                    (void)ir.skipField(iwt);
                }
            });
            seg.fileSize = len;
            seg.fileMd5 = bytesToHexLower(md5Bytes);
            seg.fileName = bytesToUtf8(filePathBytes);
            seg.fileId = !dlPathBytes.empty() ? bytesToUtf8(dlPathBytes) : seg.fileMd5;
            if (!origUrl.empty()) {
                seg.url = toAbsolutePicUrl(origUrl);
            } else if (!bigUrl.empty()) {
                seg.url = toAbsolutePicUrl(bigUrl);
            } else if (!thumbUrl.empty()) {
                seg.url = toAbsolutePicUrl(thumbUrl);
            }
            seg.summary = "[图片]";
            result = std::move(seg);
        } else if (field == 6) {  // MarketFace
            MessageSegment seg;
            seg.kind = SegmentKind::MarketFace;
            std::vector<uint8_t> faceIdBytes;
            parseProtoLoop(subSpan, [&](ProtoReader& mr, uint32_t mf, ProtoWireType mwt) {
                if (mf == 1 && mwt == Wire::LengthDelimited) {
                    (void)mr.readString(seg.summary);
                } else if (mf == 4 && mwt == Wire::LengthDelimited) {
                    (void)mr.readBytesVec(faceIdBytes);
                } else if (mf == 5 && mwt == Wire::Varint) {
                    (void)mr.readU32(seg.packageId);
                } else if (mf == 7 && mwt == Wire::LengthDelimited) {
                    (void)mr.readString(seg.key);
                } else if (mf == 10 && mwt == Wire::Varint) {
                    (void)mr.readU32(seg.width);
                } else if (mf == 11 && mwt == Wire::Varint) {
                    (void)mr.readU32(seg.height);
                } else {
                    (void)mr.skipField(mwt);
                }
            });
            seg.fileId = bytesToHexLower(faceIdBytes);
            result = std::move(seg);
        } else if (field == 8) {  // CustomFace
            MessageSegment seg;
            seg.kind = SegmentKind::Image;
            std::vector<uint8_t> md5Bytes;
            std::string thumbUrl;
            std::string bigUrl;
            std::string origUrl;
            uint32_t size = 0;
            parseProtoLoop(subSpan, [&](ProtoReader& cr, uint32_t cf, ProtoWireType cwt) {
                if (cf == 2 && cwt == Wire::LengthDelimited) {
                    (void)cr.readString(seg.fileName);
                } else if (cf == 13 && cwt == Wire::LengthDelimited) {
                    (void)cr.readBytesVec(md5Bytes);
                } else if (cf == 14 && cwt == Wire::LengthDelimited) {
                    (void)cr.readString(thumbUrl);
                } else if (cf == 15 && cwt == Wire::LengthDelimited) {
                    (void)cr.readString(bigUrl);
                } else if (cf == 16 && cwt == Wire::LengthDelimited) {
                    (void)cr.readString(origUrl);
                } else if (cf == 22 && cwt == Wire::Varint) {
                    (void)cr.readU32(seg.width);
                } else if (cf == 23 && cwt == Wire::Varint) {
                    (void)cr.readU32(seg.height);
                } else if (cf == 25 && cwt == Wire::Varint) {
                    (void)cr.readU32(size);
                } else if (cf == 34 && cwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> resvSpan;
                    if (cr.readBytes(resvSpan)) {
                        parseProtoLoop(resvSpan, [&](ProtoReader& rr, uint32_t rf, ProtoWireType rwt) {
                            if (rf == 1 && rwt == Wire::Varint) {
                                (void)rr.readU32(seg.subType);
                            } else if (rf == 9 && rwt == Wire::LengthDelimited) {
                                (void)rr.readString(seg.summary);
                            } else {
                                (void)rr.skipField(rwt);
                            }
                        });
                    }
                } else {
                    (void)cr.skipField(cwt);
                }
            });
            seg.fileSize = size;
            seg.fileMd5 = bytesToHexLower(md5Bytes);
            seg.fileId = !seg.fileName.empty() ? seg.fileName : seg.fileMd5;
            if (!origUrl.empty()) {
                seg.url = toAbsolutePicUrl(origUrl);
            } else if (!bigUrl.empty()) {
                seg.url = toAbsolutePicUrl(bigUrl);
            } else if (!thumbUrl.empty()) {
                seg.url = toAbsolutePicUrl(thumbUrl);
            }
            if (seg.summary.empty()) {
                seg.summary = "[图片]";
            }
            result = std::move(seg);
        } else if (field == 12) {  // RichMsg
            MessageSegment seg;
            seg.kind = SegmentKind::LightApp;
            std::vector<uint8_t> raw;
            parseProtoLoop(subSpan, [&](ProtoReader& rr, uint32_t rf, ProtoWireType rwt) {
                if (rf == 1 && rwt == Wire::LengthDelimited) {
                    (void)rr.readBytesVec(raw);
                } else if (rf == 2 && rwt == Wire::Varint) {
                    (void)rr.readU32(seg.busiType);
                } else {
                    (void)rr.skipField(rwt);
                }
            });
            if (raw.size() > 1 && raw[0] == 0x01U) {
                auto inflated = codec::zlibInflate(std::span<const uint8_t>(raw).subspan(1));
                if (inflated.has_value()) {
                    seg.appPayload = bytesToUtf8(*inflated);
                }
            }
            if (seg.appPayload.empty() && !raw.empty()) {
                seg.appPayload = bytesToUtf8(raw);
            }
            result = std::move(seg);
        } else if (field == 19) {  // VideoFile
            MessageSegment seg;
            seg.kind = SegmentKind::Video;
            std::vector<uint8_t> md5Bytes;
            parseProtoLoop(subSpan, [&](ProtoReader& vr, uint32_t vf, ProtoWireType vwt) {
                if (vf == 1 && vwt == Wire::LengthDelimited) {
                    (void)vr.readString(seg.fileId);
                } else if (vf == 2 && vwt == Wire::LengthDelimited) {
                    (void)vr.readBytesVec(md5Bytes);
                } else if (vf == 3 && vwt == Wire::LengthDelimited) {
                    (void)vr.readString(seg.fileName);
                } else if (vf == 5 && vwt == Wire::Varint) {
                    (void)vr.readU32(seg.duration);
                } else if (vf == 6 && vwt == Wire::Varint) {
                    uint64_t sz = 0;
                    if (vr.readVarint(sz)) {
                        seg.fileSize = sz;
                    }
                } else if (vf == 16 && vwt == Wire::Varint) {
                    (void)vr.readU32(seg.width);
                } else if (vf == 17 && vwt == Wire::Varint) {
                    (void)vr.readU32(seg.height);
                } else {
                    (void)vr.skipField(vwt);
                }
            });
            seg.fileMd5 = bytesToHexLower(md5Bytes);
            result = std::move(seg);
        } else if (field == 45) {  // SourceMsg
            MessageSegment seg;
            seg.kind = SegmentKind::Reply;
            std::vector<uint64_t> origSeqs;
            std::vector<std::vector<uint8_t>> previewElems;
            std::vector<uint8_t> pbReserve;
            parseProtoLoop(subSpan, [&](ProtoReader& sr, uint32_t sf, ProtoWireType swt) {
                if (sf == 1) {
                    readPackedOrSingleU64(sr, swt, origSeqs);
                } else if (sf == 2 && swt == Wire::Varint) {
                    (void)sr.readU64(seg.replySenderUin);
                } else if (sf == 3 && swt == Wire::Varint) {
                    (void)sr.readU64(seg.replyTime);
                } else if (sf == 5 && swt == Wire::LengthDelimited) {
                    std::vector<uint8_t> nestedElem;
                    if (sr.readBytesVec(nestedElem)) {
                        previewElems.push_back(std::move(nestedElem));
                    }
                } else if (sf == 8 && swt == Wire::LengthDelimited) {
                    (void)sr.readBytesVec(pbReserve);
                } else {
                    (void)sr.skipField(swt);
                }
            });
            if (!origSeqs.empty()) {
                seg.replySeq = origSeqs.front();
            }
            if (!pbReserve.empty()) {
                parseProtoLoop(pbReserve, [&](ProtoReader& rr, uint32_t rf, ProtoWireType rwt) {
                    if (rf == 3 && rwt == Wire::Varint) {
                        (void)rr.readU64(seg.replyMsgUid);
                    } else if (rf == 6 && rwt == Wire::LengthDelimited) {
                        (void)rr.readString(seg.replySenderUid);
                    } else {
                        (void)rr.skipField(rwt);
                    }
                });
            }
            for (const auto& pe : previewElems) {
                uint32_t dummySvc = 0;
                uint32_t dummyBusi = 0;
                if (auto sub = parseSingleElem(pe, dummySvc, dummyBusi); sub.has_value()) {
                    if (!sub->text.empty()) {
                        seg.replyPreview += sub->text;
                    }
                }
            }
            result = std::move(seg);
        } else if (field == 51) {  // LightAppElem
            MessageSegment seg;
            seg.kind = SegmentKind::LightApp;
            std::vector<uint8_t> bytesData;
            parseProtoLoop(subSpan, [&](ProtoReader& lr, uint32_t lf, ProtoWireType lwt) {
                if (lf == 1 && lwt == Wire::LengthDelimited) {
                    (void)lr.readBytesVec(bytesData);
                } else {
                    (void)lr.skipField(lwt);
                }
            });
            if (bytesData.size() > 1 && bytesData[0] == 0x01U) {
                auto inflated = codec::zlibInflate(std::span<const uint8_t>(bytesData).subspan(1));
                if (inflated.has_value()) {
                    seg.appPayload = bytesToUtf8(*inflated);
                }
            }
            if (seg.appPayload.empty() && !bytesData.empty()) {
                seg.appPayload = bytesToUtf8(bytesData);
            }
            result = std::move(seg);
        } else if (field == 53) {  // CommonElem
            std::vector<uint8_t> pbElem;
            parseProtoLoop(subSpan, [&](ProtoReader& cr, uint32_t cf, ProtoWireType cwt) {
                if (cf == 1 && cwt == Wire::Varint) {
                    (void)cr.readU32(outCommonServiceType);
                } else if (cf == 2 && cwt == Wire::LengthDelimited) {
                    (void)cr.readBytesVec(pbElem);
                } else if (cf == 3 && cwt == Wire::Varint) {
                    (void)cr.readU32(outCommonBusiType);
                } else {
                    (void)cr.skipField(cwt);
                }
            });

            if (outCommonServiceType == 33) {
                uint32_t faceId = 0;
                parseProtoLoop(pbElem, [&](ProtoReader& fr, uint32_t ff, ProtoWireType fwt) {
                    if (ff == 1 && fwt == Wire::Varint) {
                        (void)fr.readU32(faceId);
                    } else {
                        (void)fr.skipField(fwt);
                    }
                });
                result = MessageSegment::makeFace(faceId, false, true);
            } else if (outCommonServiceType == 37) {
                uint32_t faceId = 0;
                parseProtoLoop(pbElem, [&](ProtoReader& fr, uint32_t ff, ProtoWireType fwt) {
                    if (ff == 3 && fwt == Wire::Varint) {
                        (void)fr.readU32(faceId);
                    } else {
                        (void)fr.skipField(fwt);
                    }
                });
                result = MessageSegment::makeFace(faceId, true, true);
            } else if (outCommonServiceType == 48 && (outCommonBusiType == 10 || outCommonBusiType == 20)) {
                MessageSegment seg;
                seg.kind = SegmentKind::Image;
                seg.busiType = outCommonBusiType;
                parseProtoLoop(pbElem, [&](ProtoReader& mr, uint32_t mf, ProtoWireType mwt) {
                    if (mf == 1 && mwt == Wire::LengthDelimited && seg.fileId.empty()) {
                        std::span<const uint8_t> bodySpan;
                        if (!mr.readBytes(bodySpan)) {
                            return;
                        }
                        parseProtoLoop(bodySpan, [&](ProtoReader& br, uint32_t bf, ProtoWireType bwt) {
                            if (bf == 1 && bwt == Wire::LengthDelimited) {
                                std::span<const uint8_t> idxSpan;
                                if (!br.readBytes(idxSpan)) {
                                    return;
                                }
                                parseProtoLoop(idxSpan, [&](ProtoReader& ir, uint32_t infField, ProtoWireType iwt) {
                                    if (infField == 1 && iwt == Wire::LengthDelimited) {
                                        std::span<const uint8_t> fiSpan;
                                        if (!ir.readBytes(fiSpan)) {
                                            return;
                                        }
                                        parseProtoLoop(fiSpan, [&](ProtoReader& fir, uint32_t fif, ProtoWireType fiwt) {
                                            if (fif == 1 && fiwt == Wire::Varint) {
                                                (void)fir.readU64(seg.fileSize);
                                            } else if (fif == 2 && fiwt == Wire::LengthDelimited) {
                                                (void)fir.readString(seg.fileMd5);
                                            } else if (fif == 3 && fiwt == Wire::LengthDelimited) {
                                                (void)fir.readString(seg.fileSha1);
                                            } else if (fif == 4 && fiwt == Wire::LengthDelimited) {
                                                (void)fir.readString(seg.fileName);
                                            } else if (fif == 6 && fiwt == Wire::Varint) {
                                                (void)fir.readU32(seg.width);
                                            } else if (fif == 7 && fiwt == Wire::Varint) {
                                                (void)fir.readU32(seg.height);
                                            } else {
                                                (void)fir.skipField(fiwt);
                                            }
                                        });
                                    } else if (infField == 2 && iwt == Wire::LengthDelimited) {
                                        (void)ir.readString(seg.fileId);
                                    } else if (infField == 3 && iwt == Wire::Varint) {
                                        (void)ir.readU32(seg.storeId);
                                    } else if (infField == 6 && iwt == Wire::Varint) {
                                        (void)ir.readU32(seg.subType);
                                    } else {
                                        (void)ir.skipField(iwt);
                                    }
                                });
                            } else if (bf == 2 && bwt == Wire::LengthDelimited) {
                                std::span<const uint8_t> picSpan;
                                if (!br.readBytes(picSpan)) {
                                    return;
                                }
                                std::string urlPath;
                                std::string domain;
                                parseProtoLoop(picSpan, [&](ProtoReader& pr, uint32_t pf, ProtoWireType pwt) {
                                    if (pf == 1 && pwt == Wire::LengthDelimited) {
                                        (void)pr.readString(urlPath);
                                    } else if (pf == 3 && pwt == Wire::LengthDelimited) {
                                        (void)pr.readString(domain);
                                    } else {
                                        (void)pr.skipField(pwt);
                                    }
                                });
                                if (!urlPath.empty()) {
                                    seg.url = toAbsolutePicUrl(urlPath, domain);
                                }
                            } else {
                                (void)br.skipField(bwt);
                            }
                        });
                    } else if (mf == 2 && mwt == Wire::LengthDelimited) {
                        std::span<const uint8_t> extSpan;
                        if (!mr.readBytes(extSpan)) {
                            return;
                        }
                        parseProtoLoop(extSpan, [&](ProtoReader& er, uint32_t ef, ProtoWireType ewt) {
                            if (ef == 1 && ewt == Wire::LengthDelimited) {
                                std::span<const uint8_t> picExtSpan;
                                if (!er.readBytes(picExtSpan)) {
                                    return;
                                }
                                parseProtoLoop(picExtSpan, [&](ProtoReader& per, uint32_t pef, ProtoWireType pewt) {
                                    if (pef == 1 && pewt == Wire::Varint) {
                                        (void)per.readU32(seg.subType);
                                    } else if (pef == 2 && pewt == Wire::LengthDelimited) {
                                        (void)per.readString(seg.summary);
                                    } else {
                                        (void)per.skipField(pewt);
                                    }
                                });
                            } else {
                                (void)er.skipField(ewt);
                            }
                        });
                    } else {
                        (void)mr.skipField(mwt);
                    }
                });
                if (seg.summary.empty()) {
                    seg.summary = "[图片]";
                }
                result = std::move(seg);
            }
        }
    });
    return result;
}

void mergeImageSegment(MessageSegment& dst, const MessageSegment& ntv2) {
    if (!ntv2.fileId.empty()) {
        dst.fileId = ntv2.fileId;
    }
    if (!ntv2.fileName.empty()) {
        dst.fileName = ntv2.fileName;
    }
    if (!ntv2.fileMd5.empty()) {
        dst.fileMd5 = ntv2.fileMd5;
    }
    if (!ntv2.fileSha1.empty()) {
        dst.fileSha1 = ntv2.fileSha1;
    }
    if (!ntv2.url.empty()) {
        dst.url = ntv2.url;
    }
    if (ntv2.fileSize != 0) {
        dst.fileSize = ntv2.fileSize;
    }
    if (ntv2.width != 0) {
        dst.width = ntv2.width;
    }
    if (ntv2.height != 0) {
        dst.height = ntv2.height;
    }
    if (ntv2.subType != 0) {
        dst.subType = ntv2.subType;
    }
    if (ntv2.storeId != 0) {
        dst.storeId = ntv2.storeId;
    }
    if (!ntv2.summary.empty()) {
        dst.summary = ntv2.summary;
    }
    dst.busiType = ntv2.busiType;
}

BotMessage parseCommonMessageInternal(std::span<const uint8_t> data, uint64_t selfUin) {
    BotMessage msg;
    std::span<const uint8_t> bodySpan;

    parseProtoLoop(data, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> rhSpan;
            if (!reader.readBytes(rhSpan)) {
                return;
            }
            parseProtoLoop(rhSpan, [&](ProtoReader& rhr, uint32_t rf, ProtoWireType rwt) {
                if (rf == 1 && rwt == Wire::Varint) {
                    (void)rhr.readU64(msg.senderUin);
                } else if (rf == 2 && rwt == Wire::LengthDelimited) {
                    (void)rhr.readString(msg.senderUid);
                } else if (rf == 5 && rwt == Wire::Varint) {
                    (void)rhr.readU64(msg.receiverUin);
                } else if (rf == 6 && rwt == Wire::LengthDelimited) {
                    (void)rhr.readString(msg.receiverUid);
                } else if (rf == 7 && rwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> c2cSpan;
                    if (!rhr.readBytes(c2cSpan)) {
                        return;
                    }
                    parseProtoLoop(c2cSpan, [&](ProtoReader& cr, uint32_t cf, ProtoWireType cwt) {
                        if (cf == 6 && cwt == Wire::LengthDelimited) {
                            (void)cr.readString(msg.senderName);
                        } else {
                            (void)cr.skipField(cwt);
                        }
                    });
                } else if (rf == 8 && rwt == Wire::LengthDelimited) {
                    std::span<const uint8_t> grpSpan;
                    if (!rhr.readBytes(grpSpan)) {
                        return;
                    }
                    parseProtoLoop(grpSpan, [&](ProtoReader& gr, uint32_t gf, ProtoWireType gwt) {
                        if (gf == 1 && gwt == Wire::Varint) {
                            (void)gr.readU64(msg.peerUin);
                        } else if (gf == 4 && gwt == Wire::LengthDelimited) {
                            (void)gr.readString(msg.senderCard);
                        } else if (gf == 7 && gwt == Wire::LengthDelimited) {
                            (void)gr.readString(msg.groupName);
                        } else {
                            (void)gr.skipField(gwt);
                        }
                    });
                } else {
                    (void)rhr.skipField(rwt);
                }
            });
        } else if (field == 2 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> chSpan;
            if (!reader.readBytes(chSpan)) {
                return;
            }
            parseProtoLoop(chSpan, [&](ProtoReader& chr, uint32_t cf, ProtoWireType cwt) {
                if (cf == 1 && cwt == Wire::Varint) {
                    (void)chr.readU32(msg.contentType);
                } else if (cf == 2 && cwt == Wire::Varint) {
                    (void)chr.readU32(msg.subType);
                } else if (cf == 4 && cwt == Wire::Varint) {
                    (void)chr.readU32(msg.random);
                } else if (cf == 5 && cwt == Wire::Varint) {
                    (void)chr.readU64(msg.sequence);
                } else if (cf == 6 && cwt == Wire::Varint) {
                    (void)chr.readU64(msg.timestamp);
                } else if (cf == 11 && cwt == Wire::Varint) {
                    (void)chr.readU64(msg.clientSequence);
                } else if (cf == 12 && cwt == Wire::Varint) {
                    (void)chr.readU64(msg.messageUid);
                } else {
                    (void)chr.skipField(cwt);
                }
            });
        } else if (field == 3 && wt == Wire::LengthDelimited) {
            (void)reader.readBytes(bodySpan);
        } else {
            (void)reader.skipField(wt);
        }
    });

    if (msg.contentType == 82) {
        msg.chatType = ChatType::Group;
        if (msg.senderName.empty()) {
            msg.senderName = msg.senderCard;
        }
        msg.isOutgoing = (selfUin != 0 && msg.senderUin == selfUin);
    } else if (msg.contentType == 141) {
        msg.chatType = ChatType::Temp;
        msg.isOutgoing = (selfUin != 0 && msg.senderUin == selfUin);
        msg.peerUin = msg.isOutgoing ? msg.receiverUin : msg.senderUin;
        msg.peerUid = msg.isOutgoing ? msg.receiverUid : msg.senderUid;
    } else {
        msg.chatType = ChatType::Private;
        msg.isOutgoing = (selfUin != 0 && msg.senderUin == selfUin);
        msg.peerUin = msg.isOutgoing ? msg.receiverUin : msg.senderUin;
        msg.peerUid = msg.isOutgoing ? msg.receiverUid : msg.senderUid;
    }

    if (bodySpan.empty()) {
        return msg;
    }

    std::span<const uint8_t> richTextSpan;
    parseProtoLoop(bodySpan, [&](ProtoReader& br, uint32_t bf, ProtoWireType bwt) {
        if (bf == 1 && bwt == Wire::LengthDelimited) {
            (void)br.readBytes(richTextSpan);
        } else {
            (void)br.skipField(bwt);
        }
    });

    if (richTextSpan.empty()) {
        return msg;
    }

    bool pendingLegacyImage = false;
    parseProtoLoop(richTextSpan, [&](ProtoReader& rr, uint32_t rf, ProtoWireType rwt) {
        if (rf == 2 && rwt == Wire::LengthDelimited) {
            std::span<const uint8_t> elemSpan;
            if (!rr.readBytes(elemSpan)) {
                return;
            }
            uint32_t commonSvc = 0;
            uint32_t commonBusi = 0;
            auto parsed = parseSingleElem(elemSpan, commonSvc, commonBusi);
            if (!parsed.has_value()) {
                return;
            }
            if (commonSvc == 48 && (commonBusi == 10 || commonBusi == 20) && pendingLegacyImage &&
                !msg.segments.empty() && msg.segments.back().kind == SegmentKind::Image) {
                mergeImageSegment(msg.segments.back(), *parsed);
                pendingLegacyImage = false;
                return;
            }
            pendingLegacyImage = (parsed->kind == SegmentKind::Image && commonSvc == 0);
            msg.segments.push_back(std::move(*parsed));
        } else if (rf == 3 && rwt == Wire::LengthDelimited) {  // NotOnlineFile
            std::span<const uint8_t> fileSpan;
            if (!rr.readBytes(fileSpan)) {
                return;
            }
            MessageSegment seg;
            seg.kind = SegmentKind::File;
            std::vector<uint8_t> md5Bytes;
            parseProtoLoop(fileSpan, [&](ProtoReader& fr, uint32_t ff, ProtoWireType fwt) {
                if (ff == 3 && fwt == Wire::LengthDelimited) {
                    (void)fr.readString(seg.fileId);
                } else if (ff == 4 && fwt == Wire::LengthDelimited) {
                    (void)fr.readBytesVec(md5Bytes);
                } else if (ff == 5 && fwt == Wire::LengthDelimited) {
                    (void)fr.readString(seg.fileName);
                } else if (ff == 6 && fwt == Wire::Varint) {
                    (void)fr.readU64(seg.fileSize);
                } else {
                    (void)fr.skipField(fwt);
                }
            });
            seg.fileMd5 = bytesToHexLower(md5Bytes);
            msg.segments.push_back(std::move(seg));
        } else if (rf == 4 && rwt == Wire::LengthDelimited) {  // Ptt
            std::span<const uint8_t> pttSpan;
            if (!rr.readBytes(pttSpan)) {
                return;
            }
            MessageSegment seg;
            seg.kind = SegmentKind::Record;
            std::vector<uint8_t> uuidBytes;
            std::vector<uint8_t> md5Bytes;
            parseProtoLoop(pttSpan, [&](ProtoReader& pr, uint32_t pf, ProtoWireType pwt) {
                if (pf == 3 && pwt == Wire::LengthDelimited) {
                    (void)pr.readBytesVec(uuidBytes);
                } else if (pf == 4 && pwt == Wire::LengthDelimited) {
                    (void)pr.readBytesVec(md5Bytes);
                } else if (pf == 5 && pwt == Wire::LengthDelimited) {
                    (void)pr.readString(seg.fileName);
                } else if (pf == 6 && pwt == Wire::Varint) {
                    (void)pr.readU64(seg.fileSize);
                } else if (pf == 19 && pwt == Wire::Varint) {
                    (void)pr.readU32(seg.duration);
                } else if (pf == 29 && pwt == Wire::Varint) {
                    (void)pr.readU32(seg.subType);
                } else {
                    (void)pr.skipField(pwt);
                }
            });
            seg.fileMd5 = bytesToHexLower(md5Bytes);
            seg.fileId = !uuidBytes.empty() ? bytesToUtf8(uuidBytes) : seg.fileMd5;
            msg.segments.push_back(std::move(seg));
        } else {
            (void)rr.skipField(rwt);
        }
    });

    return msg;
}

std::expected<PushEvent, std::string> parse0x2DCNotice(
    uint32_t contentSubType,
    uint64_t selfUin,
    std::span<const uint8_t> msgContent) {
    if (msgContent.size() < 7) {
        return std::unexpected("0x2DC MsgContent shorter than 7-byte header");
    }
    const uint64_t prefixGroupUin = readBigEndianU32(msgContent, 0);
    const uint16_t protoLen = readBigEndianU16(msgContent, 5);
    if (7U + protoLen > msgContent.size()) {
        return std::unexpected("0x2DC NotifyMessageBody exceeds MsgContent bounds");
    }
    const auto protoSpan = msgContent.subspan(7, protoLen);

    uint32_t notifyType = 0;
    uint32_t innerSubType = 0;
    uint64_t bodyGroupUin = 0;
    std::string bodyOperatorUid;
    std::span<const uint8_t> recallSpan;
    std::span<const uint8_t> grayTipSpan;
    std::span<const uint8_t> reactionSpan;

    parseProtoLoop(protoSpan, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::Varint) {
            (void)reader.readU32(notifyType);
        } else if (field == 4 && wt == Wire::Varint) {
            (void)reader.readU64(bodyGroupUin);
        } else if (field == 11 && wt == Wire::LengthDelimited) {
            (void)reader.readBytes(recallSpan);
        } else if (field == 13 && wt == Wire::Varint) {
            (void)reader.readU32(innerSubType);
        } else if (field == 21 && wt == Wire::LengthDelimited) {
            (void)reader.readString(bodyOperatorUid);
        } else if (field == 26 && wt == Wire::LengthDelimited) {
            (void)reader.readBytes(grayTipSpan);
        } else if (field == 44 && wt == Wire::LengthDelimited) {
            (void)reader.readBytes(reactionSpan);
        } else {
            (void)reader.skipField(wt);
        }
    });

    const uint64_t groupUin = (bodyGroupUin != 0) ? bodyGroupUin : prefixGroupUin;

    if (contentSubType == 17 && !recallSpan.empty()) {
        GroupRecallNotice notice;
        notice.groupUin = groupUin;
        parseProtoLoop(recallSpan, [&](ProtoReader& rr, uint32_t rf, ProtoWireType rwt) {
            if (rf == 1 && rwt == Wire::LengthDelimited) {
                (void)rr.readString(notice.operatorUid);
            } else if (rf == 3 && rwt == Wire::LengthDelimited && notice.sequence == 0) {
                std::span<const uint8_t> msgSpan;
                if (rr.readBytes(msgSpan)) {
                    parseProtoLoop(msgSpan, [&](ProtoReader& mr, uint32_t mf, ProtoWireType mwt) {
                        if (mf == 1 && mwt == Wire::Varint) {
                            (void)mr.readU64(notice.sequence);
                        } else if (mf == 2 && mwt == Wire::Varint) {
                            (void)mr.readU64(notice.timestamp);
                        } else if (mf == 3 && mwt == Wire::Varint) {
                            (void)mr.readU32(notice.random);
                        } else if (mf == 6 && mwt == Wire::LengthDelimited) {
                            (void)mr.readString(notice.authorUid);
                        } else {
                            (void)mr.skipField(mwt);
                        }
                    });
                }
            } else if (rf == 9 && rwt == Wire::LengthDelimited) {
                std::span<const uint8_t> tipSpan;
                if (rr.readBytes(tipSpan)) {
                    parseProtoLoop(tipSpan, [&](ProtoReader& tr, uint32_t tf, ProtoWireType twt) {
                        if (tf == 2 && twt == Wire::LengthDelimited) {
                            (void)tr.readString(notice.tip);
                        } else {
                            (void)tr.skipField(twt);
                        }
                    });
                }
            } else {
                (void)rr.skipField(rwt);
            }
        });
        if (notice.operatorUid.empty()) {
            notice.operatorUid = bodyOperatorUid;
        }
        return notice;
    }

    if (contentSubType == 20 && innerSubType == 19 && !grayTipSpan.empty()) {
        uint64_t busiType = 0;
        std::unordered_map<std::string, std::string> params;
        parseProtoLoop(grayTipSpan, [&](ProtoReader& gr, uint32_t gf, ProtoWireType gwt) {
            if (gf == 1 && gwt == Wire::Varint) {
                (void)gr.readU64(busiType);
            } else if (gf == 7 && gwt == Wire::LengthDelimited) {
                std::span<const uint8_t> tpSpan;
                if (gr.readBytes(tpSpan)) {
                    std::string k;
                    std::string v;
                    parseProtoLoop(tpSpan, [&](ProtoReader& tr, uint32_t tf, ProtoWireType twt) {
                        if (tf == 1 && twt == Wire::LengthDelimited) {
                            (void)tr.readString(k);
                        } else if (tf == 2 && twt == Wire::LengthDelimited) {
                            (void)tr.readString(v);
                        } else {
                            (void)tr.skipField(twt);
                        }
                    });
                    if (!k.empty()) {
                        params[std::move(k)] = std::move(v);
                    }
                }
            } else {
                (void)gr.skipField(gwt);
            }
        });
        if (busiType == 12) {
            GroupNudgeNotice nudge;
            nudge.groupUin = prefixGroupUin != 0 ? prefixGroupUin : groupUin;
            if (auto it = params.find("uin_str1"); it != params.end()) {
                nudge.operatorUin = std::strtoull(it->second.c_str(), nullptr, 10);
            }
            if (auto it = params.find("uin_str2"); it != params.end()) {
                nudge.targetUin = std::strtoull(it->second.c_str(), nullptr, 10);
            }
            if (auto it = params.find("action_str"); it != params.end()) {
                nudge.action = it->second;
            } else if (auto alt = params.find("alt_str1"); alt != params.end()) {
                nudge.action = alt->second;
            }
            if (auto it = params.find("suffix_str"); it != params.end()) {
                nudge.suffix = it->second;
            }
            return nudge;
        }
    }

    if (contentSubType == 16 && innerSubType == 35 && !reactionSpan.empty()) {
        GroupReactionNotice react;
        react.groupUin = groupUin;
        std::span<const uint8_t> data1Span;
        parseProtoLoop(reactionSpan, [&](ProtoReader& r0, uint32_t f0, ProtoWireType wt0) {
            if (f0 == 1 && wt0 == Wire::LengthDelimited) {
                (void)r0.readBytes(data1Span);
            } else {
                (void)r0.skipField(wt0);
            }
        });
        std::span<const uint8_t> data2Span;
        parseProtoLoop(data1Span, [&](ProtoReader& r1, uint32_t f1, ProtoWireType wt1) {
            if (f1 == 1 && wt1 == Wire::LengthDelimited) {
                (void)r1.readBytes(data2Span);
            } else {
                (void)r1.skipField(wt1);
            }
        });
        parseProtoLoop(data2Span, [&](ProtoReader& r2, uint32_t f2, ProtoWireType wt2) {
            if (f2 == 2 && wt2 == Wire::LengthDelimited) {
                std::span<const uint8_t> tgtSpan;
                if (r2.readBytes(tgtSpan)) {
                    parseProtoLoop(tgtSpan, [&](ProtoReader& tr, uint32_t tf, ProtoWireType twt) {
                        if (tf == 1 && twt == Wire::Varint) {
                            (void)tr.readU64(react.sequence);
                        } else {
                            (void)tr.skipField(twt);
                        }
                    });
                }
            } else if (f2 == 3 && wt2 == Wire::LengthDelimited) {
                std::span<const uint8_t> d3Span;
                if (r2.readBytes(d3Span)) {
                    uint32_t opType = 1;
                    parseProtoLoop(d3Span, [&](ProtoReader& d3r, uint32_t d3f, ProtoWireType d3wt) {
                        if (d3f == 1 && d3wt == Wire::LengthDelimited) {
                            (void)d3r.readString(react.code);
                        } else if (d3f == 3 && d3wt == Wire::Varint) {
                            (void)d3r.readU32(react.count);
                        } else if (d3f == 4 && d3wt == Wire::LengthDelimited) {
                            (void)d3r.readString(react.operatorUid);
                        } else if (d3f == 5 && d3wt == Wire::Varint) {
                            (void)d3r.readU32(opType);
                        } else {
                            (void)d3r.skipField(d3wt);
                        }
                    });
                    react.isAdd = (opType == 1);
                }
            } else {
                (void)r2.skipField(wt2);
            }
        });
        return react;
    }

    (void)selfUin;
    return std::unexpected("Unsupported 0x2DC notice subtype " + std::to_string(contentSubType));
}

}  // namespace

std::vector<std::vector<uint8_t>> encodeSegmentElems(const MessageSegment& segment, bool isGroup) {
    if (!segment.preparedElems.empty()) {
        return segment.preparedElems;
    }
    std::vector<std::vector<uint8_t>> out;

    switch (segment.kind) {
        case SegmentKind::Text: {
            ProtoWriter elem;
            elem.nestedField(
                1,
                [&](ProtoWriter& text) {
                    text.stringFieldAlways(1, segment.text);
                },
                true);
            out.push_back(elem.take());
            break;
        }
        case SegmentKind::Mention: {
            ProtoWriter resv;
            resv.varintField(3, segment.mentionAll ? 1U : 2U);
            resv.varintField(4, segment.mentionAll ? 0ULL : segment.targetUin);
            resv.varintField(5, 0);
            if (!segment.mentionAll && !segment.targetUid.empty()) {
                resv.stringField(9, segment.targetUid);
            }

            std::string display = segment.text;
            if (display.empty()) {
                display = segment.mentionAll ? "@全体成员" : ("@" + std::to_string(segment.targetUin));
            }

            ProtoWriter elem;
            elem.nestedField(
                1,
                [&](ProtoWriter& text) {
                    text.stringFieldAlways(1, display);
                    text.bytesField(12, resv.data());
                },
                true);
            out.push_back(elem.take());
            break;
        }
        case SegmentKind::Face: {
            if (segment.isEmojiFace) {
                ProtoWriter inner;
                const uint32_t svcType = segment.isLargeFace ? 37U : 33U;
                const uint32_t fieldNum = segment.isLargeFace ? 3U : 1U;
                inner.varintField(fieldNum, segment.faceId);

                ProtoWriter elem;
                elem.nestedField(
                    53,
                    [&](ProtoWriter& common) {
                        common.varintField(1, svcType);
                        common.bytesField(2, inner.data());
                        common.varintField(3, segment.isLargeFace ? 37U : 33U);
                    },
                    true);
                out.push_back(elem.take());
            } else {
                ProtoWriter elem;
                elem.nestedField(
                    2,
                    [&](ProtoWriter& face) {
                        face.varintField(1, segment.faceId);
                    },
                    true);
                out.push_back(elem.take());
            }
            break;
        }
        case SegmentKind::Reply: {
            ProtoWriter resv;
            resv.varintField(2, 2);
            resv.varintField(3, segment.replyMsgUid);
            if (!segment.replySenderUid.empty()) {
                resv.stringField(6, segment.replySenderUid);
            }

            std::vector<uint8_t> previewElemBytes;
            if (!segment.replyPreview.empty()) {
                auto previews = encodeSegmentElems(MessageSegment::makeText(segment.replyPreview), isGroup);
                if (!previews.empty()) {
                    previewElemBytes = std::move(previews.front());
                }
            }

            ProtoWriter srcElem;
            srcElem.nestedField(
                45,
                [&](ProtoWriter& src) {
                    src.varintField(1, segment.replySeq);
                    src.varintField(2, 0);
                    src.varintField(
                        3,
                        segment.replyTime != 0
                            ? segment.replyTime
                            : static_cast<uint64_t>(std::time(nullptr)));
                    src.varintField(4, 0);
                    if (!previewElemBytes.empty()) {
                        src.bytesField(5, previewElemBytes);
                    }
                    src.bytesField(8, resv.data());
                },
                true);
            out.push_back(srcElem.take());

            if (isGroup && (segment.replySenderUin != 0 || !segment.replySenderUid.empty())) {
                MessageSegment atSeg = MessageSegment::makeMention(segment.replySenderUin, segment.replySenderUid);
                auto atElems = encodeSegmentElems(atSeg, true);
                for (auto& e : atElems) {
                    out.push_back(std::move(e));
                }
            }
            break;
        }
        case SegmentKind::LightApp: {
            auto deflated = codec::zlibDeflate(std::span<const uint8_t>(
                reinterpret_cast<const uint8_t*>(segment.appPayload.data()),
                segment.appPayload.size()));
            std::vector<uint8_t> prefixed;
            prefixed.reserve(1 + deflated.size());
            prefixed.push_back(0x01U);
            prefixed.insert(prefixed.end(), deflated.begin(), deflated.end());

            ProtoWriter elem;
            elem.nestedField(
                51,
                [&](ProtoWriter& la) {
                    la.bytesField(1, prefixed);
                },
                true);
            out.push_back(elem.take());
            break;
        }
        case SegmentKind::MarketFace: {
            ProtoWriter elem;
            elem.nestedField(
                6,
                [&](ProtoWriter& face) {
                    face.stringField(1, segment.summary.empty() ? "[表情]" : segment.summary);
                    if (auto id = parseHex(segment.fileId); id.has_value()) {
                        face.bytesField(4, *id);
                    } else if (!segment.fileId.empty()) {
                        face.bytesField(
                            4,
                            std::span<const uint8_t>(
                                reinterpret_cast<const uint8_t*>(segment.fileId.data()),
                                segment.fileId.size()));
                    }
                    face.varintFieldIfNonZero(5, segment.packageId);
                    face.stringField(7, segment.key);
                    face.varintFieldIfNonZero(10, segment.width);
                    face.varintFieldIfNonZero(11, segment.height);
                },
                true);
            out.push_back(elem.take());
            break;
        }
        case SegmentKind::Image:
        case SegmentKind::Record:
        case SegmentKind::Video:
        case SegmentKind::File:
        case SegmentKind::Forward:
        case SegmentKind::Dice:
        case SegmentKind::Rps:
        case SegmentKind::Poke:
        case SegmentKind::Raw: {
            if (!segment.rawElem.empty()) {
                out.push_back(segment.rawElem);
            }
            break;
        }
        default: {
            if (!segment.rawElem.empty()) {
                out.push_back(segment.rawElem);
            }
            break;
        }
    }

    return out;
}

std::vector<uint8_t> buildSendMsgRequest(
    const OutboundMessageTarget& target,
    std::span<const MessageSegment> segments,
    uint64_t clientSequence,
    uint32_t random) {
    const bool isGroup = (target.chatType == ChatType::Group);

    ProtoWriter req;
    req.nestedField(
        1,
        [&](ProtoWriter& rh) {
            if (isGroup) {
                rh.nestedField(
                    2,
                    [&](ProtoWriter& grp) {
                        grp.varintField(1, target.groupUin);
                    },
                    true);
            } else {
                rh.nestedField(
                    1,
                    [&](ProtoWriter& c2c) {
                        c2c.varintField(1, target.peerUin);
                        c2c.stringField(2, target.peerUid);
                    },
                    true);
            }
        },
        true);

    req.nestedField(
        2,
        [](ProtoWriter& ch) {
            ch.varintField(1, 1);
            ch.varintField(2, 0);
            ch.varintField(3, 0);
            ch.varintField(4, 0);
        },
        true);

    req.nestedField(
        3,
        [&](ProtoWriter& body) {
            body.nestedField(
                1,
                [&](ProtoWriter& rt) {
                    for (const auto& seg : segments) {
                        auto encodedElems = encodeSegmentElems(seg, isGroup);
                        for (const auto& elemBytes : encodedElems) {
                            rt.messageField(2, elemBytes);
                        }
                    }
                },
                true);
        },
        true);

    req.varintField(4, clientSequence);
    req.varintField(5, random);
    return req.take();
}

std::expected<SendMessageResult, std::string> parseSendMsgResponse(std::span<const uint8_t> payload) {
    if (payload.empty()) {
        return std::unexpected("Empty PbSendMsgResp payload");
    }

    SendMessageResult resp;
    parseProtoLoop(payload, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::Varint) {
            (void)reader.readI32(resp.result);
        } else if (field == 2 && wt == Wire::LengthDelimited) {
            (void)reader.readString(resp.errorMessage);
        } else if (field == 3 && wt == Wire::Varint) {
            (void)reader.readU64(resp.timestamp);
        } else if (field == 10 && wt == Wire::Varint) {
            (void)reader.readU32(resp.messageInfoFlag);
        } else if (field == 11 && wt == Wire::Varint) {
            (void)reader.readU64(resp.sequence);
        } else if (field == 14 && wt == Wire::Varint) {
            (void)reader.readU64(resp.clientSequence);
        } else {
            (void)reader.skipField(wt);
        }
    });

    if (resp.sequence == 0 && resp.clientSequence != 0) {
        resp.sequence = resp.clientSequence;
    } else if (resp.clientSequence == 0 && resp.sequence != 0) {
        resp.clientSequence = resp.sequence;
    }
    return resp;
}

std::expected<BotMessage, std::string> parseCommonMessage(
    std::span<const uint8_t> commonMessagePayload,
    uint64_t selfUin) {
    if (commonMessagePayload.empty()) {
        return std::unexpected("Empty CommonMessage payload");
    }
    return parseCommonMessageInternal(commonMessagePayload, selfUin);
}

std::vector<uint8_t> buildSsoPushAckRequest(std::span<const uint8_t> pushToken) {
    ProtoWriter writer;
    writer.bytesField(1, pushToken);
    return writer.take();
}

std::expected<PushEvent, std::string> parseMsgPush(
    std::span<const uint8_t> msgPushPayload,
    uint64_t selfUin) {
    return parseMsgPushPacket(msgPushPayload, selfUin).event;
}

ParsedMsgPushPacket parseMsgPushPacket(
    std::span<const uint8_t> msgPushPayload,
    uint64_t selfUin) {
    ParsedMsgPushPacket result;
    if (msgPushPayload.empty()) {
        result.event = std::unexpected("Empty MsgPush payload");
        return result;
    }

    std::span<const uint8_t> commonMsgSpan;
    parseProtoLoop(msgPushPayload, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::LengthDelimited) {
            (void)reader.readBytes(commonMsgSpan);
        } else if (field == 3 && wt == Wire::Varint) {
            (void)reader.readU32(result.pushFlag);
        } else if (field == 4 && wt == Wire::LengthDelimited) {
            (void)reader.readBytesVec(result.pushToken);
        } else {
            (void)reader.skipField(wt);
        }
    });

    if (commonMsgSpan.empty()) {
        result.event = std::unexpected("MsgPush missing CommonMessage field 1");
        return result;
    }

    uint32_t contentType = 0;
    uint32_t contentSubType = 0;
    uint64_t fromUin = 0;
    std::string fromUid;
    std::span<const uint8_t> msgContent;

    parseProtoLoop(commonMsgSpan, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> rhSpan;
            if (!reader.readBytes(rhSpan)) {
                return;
            }
            parseProtoLoop(rhSpan, [&](ProtoReader& rhr, uint32_t rf, ProtoWireType rwt) {
                if (rf == 1 && rwt == Wire::Varint) {
                    (void)rhr.readU64(fromUin);
                } else if (rf == 2 && rwt == Wire::LengthDelimited) {
                    (void)rhr.readString(fromUid);
                } else {
                    (void)rhr.skipField(rwt);
                }
            });
        } else if (field == 2 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> chSpan;
            if (!reader.readBytes(chSpan)) {
                return;
            }
            parseProtoLoop(chSpan, [&](ProtoReader& chr, uint32_t cf, ProtoWireType cwt) {
                if (cf == 1 && cwt == Wire::Varint) {
                    (void)chr.readU32(contentType);
                } else if (cf == 2 && cwt == Wire::Varint) {
                    (void)chr.readU32(contentSubType);
                } else {
                    (void)chr.skipField(cwt);
                }
            });
        } else if (field == 3 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> bodySpan;
            if (!reader.readBytes(bodySpan)) {
                return;
            }
            parseProtoLoop(bodySpan, [&](ProtoReader& br, uint32_t bf, ProtoWireType bwt) {
                if (bf == 2 && bwt == Wire::LengthDelimited) {
                    (void)br.readBytes(msgContent);
                } else {
                    (void)br.skipField(bwt);
                }
            });
        } else {
            (void)reader.skipField(wt);
        }
    });

    result.event = [&]() -> std::expected<PushEvent, std::string> {
        if (contentType == 82 || contentType == 166 || contentType == 141) {
            return parseCommonMessageInternal(commonMsgSpan, selfUin);
        }

        if (contentType == 732) {
            return parse0x2DCNotice(contentSubType, selfUin, msgContent);
        }

        if (contentType == 33 || contentType == 34) {
            GroupMemberChangeNotice notice;
            notice.isIncrease = (contentType == 33);
            std::vector<uint8_t> opBytes;
            parseProtoLoop(msgContent, [&](ProtoReader& r, uint32_t f, ProtoWireType wt) {
                if (f == 1 && wt == Wire::Varint) {
                    (void)r.readU64(notice.groupUin);
                } else if (f == 3 && wt == Wire::LengthDelimited) {
                    (void)r.readString(notice.memberUid);
                } else if (f == 4 && wt == Wire::Varint) {
                    (void)r.readU32(notice.subType);
                } else if (f == 5 && wt == Wire::LengthDelimited) {
                    (void)r.readBytesVec(opBytes);
                } else {
                    (void)r.skipField(wt);
                }
            });
            if (!opBytes.empty()) {
                if (notice.isIncrease) {
                    notice.operatorUid = bytesToUtf8(opBytes);
                } else if (notice.subType != 130) {
                    parseProtoLoop(opBytes, [&](ProtoReader& ordr, uint32_t of, ProtoWireType owt) {
                        if (of == 1 && owt == Wire::LengthDelimited) {
                            std::span<const uint8_t> innerOp;
                            if (ordr.readBytes(innerOp)) {
                                parseProtoLoop(innerOp, [&](ProtoReader& ir, uint32_t inf, ProtoWireType iwt) {
                                    if (inf == 1 && iwt == Wire::LengthDelimited) {
                                        (void)ir.readString(notice.operatorUid);
                                    } else {
                                        (void)ir.skipField(iwt);
                                    }
                                });
                            }
                        } else {
                            (void)ordr.skipField(owt);
                        }
                    });
                }
            }
            return notice;
        }

        if (contentType == 84) {
            GroupJoinRequestNotice joinReq;
            parseProtoLoop(msgContent, [&](ProtoReader& r, uint32_t f, ProtoWireType wt) {
                if (f == 1 && wt == Wire::Varint) {
                    (void)r.readU64(joinReq.groupUin);
                } else if (f == 3 && wt == Wire::LengthDelimited) {
                    (void)r.readString(joinReq.targetUid);
                } else if (f == 5 && wt == Wire::LengthDelimited) {
                    (void)r.readString(joinReq.comment);
                } else {
                    (void)r.skipField(wt);
                }
            });
            return joinReq;
        }

        if (contentType == 525) {
            uint64_t evSubType = 0;
            std::span<const uint8_t> body;
            parseProtoLoop(msgContent, [&](ProtoReader& r, uint32_t f, ProtoWireType wt) {
                if (f == 1 && wt == Wire::Varint) {
                    (void)r.readVarint(evSubType);
                } else if (f == 2 && wt == Wire::LengthDelimited) {
                    (void)r.readBytes(body);
                } else {
                    (void)r.skipField(wt);
                }
            });
            if (evSubType == 87 && !body.empty()) {
                GroupInviteNotice invite;
                parseProtoLoop(body, [&](ProtoReader& r, uint32_t f, ProtoWireType wt) {
                    if (f == 1 && wt == Wire::LengthDelimited) {
                        std::span<const uint8_t> inner;
                        if (r.readBytes(inner)) {
                            parseProtoLoop(inner, [&](ProtoReader& ir, uint32_t inf, ProtoWireType iwt) {
                                if (inf == 1 && iwt == Wire::Varint) {
                                    (void)ir.readU64(invite.groupUin);
                                } else if (inf == 5 && iwt == Wire::LengthDelimited) {
                                    (void)ir.readString(invite.targetUid);
                                } else if (inf == 6 && iwt == Wire::LengthDelimited) {
                                    (void)ir.readString(invite.invitorUid);
                                } else {
                                    (void)ir.skipField(iwt);
                                }
                            });
                        }
                    } else {
                        (void)r.skipField(wt);
                    }
                });
                return invite;
            }
            return std::unexpected("Unsupported 0x20D subtype " + std::to_string(evSubType));
        }

        if (contentType == 528) {
            if (contentSubType == 35) {
                FriendRequestNotice req;
                req.sourceUin = fromUin;
                req.sourceUid = fromUid;
                parseProtoLoop(msgContent, [&](ProtoReader& r, uint32_t f, ProtoWireType wt) {
                    if (f == 1 && wt == Wire::LengthDelimited) {
                        std::span<const uint8_t> info;
                        if (r.readBytes(info)) {
                            parseProtoLoop(info, [&](ProtoReader& ir, uint32_t inf, ProtoWireType iwt) {
                                if (inf == 2 && iwt == Wire::LengthDelimited) {
                                    (void)ir.readString(req.sourceUid);
                                } else if (inf == 10 && iwt == Wire::LengthDelimited) {
                                    (void)ir.readString(req.message);
                                } else if (inf == 11 && iwt == Wire::LengthDelimited) {
                                    (void)ir.readString(req.source);
                                } else {
                                    (void)ir.skipField(iwt);
                                }
                            });
                        }
                    } else {
                        (void)r.skipField(wt);
                    }
                });
                return req;
            }
            if (contentSubType == 138 || contentSubType == 139) {
                FriendRecallNotice recall;
                parseProtoLoop(msgContent, [&](ProtoReader& r, uint32_t f, ProtoWireType wt) {
                    if (f == 1 && wt == Wire::LengthDelimited) {
                        std::span<const uint8_t> info;
                        if (r.readBytes(info)) {
                            parseProtoLoop(info, [&](ProtoReader& ir, uint32_t inf, ProtoWireType iwt) {
                                if (inf == 1 && iwt == Wire::LengthDelimited) {
                                    (void)ir.readString(recall.fromUid);
                                } else if (inf == 2 && iwt == Wire::LengthDelimited) {
                                    (void)ir.readString(recall.toUid);
                                } else if (inf == 13 && iwt == Wire::LengthDelimited) {
                                    std::span<const uint8_t> tipSpan;
                                    if (ir.readBytes(tipSpan)) {
                                        parseProtoLoop(tipSpan, [&](ProtoReader& tr, uint32_t tf, ProtoWireType twt) {
                                            if (tf == 2 && twt == Wire::LengthDelimited) {
                                                (void)tr.readString(recall.tip);
                                            } else {
                                                (void)tr.skipField(twt);
                                            }
                                        });
                                    }
                                } else if (inf == 20 && iwt == Wire::Varint) {
                                    (void)ir.readU64(recall.sequence);
                                } else {
                                    (void)ir.skipField(iwt);
                                }
                            });
                        }
                    } else {
                        (void)r.skipField(wt);
                    }
                });
                return recall;
            }
            return std::unexpected("Unsupported 0x210 subtype " + std::to_string(contentSubType));
        }

        return std::unexpected("Unsupported MsgPush ContentHead.Type " + std::to_string(contentType));
    }();
    return result;
}

std::vector<uint8_t> buildGetGroupMsgRequest(
    uint64_t groupUin,
    uint64_t startSequence,
    uint64_t endSequence,
    uint32_t filter) {
    ProtoWriter req;
    req.nestedField(
        1,
        [&](ProtoWriter& info) {
            info.varintField(1, groupUin);
            info.varintField(2, startSequence);
            info.varintField(3, endSequence);
        },
        true);
    req.varintField(2, filter);
    return req.take();
}

std::expected<std::vector<BotMessage>, std::string> parseGetGroupMsgResponse(
    std::span<const uint8_t> payload,
    uint64_t selfUin) {
    uint32_t outerRet = 0;
    std::string outerErr;
    std::span<const uint8_t> bodySpan;
    parseProtoLoop(payload, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::Varint) {
            (void)reader.readU32(outerRet);
        } else if (field == 2 && wt == Wire::LengthDelimited) {
            (void)reader.readString(outerErr);
        } else if (field == 3 && wt == Wire::LengthDelimited) {
            (void)reader.readBytes(bodySpan);
        } else {
            (void)reader.skipField(wt);
        }
    });
    if (outerRet != 0) {
        return std::unexpected("SsoGetGroupMsg error " + std::to_string(outerRet) + ": " + outerErr);
    }

    uint32_t bodyRet = 0;
    std::string bodyMsg;
    std::vector<BotMessage> messages;
    parseProtoLoop(bodySpan, [&](ProtoReader& br, uint32_t bf, ProtoWireType bwt) {
        if (bf == 1 && bwt == Wire::Varint) {
            (void)br.readU32(bodyRet);
        } else if (bf == 2 && bwt == Wire::LengthDelimited) {
            (void)br.readString(bodyMsg);
        } else if (bf == 6 && bwt == Wire::LengthDelimited) {
            std::span<const uint8_t> msgSpan;
            if (br.readBytes(msgSpan)) {
                messages.push_back(parseCommonMessageInternal(msgSpan, selfUin));
            }
        } else {
            (void)br.skipField(bwt);
        }
    });
    if (bodyRet != 0) {
        return std::unexpected("SsoGetGroupMsg body error " + std::to_string(bodyRet) + ": " + bodyMsg);
    }
    return messages;
}

std::vector<uint8_t> buildGetC2CMsgRequest(
    std::string_view peerUid,
    uint64_t startSequence,
    uint64_t endSequence,
    std::optional<uint64_t> peerUin) {
    ProtoWriter req;
    if (peerUin.has_value()) {
        req.varintField(1, *peerUin);
    }
    req.stringField(2, peerUid);
    req.varintField(3, startSequence);
    req.varintField(4, endSequence);
    return req.take();
}

std::expected<std::vector<BotMessage>, std::string> parseGetC2CMsgResponse(
    std::span<const uint8_t> payload,
    uint64_t selfUin) {
    uint32_t ret = 0;
    std::string errMsg;
    std::vector<BotMessage> messages;
    parseProtoLoop(payload, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 1 && wt == Wire::Varint) {
            (void)reader.readU32(ret);
        } else if (field == 2 && wt == Wire::LengthDelimited) {
            (void)reader.readString(errMsg);
        } else if (field == 7 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> msgSpan;
            if (reader.readBytes(msgSpan)) {
                messages.push_back(parseCommonMessageInternal(msgSpan, selfUin));
            }
        } else {
            (void)reader.skipField(wt);
        }
    });
    if (ret != 0) {
        return std::unexpected("SsoGetC2cMsg error " + std::to_string(ret) + ": " + errMsg);
    }
    return messages;
}

std::vector<uint8_t> buildGetRoamMsgRequest(
    std::string_view peerUid,
    uint32_t time,
    uint32_t count,
    uint32_t direction) {
    ProtoWriter req;
    req.stringField(1, peerUid);
    req.varintField(2, time);
    req.varintField(3, 0);
    req.varintField(4, count);
    req.varintField(5, direction);
    return req.take();
}

std::expected<std::vector<BotMessage>, std::string> parseGetRoamMsgResponse(
    std::span<const uint8_t> payload,
    uint64_t selfUin) {
    std::vector<BotMessage> messages;
    parseProtoLoop(payload, [&](ProtoReader& reader, uint32_t field, ProtoWireType wt) {
        if (field == 7 && wt == Wire::LengthDelimited) {
            std::span<const uint8_t> msgSpan;
            if (reader.readBytes(msgSpan)) {
                messages.push_back(parseCommonMessageInternal(msgSpan, selfUin));
            }
        } else {
            (void)reader.skipField(wt);
        }
    });
    return messages;
}

std::vector<uint8_t> buildGroupRecallMsgRequest(
    uint64_t groupUin,
    uint64_t sequence,
    uint32_t random) {
    ProtoWriter req;
    req.varintField(1, 1);
    req.varintField(2, groupUin);
    req.nestedField(
        3,
        [&](ProtoWriter& f3) {
            f3.varintField(1, sequence);
            if (random != 0) {
                f3.varintField(2, random);
            }
            f3.varintField(3, 0);
        },
        true);
    req.nestedField(
        4,
        [](ProtoWriter& f4) {
            f4.varintField(1, 0);
        },
        true);
    return req.take();
}

std::vector<uint8_t> buildC2CRecallMsgRequest(
    std::string_view targetUid,
    uint64_t sequence,
    uint32_t random,
    uint32_t timestamp,
    uint64_t clientSequence) {
    ProtoWriter req;
    req.varintField(1, 1);
    req.stringField(3, targetUid);
    req.nestedField(
        4,
        [&](ProtoWriter& info) {
            info.varintField(1, sequence);
            info.varintField(2, random);
            info.varintField(3, (0x01000000ULL << 32) | static_cast<uint64_t>(random));
            info.varintField(4, timestamp);
            info.varintField(5, 0);
            info.varintField(6, clientSequence);
        },
        true);
    req.nestedField(
        5,
        [](ProtoWriter& settings) {
            settings.boolField(1, false);
            settings.boolField(2, false);
        },
        true);
    req.boolField(6, false);
    return req.take();
}

std::vector<uint8_t> buildSetEssenceOidb(
    uint64_t groupUin,
    uint64_t sequence,
    uint32_t random,
    bool enable) {
    ProtoWriter body;
    body.varintField(1, groupUin);
    body.varintField(2, sequence);
    body.varintField(3, random);
    return encodeOidb(kCmdEssence, enable ? 1U : 2U, body.data());
}

std::expected<void, std::string> parseSetEssenceOidb(std::span<const uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "OidbSvcTrpcTcp.0xeac failed with result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }
    return {};
}

}  // namespace deepsuki::qqnt::protocol
