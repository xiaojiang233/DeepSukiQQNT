#include "deepsuki/qqnt/protocol/rich_media.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/crypto/hash.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <sstream>

namespace deepsuki::qqnt::protocol {
namespace {

using codec::ProtoReader;
using codec::ProtoWriter;

constexpr std::array<std::uint8_t, 33> kPicReserveC2C = {
    0x08, 0x00, 0x18, 0x00, 0x20, 0x00, 0x42, 0x00, 0x50, 0x00, 0x62, 0x00, 0x92, 0x01, 0x00,
    0x9A, 0x01, 0x00, 0xA2, 0x01, 0x0C, 0x08, 0x00, 0x12, 0x00, 0x18, 0x00, 0x20, 0x00, 0x28, 0x00, 0x3A, 0x00};
constexpr std::array<std::uint8_t, 33> kPicReserveGroup = {
    0x08, 0x00, 0x18, 0x00, 0x20, 0x00, 0x4A, 0x00, 0x50, 0x00, 0x62, 0x00, 0x92, 0x01, 0x00,
    0x9A, 0x01, 0x00, 0xAA, 0x01, 0x0C, 0x08, 0x00, 0x12, 0x00, 0x18, 0x00, 0x20, 0x00, 0x28, 0x00, 0x3A, 0x00};
constexpr std::array<std::uint8_t, 4> kPttReserve = {0x08, 0x00, 0x38, 0x00};
constexpr std::array<std::uint8_t, 14> kPttFlagsC2C = {
    0x9A, 0x01, 0x0B, 0xAA, 0x03, 0x08, 0x08, 0x04, 0x12, 0x04, 0x00, 0x00, 0x00, 0x00};
constexpr std::array<std::uint8_t, 10> kPttFlagsGroup = {0x9A, 0x01, 0x07, 0xAA, 0x03, 0x04, 0x08, 0x08, 0x12, 0x00};
constexpr std::array<std::uint8_t, 3> kVideoReserve = {0x80, 0x01, 0x00};

template <typename Fn>
void eachField(std::span<const std::uint8_t> data, Fn&& fn) {
    ProtoReader reader(data);
    std::uint32_t field = 0;
    std::uint32_t wt = 0;
    while (!reader.done() && reader.nextField(field, wt)) {
        fn(reader, field, wt);
    }
}

std::string ipv4FromQq(std::uint32_t raw) {
    return std::to_string(raw & 0xffU) + "." + std::to_string((raw >> 8) & 0xffU) + "." +
           std::to_string((raw >> 16) & 0xffU) + "." + std::to_string((raw >> 24) & 0xffU);
}

std::uint32_t be32(std::span<const std::uint8_t> b, std::size_t off) {
    return (static_cast<std::uint32_t>(b[off]) << 24) | (static_cast<std::uint32_t>(b[off + 1]) << 16) |
           (static_cast<std::uint32_t>(b[off + 2]) << 8) | static_cast<std::uint32_t>(b[off + 3]);
}

std::uint32_t le16(std::span<const std::uint8_t> b, std::size_t off) {
    return static_cast<std::uint32_t>(b[off]) | (static_cast<std::uint32_t>(b[off + 1]) << 8);
}

bool startsWith(std::span<const std::uint8_t> data, std::string_view text) {
    if (data.size() < text.size()) {
        return false;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (data[i] != static_cast<std::uint8_t>(text[i])) {
            return false;
        }
    }
    return true;
}

std::uint32_t silkSeconds(std::span<const std::uint8_t> payload) {
    std::size_t pos = 0;
    if (!payload.empty() && payload[0] == 0x02) {
        ++pos;
    }
    constexpr std::string_view kHeader = "#!SILK_V3";
    if (!startsWith(payload.subspan(pos), kHeader)) {
        return 0;
    }
    pos += kHeader.size();
    if (pos < payload.size() && payload[pos] == '\n') {
        ++pos;
    }
    std::uint32_t frames = 0;
    while (pos + 2 <= payload.size() && frames < 100000) {
        const std::uint32_t len = (static_cast<std::uint32_t>(payload[pos]) << 8) | payload[pos + 1];
        pos += 2;
        if (len == 0 || pos + len > payload.size()) {
            break;
        }
        pos += len;
        ++frames;
    }
    if (frames == 0) {
        return 1;
    }
    return std::max<std::uint32_t>(1, (frames * 20U + 999U) / 1000U);
}

void fillHashes(RichMediaFile& file) {
    const auto md5 = crypto::md5(file.bytes);
    const auto sha = crypto::sha1(file.bytes);
    file.md5Hex = upperHex(md5);
    file.sha1Hex = upperHex(sha);
}

std::vector<std::uint8_t> picReserve(bool isGroup, std::uint32_t subType) {
    auto bytes = isGroup ? std::vector<std::uint8_t>(kPicReserveGroup.begin(), kPicReserveGroup.end())
                         : std::vector<std::uint8_t>(kPicReserveC2C.begin(), kPicReserveC2C.end());
    if (bytes.size() > 1 && subType < 128) {
        bytes[1] = static_cast<std::uint8_t>(subType);
    }
    return bytes;
}

void writeFileInfo(ProtoWriter& info, const RichMediaFile& file) {
    info.varintField(1, static_cast<std::uint32_t>(std::min<std::uint64_t>(file.bytes.size(), 0xffffffffULL)));
    info.stringField(2, file.md5Hex);
    info.stringField(3, file.sha1Hex);
    info.stringField(4, file.fileName);
    info.nestedField(
        5,
        [&](ProtoWriter& type) {
            type.varintField(1, file.typeCode);
            if (file.picFormat != 0) {
                type.varintField(2, file.picFormat);
            }
            if (file.typeCode == 3) {
                type.varintField(4, 1);
            }
        },
        true);
    info.varintFieldIfNonZero(6, file.width);
    info.varintFieldIfNonZero(7, file.height);
    info.varintFieldIfNonZero(8, file.durationSeconds);
    if (file.typeCode == 1) {
        info.varintField(9, 1);
    }
}

void writeScene(ProtoWriter& head, RichMediaKind kind, bool isGroup, std::uint64_t groupUin, std::string_view targetUid, std::uint32_t command) {
    head.nestedField(
        1,
        [&](ProtoWriter& common) {
            common.varintField(1, 1);
            common.varintField(2, command);
        },
        true);
    head.nestedField(
        2,
        [&](ProtoWriter& scene) {
            scene.varintField(101, 2);
            scene.varintField(102, static_cast<std::uint32_t>(kind));
            if (isGroup) {
                scene.varintField(200, 2);
                scene.nestedField(
                    202,
                    [&](ProtoWriter& group) { group.varintField(1, groupUin); },
                    true);
            } else {
                scene.varintField(200, 1);
                scene.nestedField(
                    201,
                    [&](ProtoWriter& c2c) {
                        c2c.varintField(1, 2);
                        c2c.stringField(2, targetUid);
                    },
                    true);
            }
        },
        true);
    head.nestedField(
        3,
        [](ProtoWriter& client) { client.varintField(1, 2); },
        true);
}

void writeExt(ProtoWriter& ext, RichMediaKind kind, bool isGroup, std::uint32_t subType, std::string_view summary) {
    if (kind == RichMediaKind::Image) {
        const auto reserve = picReserve(isGroup, subType);
        ext.nestedField(
            1,
            [&](ProtoWriter& pic) {
                pic.varintField(1, subType);
                if (!summary.empty()) {
                    pic.stringField(2, summary);
                }
                pic.bytesField(isGroup ? 12 : 11, reserve);
            },
            true);
        ext.nestedField(
            2,
            [](ProtoWriter& video) { video.bytesField(3, {}); },
            true);
        ext.nestedField(
            3,
            [](ProtoWriter& ptt) {
                ptt.messageField(5, {});
                ptt.messageField(12, {});
                ptt.messageField(13, {});
            },
            true);
    } else if (kind == RichMediaKind::Record) {
        ext.nestedField(
            1,
            [](ProtoWriter& pic) { pic.stringFieldAlways(2, ""); },
            true);
        ext.nestedField(
            2,
            [](ProtoWriter& video) { video.messageField(3, {}); },
            true);
        ext.nestedField(
            3,
            [&](ProtoWriter& ptt) {
                if (isGroup) {
                    ptt.messageField(5, {});
                    ptt.bytesField(12, kPttReserve);
                    ptt.bytesField(13, kPttFlagsGroup);
                } else {
                    ptt.bytesField(5, kPttReserve);
                    ptt.messageField(12, {});
                    ptt.bytesField(13, kPttFlagsC2C);
                }
            },
            true);
    } else {
        ext.nestedField(
            1,
            [](ProtoWriter& pic) {
                pic.varintField(1, 0);
                pic.stringFieldAlways(2, "");
            },
            true);
        ext.nestedField(
            2,
            [](ProtoWriter& video) { video.bytesField(3, kVideoReserve); },
            true);
        ext.nestedField(
            3,
            [](ProtoWriter& ptt) {
                ptt.messageField(5, {});
                ptt.messageField(12, {});
                ptt.messageField(13, {});
            },
            true);
    }
}

std::vector<std::string> readIpv4List(std::span<const std::uint8_t> upload, std::uint32_t listField) {
    std::vector<std::string> urls;
    eachField(upload, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == listField && wt == 2) {
            std::span<const std::uint8_t> ipSpan;
            if (!reader.readBytes(ipSpan)) {
                return;
            }
            std::uint32_t ip = 0;
            std::uint32_t port = 80;
            eachField(ipSpan, [&](ProtoReader& ir, std::uint32_t f, std::uint32_t w) {
                if (f == 1 && w == 0) {
                    (void)ir.readU32(ip);
                } else if (f == 2 && w == 0) {
                    (void)ir.readU32(port);
                } else {
                    (void)ir.skipField(w);
                }
            });
            if (ip != 0 && port != 0) {
                urls.push_back("http://" + ipv4FromQq(ip) + ":" + std::to_string(port) + "/");
            }
        } else {
            (void)reader.skipField(wt);
        }
    });
    return urls;
}

} // namespace

