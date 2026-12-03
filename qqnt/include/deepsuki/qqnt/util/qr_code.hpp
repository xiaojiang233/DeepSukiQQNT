#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::util {

enum class TerminalQrStyle {
    ColorHalfBlock,  // ANSI black/bright-white half-blocks (high contrast in dark & light terminals)
    PlainHalfBlock,  // UTF-8 half-blocks without ANSI color escapes
    AsciiCompat,     // Pure 7-bit ASCII (@, ^, ., space)
};

// Clean-room ISO/IEC 18004 QR Code encoder (Byte mode, Error Correction Level L, Versions 1..15)
// with terminal rendering and ZLIB PNG export. Never logs or embeds input strings into output paths.
class QrCode {
public:
    static std::expected<QrCode, std::string> encodeText(std::string_view text);

    [[nodiscard]] int version() const noexcept { return version_; }
    [[nodiscard]] int size() const noexcept { return size_; }
    [[nodiscard]] bool module(int x, int y) const noexcept;

    [[nodiscard]] std::string renderTerminal(
        TerminalQrStyle style = TerminalQrStyle::ColorHalfBlock,
        int quietZone = 2) const;

    [[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string> encodePng(
        int scale = 8,
        int quietZone = 4) const;

private:
    int version_{0};
    int size_{0};
    std::vector<std::uint8_t> modules_;  // size_ * size_, 1 = dark, 0 = light
};

}  // namespace deepsuki::qqnt::util
