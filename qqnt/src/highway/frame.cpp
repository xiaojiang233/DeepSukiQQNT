#include "deepsuki/qqnt/highway/frame.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/crypto/hash.hpp"

#include <algorithm>
#include <cstring>

namespace deepsuki::qqnt::highway {
namespace {

using codec::ProtoReader;
using codec::ProtoWriter;

void writeBe32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xffU));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xffU));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xffU));
    out.push_back(static_cast<std::uint8_t>(value & 0xffU));
}

bool readBe32(std::span<const std::uint8_t> data, std::size_t offset, std::uint32_t& out) {
    if (offset + 4 > data.size()) {
        return false;
    }
    out = (static_cast<std::uint32_t>(data[offset]) << 24) |
          (static_cast<std::uint32_t>(data[offset + 1]) << 16) |
          (static_cast<std::uint32_t>(data[offset + 2]) << 8) |
          static_cast<std::uint32_t>(data[offset + 3]);
    return true;
}

std::vector<std::uint8_t> encodeHead(const HighwayRequestHead& head) {
    ProtoWriter req;
    req.nestedField(
        1,
        [&](ProtoWriter& base) {
            base.varintField(1, 1);
            base.stringField(2, head.uin);
            base.stringField(3, head.command.empty() ? "PicUp.DataUp" : head.command);
            base.varintField(4, head.seq);
            base.varintField(6, head.appId);
            base.varintField(7, head.dataFlag == 0 ? 16U : head.dataFlag);
            base.varintField(8, head.commandId);
        },
        true);
    req.nestedField(
        2,
        [&](ProtoWriter& seg) {
            seg.varintField(2, head.fileSize);
            seg.varintField(3, head.dataOffset);
            seg.varintField(4, head.dataLength);
            seg.bytesField(6, head.serviceTicket);
            seg.bytesField(8, head.chunkMd5);
            seg.bytesField(9, head.fileMd5);
        },
        true);
    req.bytesField(3, head.extendInfo);
    req.varintField(4, 0);
    if (!head.loginSig.empty()) {
        req.nestedField(
            5,
            [&](ProtoWriter& login) {
                login.varintField(1, head.loginSigType == 0 ? 8U : head.loginSigType);
                login.bytesField(2, head.loginSig);
                login.varintField(3, head.loginAppId == 0 ? head.appId : head.loginAppId);
            },
            true);
    }
    return req.take();
}

} // namespace

std::vector<std::uint8_t> encodeHighwayFrame(
    const HighwayRequestHead& head,
    std::span<const std::uint8_t> chunk) {
    const auto proto = encodeHead(head);
    std::vector<std::uint8_t> out;
    out.reserve(1 + 8 + proto.size() + chunk.size() + 1);
    out.push_back(0x28);
    writeBe32(out, static_cast<std::uint32_t>(proto.size()));
    writeBe32(out, static_cast<std::uint32_t>(chunk.size()));
    out.insert(out.end(), proto.begin(), proto.end());
    out.insert(out.end(), chunk.begin(), chunk.end());
    out.push_back(0x29);
    return out;
}