std::string upperHex(std::span<const std::uint8_t> bytes) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out(bytes.size() * 2, '0');
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        out[i * 2] = kHex[bytes[i] >> 4];
        out[i * 2 + 1] = kHex[bytes[i] & 0x0f];
    }
    return out;
}

std::expected<std::vector<std::uint8_t>, std::string> parseHex(std::string_view hex) {
    if ((hex.size() % 2) != 0) {
        return std::unexpected(std::string("hex length must be even"));
    }
    std::vector<std::uint8_t> out;
    out.reserve(hex.size() / 2);
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = nibble(hex[i]);
        const int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            return std::unexpected(std::string("hex contains a non-hex digit"));
        }
        out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    }
    return out;
}

std::string oidbTrpcCommand(std::uint32_t command, std::uint32_t service) {
    std::ostringstream os;
    os << "OidbSvcTrpcTcp.0x" << std::hex << command << "_" << std::dec << service;
    return os.str();
}

std::uint32_t richUploadCommand(RichMediaKind kind, bool isGroup) noexcept {
    switch (kind) {
        case RichMediaKind::Image: return isGroup ? 0x11c4U : 0x11c5U;
        case RichMediaKind::Record: return isGroup ? 0x126eU : 0x126dU;
        case RichMediaKind::Video: return isGroup ? 0x11eaU : 0x11e9U;
    }
    return 0;
}

