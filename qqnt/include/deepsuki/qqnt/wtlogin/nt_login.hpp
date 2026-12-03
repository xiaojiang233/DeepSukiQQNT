#pragma once

#include "deepsuki/qqnt/platform/profile.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::wtlogin {

struct P256KeyPair {
    std::array<uint8_t, 32> privateScalar{};
    std::array<uint8_t, 65> publicUncompressed{};  // 0x04 || X(32) || Y(32)
};

// Clean-room OpenSSL prime256v1 (P-256) ECDH and AES-256-GCM ([12B IV][cipher][16B tag])
[[nodiscard]] std::expected<P256KeyPair, std::string> generateP256KeyPair();
[[nodiscard]] std::expected<std::array<uint8_t, 32>, std::string> deriveP256SharedSecret(
    const P256KeyPair& selfKeyPair,
    std::span<const uint8_t> peerPublicUncompressed);

[[nodiscard]] std::expected<std::vector<uint8_t>, std::string> aesGcmEncrypt(
    std::span<const uint8_t> plaintext,
    std::span<const uint8_t> key);
[[nodiscard]] std::expected<std::vector<uint8_t>, std::string> aesGcmDecrypt(
    std::span<const uint8_t> ivCipherTag,
    std::span<const uint8_t> key);

struct KeyExchangeSession {
    std::vector<uint8_t> sessionKey;
    std::vector<uint8_t> sessionTicket;
    uint32_t expiration{0};
};

// trpc.login.ecdh.EcdhService.SsoKeyExchange
[[nodiscard]] std::expected<std::vector<uint8_t>, std::string> buildSsoKeyExchangeRequest(
    uint64_t uin,
    std::span<const uint8_t, 16> guid,
    const P256KeyPair& clientKeys,
    uint32_t timestamp = 0,
    std::span<const uint8_t> serverPublicKey = {});

[[nodiscard]] std::expected<KeyExchangeSession, std::string> parseSsoKeyExchangeResponse(
    std::span<const uint8_t> responsePayload,
    const P256KeyPair& clientKeys);

struct NtLoginTicketBundle {
    std::vector<uint8_t> a1;
    std::vector<uint8_t> a2;
    std::vector<uint8_t> d2;
    std::vector<uint8_t> d2Key;
    std::vector<uint8_t> noPicSig;
    std::vector<uint8_t> a1Key;
    std::vector<uint8_t> a2Key;
};

struct NtLoginEasyResult {
    uint64_t errCode{0};
    std::string tipsTitle;
    std::string tipsContent;
    NtLoginTicketBundle tickets;
    std::vector<uint8_t> unusualDeviceCheckSig;
    std::string cookie;
};

// trpc.login.ecdh.EcdhService.SsoNTLoginEasyLogin
[[nodiscard]] std::expected<std::vector<uint8_t>, std::string> buildNtLoginEasyLoginRequest(
    uint64_t uin,
    std::string_view deviceName,
    std::span<const uint8_t, 16> guid,
    const platform::ClientProfile& profile,
    const KeyExchangeSession& session,
    std::span<const uint8_t> a1Ticket,
    std::string_view cookie = {});

[[nodiscard]] std::expected<NtLoginEasyResult, std::string> parseNtLoginEasyLoginResponse(
    std::span<const uint8_t> responsePayload,
    const KeyExchangeSession& session);

}  // namespace deepsuki::qqnt::wtlogin
