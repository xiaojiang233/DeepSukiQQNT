#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "deepsuki/qqnt/codec/tlv.hpp"
#include "deepsuki/qqnt/crypto/secp192k1.hpp"
#include "deepsuki/qqnt/platform/profile.hpp"

namespace deepsuki::qqnt::wtlogin {

struct TransEmp31Request {
    std::vector<std::uint8_t> packet;  // full wtlogin.trans_emp SSO body
    std::array<std::uint8_t, 16> shareKey{};
    std::array<std::uint8_t, 24> clientPrivate{};
    std::array<std::uint8_t, 16> randomKey{};
};

struct TlvEntry {
    std::uint16_t tag{0};
    std::vector<std::uint8_t> value;
};

struct QrResult {
    std::uint16_t command{0};
    std::int16_t dummy{0};
    std::int32_t appId{0};
    std::uint8_t retcode{0};
    std::vector<std::uint8_t> sig;
    std::vector<TlvEntry> tlvs;
    std::string qrUrl;
    std::string qrSig;
};

enum class QrPollState {
    Confirmed,
    Expired,
    WaitingForScan,
    WaitingForConfirmation,
    Cancelled,
    Invalid,
};

struct QrPollResult {
    QrPollState state{QrPollState::Invalid};
    struct Confirmation {
        Confirmation() = default;
        ~Confirmation();
        Confirmation(const Confirmation&) = delete;
        Confirmation& operator=(const Confirmation&) = delete;
        Confirmation(Confirmation&& other) noexcept;
        Confirmation& operator=(Confirmation&& other) noexcept;

        std::uint64_t uin{0};
        std::vector<std::uint8_t> tlv1e;
        std::vector<std::uint8_t> tlv19;
        std::vector<std::uint8_t> tlv18;

    private:
        void clear() noexcept;
    };
    // These values are temporary login material. They are not A2/D2 tickets,
    // remain in memory only and must never be logged.
    std::optional<Confirmation> confirmation;
};

// `timestamp` <= 0 means "now"; tests pass a fixed value.
std::expected<TransEmp31Request, std::string>
buildTransEmp31(const platform::ClientProfile& profile,
                std::span<const std::uint8_t, 16> guid,
                std::int64_t timestamp = 0);

// Poll the QR attempt created by buildTransEmp31. qrSessionSig is the binary
// code2d signature from QrResult::sig, not the URL's textual QR signature. The
// attempt's ECDH and temporary random key are reused, without logging them.
std::expected<std::vector<std::uint8_t>, std::string>
buildTransEmp12(const platform::ClientProfile& profile,
                const TransEmp31Request& attempt,
                std::span<const std::uint8_t> qrSessionSig,
                std::int64_t timestamp = 0);

// Encodes a wtlogin command-9 envelope with caller-supplied TLVs. Supplying
// the protocol-specific TLVs and completing the ticket exchange are separate
// responsibilities; this function does not claim an authenticated login.
std::expected<std::vector<std::uint8_t>, std::string>
buildWtLogin09(const platform::ClientProfile& profile,
               const TransEmp31Request& attempt,
               std::uint32_t uin,
               std::span<const codec::TlvView> tlvs);

// Builds the Windows profile's command-9 QR login packet from explicit login
// materials. It does not send the packet or interpret the login response.
std::expected<std::vector<std::uint8_t>, std::string>
buildQrLogin09(const platform::ClientProfile& profile,
               const TransEmp31Request& attempt,
               std::uint32_t uin,
               std::span<const std::uint8_t, 16> guid,
               std::span<const std::uint8_t> a1,
               std::span<const std::uint8_t> noPicSig,
               std::span<const std::uint8_t, 16> tgtgtKey);

// Maps a validated QR confirmation into command-9 login inputs. This builds a
// packet only; it neither sends it nor establishes an authenticated session.
std::expected<std::vector<std::uint8_t>, std::string>
buildQrLogin09FromConfirmation(const platform::ClientProfile& profile,
                               const TransEmp31Request& attempt,
                               std::span<const std::uint8_t, 16> guid,
                               const QrPollResult::Confirmation& confirmation);

// Decrypts the wtlogin wrapper and returns its code2d payload. The returned
// bytes can contain QR/session material and must be kept out of logs.
std::expected<std::vector<std::uint8_t>, std::string>
decryptTransEmpCode2d(std::span<const std::uint8_t> wtloginPacket,
                      std::span<const std::uint8_t, 24> clientPrivate,
                      std::span<const std::uint8_t> serverPublicKey = crypto::kQQWtLoginServerPub);

// Parses the decrypted code2d response for a 0x12 poll. Unknown statuses,
// mismatched app IDs and malformed frames are rejected.
std::expected<QrPollResult, std::string>
parseTransEmp12Code2d(std::span<const std::uint8_t> code2d, std::int32_t expectedAppId);

std::expected<QrResult, std::string>
parseTransEmpReply(std::span<const std::uint8_t> wtloginPacket,
                   std::span<const std::uint8_t, 24> clientPrivate,
                   std::span<const std::uint8_t> serverPublicKey = crypto::kQQWtLoginServerPub);

} // namespace deepsuki::qqnt::wtlogin