std::uint32_t richDownloadCommand(RichMediaKind kind, bool isGroup) noexcept {
    return richUploadCommand(kind, isGroup);
}

std::uint32_t richHighwayCommandId(RichMediaKind kind, bool isGroup, bool thumbnail) noexcept {
    switch (kind) {
        case RichMediaKind::Image: return isGroup ? 1004U : 1003U;
        case RichMediaKind::Record: return isGroup ? 1008U : 1007U;
        case RichMediaKind::Video:
            if (thumbnail) return isGroup ? 1006U : 1002U;
            return isGroup ? 1005U : 1001U;
    }
    return 0;
}

std::expected<ImageProbe, std::string> probeImage(std::span<const std::uint8_t> bytes) {
    ImageProbe probe;
    if (bytes.size() >= 24 && bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G') {
        probe.format = 1001;
        probe.extension = "png";
        probe.width = be32(bytes, 16);
        probe.height = be32(bytes, 20);
        return probe;
    }
    if (bytes.size() >= 6 && bytes[0] == 'G' && bytes[1] == 'I' && bytes[2] == 'F') {
        probe.format = 2000;
        probe.extension = "gif";
        probe.width = le16(bytes, 6);
        probe.height = le16(bytes, 8);
        return probe;
    }
    if (bytes.size() >= 26 && bytes[0] == 'B' && bytes[1] == 'M') {
        probe.format = 1005;
        probe.extension = "bmp";
        probe.width = le16(bytes, 18);
        probe.height = le16(bytes, 22);
        return probe;
    }
    if (bytes.size() >= 4 && bytes[0] == 0xff && bytes[1] == 0xd8) {
        probe.format = 1000;
        probe.extension = "jpg";
        std::size_t pos = 2;
        while (pos + 8 < bytes.size()) {
            if (bytes[pos] != 0xff) {
                break;
            }
            while (pos < bytes.size() && bytes[pos] == 0xff) {
                ++pos;
            }
            if (pos >= bytes.size()) {
                break;
            }
            const std::uint8_t marker = bytes[pos++];
            if (marker == 0xd9 || marker == 0xda) {
                break;
            }
            if (pos + 1 >= bytes.size()) {
                break;
            }
            const std::uint32_t segLen = (static_cast<std::uint32_t>(bytes[pos]) << 8) | bytes[pos + 1];
            if (segLen < 2 || pos + segLen > bytes.size()) {
                break;
            }
            if ((marker >= 0xc0 && marker <= 0xc3) || (marker >= 0xc5 && marker <= 0xc7) ||
                (marker >= 0xc9 && marker <= 0xcb) || (marker >= 0xcd && marker <= 0xcf)) {
                probe.height = (static_cast<std::uint32_t>(bytes[pos + 3]) << 8) | bytes[pos + 4];
                probe.width = (static_cast<std::uint32_t>(bytes[pos + 5]) << 8) | bytes[pos + 6];
                return probe;
            }
            pos += segLen;
        }
        return probe;
    }
    return std::unexpected(std::string("unsupported image container; expected png, jpeg, gif, or bmp"));
}

