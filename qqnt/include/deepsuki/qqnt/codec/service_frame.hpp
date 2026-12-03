#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace deepsuki::qqnt::codec {

enum class ServiceProtocol : std::int32_t { Protocol12 = 12, Protocol13 = 13 };
enum class EncryptType : std::uint8_t { None = 0, D2Key = 1, Empty = 2 };

struct ServiceFrame {
    ServiceProtocol protocol{ServiceProtocol::Protocol12};
    EncryptType encrypt{EncryptType::None};
    std::string uin;
    std::string layout;
    std::vector<std::uint8_t> d2;
    std::vector<std::uint8_t> cipher;
    std::int32_t sequence{0};
};

// Parses a complete outer frame (including its u32 length prefix).
std::optional<ServiceFrame> parseServiceFrame(std::span<const std::uint8_t> frame);

// Builds an outer frame with the 4-byte length prefix included.
std::vector<std::uint8_t> buildServiceFrame(ServiceProtocol protocol, EncryptType encrypt,
                                            std::string_view uin, std::int32_t sequence,
                                            std::span<const std::uint8_t> inner);
std::vector<std::uint8_t> buildServiceFrame(ServiceProtocol protocol, EncryptType encrypt,
                                            std::string_view uin, std::int32_t sequence,
                                            std::span<const std::uint8_t> inner,
                                            std::span<const std::uint8_t, 16> d2Key);
// A non-empty D2 is accepted only for a protocol-12 D2Key frame. The returned
// vector is empty for an invalid combination or a ticket larger than 4096 B.
std::vector<std::uint8_t> buildServiceFrame(ServiceProtocol protocol, EncryptType encrypt,
                                            std::string_view uin, std::int32_t sequence,
                                            std::span<const std::uint8_t> inner,
                                            std::span<const std::uint8_t, 16> d2Key,
                                            std::span<const std::uint8_t> d2);

// EncryptType::Empty uses the fixed zero TEA key; None returns cipher unchanged.
std::expected<std::vector<std::uint8_t>, std::string>
decryptServicePayload(const ServiceFrame& frame, std::span<const std::uint8_t, 16> teaKey);

} // namespace deepsuki::qqnt::codec
