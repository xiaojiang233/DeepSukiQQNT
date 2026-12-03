#pragma once

#include "deepsuki/qqnt/codec/tlv.hpp"
#include "deepsuki/qqnt/wtlogin/trans_emp.hpp"

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace deepsuki::qqnt::wtlogin {

struct Login09ReplyView {
    std::uint8_t retcode{0};
    // Entries borrow the decrypted payload and expire with it. They can contain
    // tickets or keys and must never be logged.
    std::vector<codec::TlvView> tlvs;
};

struct Login09ErrorInfo {
    std::uint32_t errorCode{0};
    std::string title;
    std::string message;
};

struct Login09Failure {
    std::uint8_t retcode{0};
    std::optional<Login09ErrorInfo> errorInfo;
};

// Handles the observed single-layer response envelope (encrypt type 0).
// The returned plaintext can contain credentials and must be kept in memory,
// cleared promptly by the caller, and never written to logs.
std::expected<std::vector<std::uint8_t>, std::string>
decryptLogin09Reply(std::span<const std::uint8_t> packet, const TransEmp31Request& attempt);

// Parses command 9. Nonzero return codes are exposed without attempting to
// interpret their protocol-specific challenge/error payloads.
std::expected<Login09ReplyView, std::string>
parseLogin09Payload(std::span<const std::uint8_t> plaintext);

// Extracts retcode and optional TLV 0x146 error metadata from a command-9 reply.
std::expected<Login09Failure, std::string>
parseLogin09Failure(std::span<const std::uint8_t> plaintext);

} // namespace deepsuki::qqnt::wtlogin