std::expected<AudioProbe, std::string> probeAudio(std::span<const std::uint8_t> bytes) {
    AudioProbe probe;
    std::span<const std::uint8_t> body = bytes;
    if (!bytes.empty() && bytes[0] == 0x02) {
        body = bytes.subspan(1);
    }
    if (startsWith(body, "#!SILK_V3")) {
        probe.silk = true;
        probe.extension = "silk";
        probe.durationSeconds = silkSeconds(bytes);
        return probe;
    }
    if (startsWith(bytes, "#!AMR")) {
        probe.amr = true;
        probe.extension = "amr";
        probe.durationSeconds = 1;
        return probe;
    }
    return std::unexpected(
        std::string("record must already be SILK or AMR; external transcoding is required and was not performed"));
}

RichMediaFile describeImage(std::vector<std::uint8_t> bytes, std::string fileName) {
    RichMediaFile file;
    file.bytes = std::move(bytes);
    file.typeCode = 1;
    if (auto probed = probeImage(file.bytes); probed.has_value()) {
        file.picFormat = probed->format == 0 ? 1000 : probed->format;
        file.width = probed->width;
        file.height = probed->height;
        if (fileName.empty()) {
            file.fileName = "image." + probed->extension;
        }
    } else {
        file.picFormat = 1000;
        if (fileName.empty()) {
            file.fileName = "image.jpg";
        }
    }
    if (!fileName.empty()) {
        file.fileName = std::move(fileName);
    }
    fillHashes(file);
    if (file.fileName.find('.') == std::string::npos) {
        file.fileName += ".jpg";
    }
    return file;
}

