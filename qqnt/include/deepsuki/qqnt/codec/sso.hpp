#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace deepsuki::qqnt::codec {

// SsoSecureInfo protobuf (fields 1/2/3), carried in reserved field 24.
struct SecInfo {
    std::vector<std::uint8_t> sign;
    std::vector<std::uint8_t> token;
    std::vector<std::uint8_t> extra;
};

struct Sso12Options {
    std::int32_t sequence{0};
    std::int32_t subAppId{0};
    std::string command;
    std::string guidHex;
    std::string version;
    std::string traceParent;  // empty = generate
    std::string uid;
    std::string qimei;
    std::uint32_t localeId{0};
    std::uint32_t ipStackType{0};
    SecInfo secInfo;
    std::vector<std::uint8_t> tgt;
};

std::string makeTraceParent();

std::vector<std::uint8_t> buildSecInfoBytes(const SecInfo& secInfo);
std::vector<std::uint8_t> buildSso12Head(const Sso12Options& options);
std::vector<std::uint8_t> buildSso13Head(std::string_view command,
                                         std::string_view traceParent = {},
                                         const SecInfo& secInfo = {},
                                         std::string_view deviceIdentifier = {},
                                         std::string_view uid = {});

// [u32 head_len+4][head][u32 body_len+4][body]
std::vector<std::uint8_t> buildSsoFrame(std::span<const std::uint8_t> head,
                                        std::span<const std::uint8_t> body);

struct SsoResponse {
    std::int32_t sequence{0};
    std::int32_t retcode{0};
    std::string extra;
    std::string command;
    std::int32_t dataFlag{0};
    std::vector<std::uint8_t> reserve;
    std::vector<std::uint8_t> payload;
};

std::expected<SsoResponse, std::string> parseSsoResponse(std::span<const std::uint8_t> plain);

std::expected<std::vector<std::uint8_t>, std::string>
    zlibInflate(std::span<const std::uint8_t> data);
std::vector<std::uint8_t> zlibDeflate(std::span<const std::uint8_t> data);

} // namespace deepsuki::qqnt::codec
