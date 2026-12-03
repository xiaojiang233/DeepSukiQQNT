#include "deepsuki/qqnt/crypto/tea.hpp"

#include <openssl/rand.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace deepsuki::qqnt::crypto {
namespace {

std::uint64_t loadBe64(const std::uint8_t* p) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8) | p[i];
    }
    return v;
}

void storeBe64(std::uint8_t* p, std::uint64_t v) {
    for (int i = 7; i >= 0; --i) {
        p[i] = static_cast<std::uint8_t>(v & 0xFF);
        v >>= 8;
    }
}

std::uint32_t loadBe32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

} // namespace

std::vector<std::uint8_t> teaEncrypt(std::span<const std::uint8_t> data,
                                     std::span<const std::uint8_t, 16> key,
                                     std::span<const std::uint8_t> pad) {
    const std::size_t fill = 10 - ((data.size() + 1) & 7);
    const std::size_t total = fill + data.size() + 7;
    std::vector<std::uint8_t> buf(total, 0);

    if (!pad.empty()) {
        if (pad.size() != fill) {
            throw std::invalid_argument("teaEncrypt: pad length must match fill");
        }
        std::memcpy(buf.data(), pad.data(), fill);
    } else if (fill > 0 && RAND_bytes(buf.data(), static_cast<int>(fill)) != 1) {
        throw std::runtime_error("teaEncrypt: RAND_bytes failed");
    }
    buf[0] = static_cast<std::uint8_t>((fill - 3) | 0xF8);
    if (!data.empty()) {
        std::memcpy(buf.data() + fill, data.data(), data.size());
    }

    const std::uint32_t a = loadBe32(key.data());
    const std::uint32_t b = loadBe32(key.data() + 4);
    const std::uint32_t c = loadBe32(key.data() + 8);
    const std::uint32_t d = loadBe32(key.data() + 12);

    std::uint64_t plainXor = 0;
    std::uint64_t prev = 0;
    for (std::size_t i = 0; i < total; i += 8) {
        const std::uint64_t block = loadBe64(buf.data() + i);
        const std::uint64_t plain = block ^ plainXor;
        std::uint32_t x = static_cast<std::uint32_t>(plain >> 32);
        std::uint32_t y = static_cast<std::uint32_t>(plain & 0xFFFFFFFFULL);
        for (const std::uint32_t delta : kTeaDeltas) {
            x = static_cast<std::uint32_t>(
                x + (((y + delta) ^ ((y << 4) + a) ^ ((y >> 5) + b))));
            y = static_cast<std::uint32_t>(
                y + (((x + delta) ^ ((x << 4) + c) ^ ((x >> 5) + d))));
        }
        plainXor = ((static_cast<std::uint64_t>(x) << 32) | y) ^ prev;
        prev = plain;
        storeBe64(buf.data() + i, plainXor);
    }
    return buf;
}

std::vector<std::uint8_t> teaDecrypt(std::span<const std::uint8_t> data,
                                     std::span<const std::uint8_t, 16> key) {
    if (data.empty() || data.size() % 8 != 0) {
        return {};
    }
    const std::size_t usable = data.size();
    std::vector<std::uint8_t> out(usable, 0);

    const std::uint32_t a = loadBe32(key.data());
    const std::uint32_t b = loadBe32(key.data() + 4);
    const std::uint32_t c = loadBe32(key.data() + 8);
    const std::uint32_t d = loadBe32(key.data() + 12);

    std::uint64_t plainXor = 0;
    std::uint64_t prev = 0;
    for (std::size_t i = 0; i < usable; i += 8) {
        const std::uint64_t block = loadBe64(data.data() + i);
        plainXor ^= block;
        std::uint32_t x = static_cast<std::uint32_t>(plainXor >> 32);
        std::uint32_t y = static_cast<std::uint32_t>(plainXor & 0xFFFFFFFFULL);
        for (auto it = kTeaDeltas.rbegin(); it != kTeaDeltas.rend(); ++it) {
            const std::uint32_t delta = *it;
            y = static_cast<std::uint32_t>(
                y - (((x + delta) ^ ((x << 4) + c) ^ ((x >> 5) + d))));
            x = static_cast<std::uint32_t>(
                x - (((y + delta) ^ ((y << 4) + a) ^ ((y >> 5) + b))));
        }
        plainXor = (static_cast<std::uint64_t>(x) << 32) | y;
        const std::uint64_t plain = plainXor ^ prev;
        storeBe64(out.data() + i, plain);
        prev = block;
    }

    const std::size_t fill = (out[0] & 7) + 3;
    if (fill > usable - 7) {
        return {};
    }
    if (!std::all_of(out.end() - 7, out.end(), [](std::uint8_t byte) { return byte == 0; })) {
        return {};
    }
    return std::vector<std::uint8_t>(out.begin() + static_cast<std::ptrdiff_t>(fill),
                                     out.begin() + static_cast<std::ptrdiff_t>(usable - 7));
}

} // namespace deepsuki::qqnt::crypto