std::expected<RichMediaFile, std::string> describeRecord(std::vector<std::uint8_t> bytes, std::string fileName) {
    auto probed = probeAudio(bytes);
    if (!probed.has_value()) {
        return std::unexpected(probed.error());
    }
    RichMediaFile file;
    file.bytes = std::move(bytes);
    file.typeCode = 3;
    file.durationSeconds = probed->durationSeconds;
    file.fileName = fileName.empty() ? ("voice." + probed->extension) : std::move(fileName);
    fillHashes(file);
    return file;
}

RichMediaFile describeVideo(std::vector<std::uint8_t> bytes, std::string fileName, std::uint32_t durationSeconds) {
    RichMediaFile file;
    file.bytes = std::move(bytes);
    file.typeCode = 2;
    file.durationSeconds = durationSeconds;
    file.fileName = fileName.empty() ? "video.mp4" : std::move(fileName);
    fillHashes(file);
    return file;
}

std::vector<std::uint8_t> buildRichUploadOidb(
    RichMediaKind kind,
    bool isGroup,
    std::uint64_t groupUin,
    std::string_view targetUid,
    const RichMediaFile& file,
    const RichMediaFile* thumbnail,
    std::uint32_t subType,
    std::string_view summary,
    std::uint64_t clientRandom) {
    ProtoWriter body;
    body.nestedField(
        1,
        [&](ProtoWriter& head) { writeScene(head, kind, isGroup, groupUin, targetUid, 100); },
        true);
    body.nestedField(
        2,
        [&](ProtoWriter& upload) {
            upload.nestedField(
                1,
                [&](ProtoWriter& info) {
                    info.nestedField(1, [&](ProtoWriter& fi) { writeFileInfo(fi, file); }, true);
                    info.varintField(2, 0);
                },
                true);
            if (thumbnail != nullptr) {
                upload.nestedField(
                    1,
                    [&](ProtoWriter& info) {
                        info.nestedField(1, [&](ProtoWriter& fi) { writeFileInfo(fi, *thumbnail); }, true);
                        info.varintField(2, 100);
                    },
                    true);
            }
            upload.boolField(2, true);
            upload.boolField(3, false);
            upload.varintField(4, clientRandom);
            upload.varintField(5, isGroup ? 2U : 1U);
            upload.nestedField(
                6,
                [&](ProtoWriter& ext) { writeExt(ext, kind, isGroup, subType, summary); },
                true);
            upload.varintField(7, 10);
            upload.boolField(8, false);
        },
        true);
    return encodeOidb(richUploadCommand(kind, isGroup), 100, body.data());
}

std::expected<RichUploadResponse, std::string> parseRichUploadOidb(std::span<const std::uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected(
            "NTV2 upload OIDB result " + std::to_string(oidb->result) +
            (oidb->message.empty() ? "" : ": " + oidb->message));
    }
    RichUploadResponse out;
    std::span<const std::uint8_t> upload;
    eachField(oidb->body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 1 && wt == 2) {
            std::span<const std::uint8_t> head;
            if (!reader.readBytes(head)) {
                return;
            }
            eachField(head, [&](ProtoReader& hr, std::uint32_t hf, std::uint32_t hwt) {
                if (hf == 2 && hwt == 0) {
                    (void)hr.readI32(out.retCode);
                } else if (hf == 3 && hwt == 2) {
                    (void)hr.readString(out.message);
                } else {
                    (void)hr.skipField(hwt);
                }
            });
        } else if (field == 2 && wt == 2) {
            (void)reader.readBytes(upload);
        } else {
            (void)reader.skipField(wt);
        }
    });
    if (out.retCode != 0) {
        return std::unexpected("NTV2 upload rejected (" + std::to_string(out.retCode) + "): " + out.message);
    }
    eachField(upload, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 1 && wt == 2) {
            (void)reader.readString(out.uKey);
        } else if (field == 6 && wt == 2) {
            (void)reader.readBytesVec(out.msgInfo);
        } else if (field == 8 && wt == 2) {
            (void)reader.readBytesVec(out.compatInner);
        } else if (field == 10 && wt == 2) {
            std::span<const std::uint8_t> sub;
            if (!reader.readBytes(sub)) {
                return;
            }
            eachField(sub, [&](ProtoReader& sr, std::uint32_t sf, std::uint32_t swt) {
                if (sf == 2 && swt == 2) {
                    (void)sr.readString(out.subUKey);
                } else {
                    (void)sr.skipField(swt);
                }
            });
            out.subHttpUrls = readIpv4List(sub, 4);
        } else {
            (void)reader.skipField(wt);
        }
    });
    out.httpUrls = readIpv4List(upload, 3);
    eachField(out.msgInfo, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field != 1 || wt != 2 || !out.fileUuid.empty()) {
            (void)reader.skipField(wt);
            return;
        }
        std::span<const std::uint8_t> body;
        if (!reader.readBytes(body)) {
            return;
        }
        eachField(body, [&](ProtoReader& br, std::uint32_t bf, std::uint32_t bwt) {
            if (bf == 1 && bwt == 2) {
                std::span<const std::uint8_t> index;
                if (!br.readBytes(index)) {
                    return;
                }
                eachField(index, [&](ProtoReader& ir, std::uint32_t inf, std::uint32_t iwt) {
                    if (inf == 1 && iwt == 2) {
                        std::span<const std::uint8_t> info;
                        if (!ir.readBytes(info)) {
                            return;
                        }
                        eachField(info, [&](ProtoReader& fr, std::uint32_t ff, std::uint32_t fwt) {
                            if (ff == 3 && fwt == 2 && out.fileSha1Hex.empty()) {
                                (void)fr.readString(out.fileSha1Hex);
                            } else {
                                (void)fr.skipField(fwt);
                            }
                        });
                    } else if (inf == 2 && iwt == 2) {
                        (void)ir.readString(out.fileUuid);
                    } else {
                        (void)ir.skipField(iwt);
                    }
                });
            } else {
                (void)br.skipField(bwt);
            }
        });
    });
    out.fileExists = out.uKey.empty();
    return out;
}

