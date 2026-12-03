#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace deepsuki::qqnt::highway {

// BDH body used by QQ Highway HTTP upload:
// 0x28 | headLen u32be | bodyLen u32be | ReqDataHighwayHead | chunk | 0x29
struct HighwayRequestHead {
    std::string uin;
    std::string command{"PicUp.DataUp"};
    std::uint32_t seq{0};
    std::uint32_t appId{0};
    std::uint32_t dataFlag{16};
    std::uint32_t commandId{0};
    std::uint64_t fileSize{0};
    std::uint64_t dataOffset{0};
    std::uint32_t dataLength{0};
    std::vector<std::uint8_t> serviceTicket;
    std::vector<std::uint8_t> chunkMd5;
    std::vector<std::uint8_t> fileMd5;
    std::vector<std::uint8_t> extendInfo;
    std::uint32_t loginSigType{8};
    std::vector<std::uint8_t> loginSig;
    std::uint32_t loginAppId{0};
};

struct HighwayResponse {
    std::uint32_t errorCode{0};
    bool hasSegRet{false};
    std::uint32_t segRet{0};
    std::vector<std::uint8_t> body;
};

[[nodiscard]] std::vector<std::uint8_t> encodeHighwayFrame(
    const HighwayRequestHead& head,
    std::span<const std::uint8_t> chunk);

[[nodiscard]] std::expected<HighwayResponse, std::string> decodeHighwayFrame(
    std::span<const std::uint8_t> packet);

// Splits `file` into PicUp.DataUp frames. `loginSig` is copied into each frame
// and is not logged. Callers that hold A2 must cleanse their own copies.
[[nodiscard]] std::vector<std::vector<std::uint8_t>> buildUploadFrames(
    std::string uin,
    std::uint32_t appId,
    std::uint32_t commandId,
    std::span<const std::uint8_t> serviceTicket,
    std::span<const std::uint8_t> extendInfo,
    std::span<const std::uint8_t> loginSig,
    std::span<const std::uint8_t> file,
    std::uint32_t chunkSize = 1024U * 1024U);

} // namespace deepsuki::qqnt::highway
