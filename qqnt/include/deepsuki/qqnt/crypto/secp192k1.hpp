#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>

namespace deepsuki::qqnt::crypto {

// Static login server ECDH point (secp192k1, uncompressed 49 bytes).
inline constexpr std::array<std::uint8_t, 49> kQQWtLoginServerPub = {
    0x04, 0x92, 0x8d, 0x88, 0x50, 0x67, 0x30, 0x88,
    0xb3, 0x43, 0x26, 0x4e, 0x0c, 0x6b, 0xac, 0xb8,
    0x49, 0x6d, 0x69, 0x77, 0x99, 0xf3, 0x72, 0x11,
    0xde, 0xb2, 0x5b, 0xb7, 0x39, 0x06, 0xcb, 0x08,
    0x9f, 0xea, 0x96, 0x39, 0xb4, 0xe0, 0x26, 0x04,
    0x98, 0xb5, 0x1a, 0x99, 0x2d, 0x50, 0x81, 0x3d,
    0xa8,
};

class Secp192K1 {
public:
    struct KeyPair {
        std::array<std::uint8_t, 24> privateKey{};
        std::array<std::uint8_t, 25> publicKeyCompressed{};
        std::array<std::uint8_t, 49> publicKeyUncompressed{};
    };

    static std::expected<KeyPair, std::string> generate();

    static std::expected<std::array<std::uint8_t, 25>, std::string>
        packCompressedPublic(std::span<const std::uint8_t, 24> privateKey);

    // Shared point X coordinate (24 bytes, big-endian). Accepts compressed
    // (25B) and uncompressed (49B) peer points.
    static std::expected<std::array<std::uint8_t, 24>, std::string>
        sharedX(std::span<const std::uint8_t, 24> privateKey,
                std::span<const std::uint8_t> peerPublic);

    // Derive the 16-byte key from the shared X coordinate.
    static std::expected<std::array<std::uint8_t, 16>, std::string>
        sharedKey(std::span<const std::uint8_t, 24> privateKey,
                  std::span<const std::uint8_t> peerPublic);
};

} // namespace deepsuki::qqnt::crypto