std::vector<std::uint8_t> buildRichDownloadOidb(
    RichMediaKind kind,
    bool isGroup,
    std::string_view selfUid,
    std::string_view fileUuid,
    std::string_view md5Hex,
    std::string_view sha1Hex,
    std::string_view fileName,
    std::uint32_t fileSize,
    std::uint32_t storeId,
    std::uint32_t subType) {
    ProtoWriter body;
    body.nestedField(
        1,
        [&](ProtoWriter& head) {
            head.nestedField(
                1,
                [](ProtoWriter& common) {
                    common.varintField(1, 1);
                    common.varintField(2, 200);
                },
                true);
            head.nestedField(
                2,
                [&](ProtoWriter& scene) {
                    scene.varintField(101, 2);
                    scene.varintField(102, static_cast<std::uint32_t>(kind));
                    scene.varintField(200, isGroup ? 2U : 1U);
                    if (isGroup) {
                        scene.nestedField(202, [](ProtoWriter&) {}, true);
                    } else {
                        scene.nestedField(
                            201,
                            [&](ProtoWriter& c2c) {
                                c2c.varintField(1, 2);
                                c2c.stringField(2, selfUid);
                            },
                            true);
                    }
                },
                true);
            head.nestedField(
                3,
                [](ProtoWriter& client) { client.varintField(1, 2); },
                true);
        },
        true);
    body.nestedField(
        3,
        [&](ProtoWriter& download) {
            download.nestedField(
                1,
                [&](ProtoWriter& node) {
                    node.nestedField(
                        1,
                        [&](ProtoWriter& info) {
                            info.varintFieldIfNonZero(1, fileSize);
                            info.stringField(2, md5Hex);
                            info.stringField(3, sha1Hex);
                            info.stringField(4, fileName);
                        },
                        true);
                    node.stringField(2, fileUuid);
                    node.varintField(3, storeId == 0 ? 1U : storeId);
                    node.varintFieldIfNonZero(6, subType);
                },
                true);
        },
        true);
    return encodeOidb(richDownloadCommand(kind, isGroup), 200, body.data());
}

