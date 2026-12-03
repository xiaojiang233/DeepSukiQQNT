#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace deepsuki::qqnt::crypto {

// QQ TEA v2 schedule: 16 rounds, big-endian, XOR-feedback chaining.
inline constexpr std::array<std::uint32_t, 16> kTeaDeltas = {
    0x9E3779B9U, 0x3C6EF372U, 0xDAA66D2BU, 0x78DDE6E4U,
    0x1715609DU, 0xB54CDA56U, 0x5384540FU, 0xF1BBCDC8U,
    0x8FF34781U, 0x2E2AC13AU, 0xCC623AF3U, 0x6A99B4ACU,
    0x08D12E65U, 0xA708A81EU, 0x454021D7U, 0xE3779B90U,
};

inline constexpr std::array<std::uint8_t, 16> kZeroTeaKey{};

// Padding bytes are random unless `pad` is supplied (tests pin it).
std::vector<std::uint8_t> teaEncrypt(std::span<const std::uint8_t> data,
                                     std::span<const std::uint8_t, 16> key,
                                     std::span<const std::uint8_t> pad = {});
std::vector<std::uint8_t> teaDecrypt(std::span<const std::uint8_t> data,
                                     std::span<const std::uint8_t, 16> key);

} // namespace deepsuki::qqnt::crypto