std::expected<HighwayResponse, std::string> decodeHighwayFrame(std::span<const std::uint8_t> packet) {
    if (packet.size() < 10 || packet.front() != 0x28 || packet.back() != 0x29) {
        return std::unexpected(std::string("Highway frame is missing 0x28/0x29 delimiters"));
    }
    std::uint32_t headLen = 0;
    std::uint32_t bodyLen = 0;
    if (!readBe32(packet, 1, headLen) || !readBe32(packet, 5, bodyLen)) {
        return std::unexpected(std::string("Highway frame length fields are truncated"));
    }
    const std::size_t need = 9ULL + static_cast<std::size_t>(headLen) + bodyLen + 1ULL;
    if (need != packet.size()) {
        return std::unexpected(std::string("Highway frame length does not match the packet"));
    }
    const auto head = packet.subspan(9, headLen);
    HighwayResponse resp;
    resp.body.assign(packet.begin() + static_cast<std::ptrdiff_t>(9 + headLen),
                     packet.begin() + static_cast<std::ptrdiff_t>(9 + headLen + bodyLen));

    ProtoReader reader(head);
    std::uint32_t field = 0;
    std::uint32_t wt = 0;
    while (!reader.done() && reader.nextField(field, wt)) {
        if (field == 2 && wt == 2) {
            std::span<const std::uint8_t> seg;
            if (!reader.readBytes(seg)) {
                return std::unexpected(std::string("Highway response segment head is truncated"));
            }
            ProtoReader segReader(seg);
            std::uint32_t sf = 0;
            std::uint32_t swt = 0;
            while (!segReader.done() && segReader.nextField(sf, swt)) {
                if (sf == 5 && swt == 0) {
                    std::uint32_t ret = 0;
                    if (!segReader.readU32(ret)) {
                        return std::unexpected(std::string("Highway segment retcode is truncated"));
                    }
                    resp.hasSegRet = true;
                    resp.segRet = ret;
                } else if (!segReader.skipField(swt)) {
                    return std::unexpected(std::string("Highway segment head could not be skipped"));
                }
            }
        } else if (field == 3 && wt == 0) {
            if (!reader.readU32(resp.errorCode)) {
                return std::unexpected(std::string("Highway error code is truncated"));
            }
        } else if (!reader.skipField(wt)) {
            return std::unexpected(std::string("Highway response head could not be skipped"));
        }
    }
    return resp;
}

std::vector<std::vector<std::uint8_t>> buildUploadFrames(
    std::string uin,
    std::uint32_t appId,
    std::uint32_t commandId,
    std::span<const std::uint8_t> serviceTicket,
    std::span<const std::uint8_t> extendInfo,
    std::span<const std::uint8_t> loginSig,
    std::span<const std::uint8_t> file,
    std::uint32_t chunkSize) {
    if (chunkSize == 0) {
        chunkSize = 1024U * 1024U;
    }
    const auto fileMd5 = crypto::md5(file);
    std::vector<std::vector<std::uint8_t>> frames;
    std::uint32_t seq = 1;
    if (file.empty()) {
        HighwayRequestHead head;
        head.uin = std::move(uin);
        head.seq = seq;
        head.appId = appId;
        head.commandId = commandId;
        head.fileSize = 0;
        head.dataOffset = 0;
        head.dataLength = 0;
        head.serviceTicket.assign(serviceTicket.begin(), serviceTicket.end());
        head.fileMd5.assign(fileMd5.begin(), fileMd5.end());
        head.extendInfo.assign(extendInfo.begin(), extendInfo.end());
        head.loginSig.assign(loginSig.begin(), loginSig.end());
        head.loginAppId = appId;
        frames.push_back(encodeHighwayFrame(head, {}));
        return frames;
    }
    for (std::size_t offset = 0; offset < file.size(); offset += chunkSize) {
        const std::size_t n = std::min<std::size_t>(chunkSize, file.size() - offset);
        const auto chunk = file.subspan(offset, n);
        const auto chunkMd5 = crypto::md5(chunk);
        HighwayRequestHead head;
        head.uin = uin;
        head.seq = seq++;
        head.appId = appId;
        head.commandId = commandId;
        head.fileSize = file.size();
        head.dataOffset = offset;
        head.dataLength = static_cast<std::uint32_t>(n);
        head.serviceTicket.assign(serviceTicket.begin(), serviceTicket.end());
        head.chunkMd5.assign(chunkMd5.begin(), chunkMd5.end());
        head.fileMd5.assign(fileMd5.begin(), fileMd5.end());
        head.extendInfo.assign(extendInfo.begin(), extendInfo.end());
        head.loginSig.assign(loginSig.begin(), loginSig.end());
        head.loginAppId = appId;
        frames.push_back(encodeHighwayFrame(head, chunk));
    }
    return frames;
}

} // namespace deepsuki::qqnt::highway