std::vector<std::uint8_t> buildFetchRKeyOidb() {
    ProtoWriter body;
    body.nestedField(
        1,
        [](ProtoWriter& head) {
            head.nestedField(
                1,
                [](ProtoWriter& common) {
                    common.varintField(1, 1);
                    common.varintField(2, 202);
                },
                true);
            head.nestedField(
                2,
                [](ProtoWriter& scene) {
                    scene.varintField(101, 2);
                    scene.varintField(102, 1);
                    scene.varintField(200, 0);
                },
                true);
            head.nestedField(
                3,
                [](ProtoWriter& client) { client.varintField(1, 2); },
                true);
        },
        true);
    body.nestedField(
        4,
        [](ProtoWriter& rkey) {
            rkey.varintField(1, 10);
            rkey.varintField(1, 20);
            rkey.varintField(1, 2);
        },
        true);
    return encodeOidb(0x9067, 202, body.data());
}

static std::string queryEscape(std::string_view value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(value.size());
    for (const unsigned char ch : value) {
        const bool unreserved =
            (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.' || ch == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%');
            out.push_back(kHex[ch >> 4]);
            out.push_back(kHex[ch & 0x0FU]);
        }
    }
    return out;
}

std::string ntImageDownloadUrl(std::string_view fileId, std::string_view rkey, bool isGroup) {
    if (fileId.empty() || rkey.empty()) {
        return {};
    }
    if (fileId.starts_with("http://") || fileId.starts_with("https://")) {
        return std::string(fileId);
    }
    if (rkey.starts_with("&rkey=")) {
        rkey.remove_prefix(6);
    } else if (rkey.starts_with("rkey=")) {
        rkey.remove_prefix(5);
    }
    std::string url = "https://multimedia.nt.qq.com.cn/download?appid=";
    url += isGroup ? "1407" : "1406";
    url += "&fileid=";
    url += queryEscape(fileId);
    url += "&rkey=";
    url += queryEscape(rkey);
    return url;
}

std::expected<std::vector<RKeyEntry>, std::string> parseFetchRKeyOidb(std::span<const std::uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected("OidbSvcTrpcTcp.0x9067_202 failed with result " + std::to_string(oidb->result));
    }
    std::vector<RKeyEntry> keys;
    eachField(oidb->body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field != 4 || wt != 2) {
            (void)reader.skipField(wt);
            return;
        }
        std::span<const std::uint8_t> download;
        if (!reader.readBytes(download)) {
            return;
        }
        eachField(download, [&](ProtoReader& dr, std::uint32_t df, std::uint32_t dwt) {
            if (df != 1 || dwt != 2) {
                (void)dr.skipField(dwt);
                return;
            }
            std::span<const std::uint8_t> info;
            if (!dr.readBytes(info)) {
                return;
            }
            RKeyEntry entry;
            eachField(info, [&](ProtoReader& ir, std::uint32_t inf, std::uint32_t iwt) {
                if (inf == 1 && iwt == 2) {
                    (void)ir.readString(entry.rkey);
                } else if (inf == 2 && iwt == 0) {
                    (void)ir.readU64(entry.ttlSeconds);
                } else if (inf == 3 && iwt == 0) {
                    (void)ir.readU32(entry.storeId);
                } else if (inf == 4 && iwt == 0) {
                    (void)ir.readU32(entry.createTime);
                } else if (inf == 5 && iwt == 0) {
                    (void)ir.readU32(entry.type);
                } else {
                    (void)ir.skipField(iwt);
                }
            });
            keys.push_back(std::move(entry));
        });
    });
    return keys;
}

std::expected<DownloadUrl, std::string> parseRichDownloadOidb(std::span<const std::uint8_t> oidbPayload) {
    auto oidb = decodeOidb(oidbPayload);
    if (!oidb.has_value()) {
        return std::unexpected(oidb.error());
    }
    if (oidb->result != 0) {
        return std::unexpected("NTV2 download OIDB result " + std::to_string(oidb->result));
    }
    DownloadUrl out;
    std::string domain;
    std::string path;
    eachField(oidb->body, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field != 3 || wt != 2) {
            (void)reader.skipField(wt);
            return;
        }
        std::span<const std::uint8_t> download;
        if (!reader.readBytes(download)) {
            return;
        }
        eachField(download, [&](ProtoReader& dr, std::uint32_t df, std::uint32_t dwt) {
            if (df == 1 && dwt == 2) {
                (void)dr.readString(out.rKeyParam);
            } else if (df == 2 && dwt == 0) {
                (void)dr.readU32(out.ttlSeconds);
            } else if (df == 3 && dwt == 2) {
                std::span<const std::uint8_t> info;
                if (!dr.readBytes(info)) {
                    return;
                }
                eachField(info, [&](ProtoReader& ir, std::uint32_t inf, std::uint32_t iwt) {
                    if (inf == 1 && iwt == 2) {
                        (void)ir.readString(domain);
                    } else if (inf == 2 && iwt == 2) {
                        (void)ir.readString(path);
                    } else {
                        (void)ir.skipField(iwt);
                    }
                });
            } else {
                (void)dr.skipField(dwt);
            }
        });
    });
    if (domain.empty() || path.empty()) {
        return std::unexpected(std::string("NTV2 download response did not include a URL"));
    }
    out.url = "https://" + domain + path + out.rKeyParam;
    return out;
}

std::vector<std::uint8_t> buildNtv2HighwayExt(
    std::string_view fileUuid,
    std::string_view uKey,
    std::string_view sha1Hex,
    const std::vector<std::string>& httpUrls,
    std::span<const std::uint8_t> msgInfo) {
    ProtoWriter ext;
    ext.stringField(1, fileUuid);
    ext.stringField(2, uKey);
    if (!httpUrls.empty()) {
        ext.nestedField(
            5,
            [&](ProtoWriter& network) {
                for (const auto& url : httpUrls) {
                    std::string host = url;
                    std::uint32_t port = 80;
                    if (host.rfind("http://", 0) == 0) {
                        host.erase(0, 7);
                    }
                    const auto slash = host.find('/');
                    if (slash != std::string::npos) {
                        host.erase(slash);
                    }
                    const auto colon = host.rfind(':');
                    if (colon != std::string::npos) {
                        try {
                            port = static_cast<std::uint32_t>(std::stoul(host.substr(colon + 1)));
                        } catch (...) {
                            port = 80;
                        }
                        host.erase(colon);
                    }
                    network.nestedField(
                        1,
                        [&](ProtoWriter& ip) {
                            ip.nestedField(
                                1,
                                [&](ProtoWriter& domain) {
                                    domain.boolField(1, true);
                                    domain.stringField(2, host);
                                },
                                true);
                            ip.varintField(2, port);
                        },
                        true);
                }
            },
            true);
    }
    eachField(msgInfo, [&](ProtoReader& reader, std::uint32_t field, std::uint32_t wt) {
        if (field == 1 && wt == 2) {
            std::span<const std::uint8_t> body;
            if (reader.readBytes(body)) {
                ext.messageField(6, body);
            }
        } else {
            (void)reader.skipField(wt);
        }
    });
    ext.varintField(10, 1024U * 1024U);
    if (!sha1Hex.empty()) {
        auto sha = parseHex(sha1Hex);
        if (sha.has_value()) {
            ext.nestedField(
                11,
                [&](ProtoWriter& hash) { hash.bytesField(1, *sha); },
                true);
        }
    }
    return ext.take();
}

std::vector<std::vector<std::uint8_t>> buildNtv2MessageElems(
    bool isGroup,
    RichMediaKind kind,
    std::span<const std::uint8_t> compatInner,
    std::span<const std::uint8_t> msgInfo) {
    std::vector<std::vector<std::uint8_t>> elems;
    if (!compatInner.empty()) {
        ProtoWriter compat;
        compat.bytesField(isGroup ? 8 : 4, compatInner);
        elems.push_back(compat.take());
    }
    std::uint32_t business = 10;
    if (kind == RichMediaKind::Image) {
        business = isGroup ? 20U : 10U;
    } else if (kind == RichMediaKind::Record) {
        business = isGroup ? 22U : 12U;
    } else {
        business = isGroup ? 21U : 11U;
    }
    ProtoWriter elem;
    elem.nestedField(
        53,
        [&](ProtoWriter& common) {
            common.varintField(1, 48);
            common.bytesField(2, msgInfo);
            common.varintField(3, business);
        },
        true);
    elems.push_back(elem.take());
    return elems;
}

} // namespace deepsuki::qqnt::protocol
