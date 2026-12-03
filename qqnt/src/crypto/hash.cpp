#include "deepsuki/qqnt/crypto/hash.hpp"

#include <openssl/evp.h>

#include <cstring>
#include <vector>

namespace deepsuki::qqnt::crypto {
namespace {

template <std::size_t N>
std::array<std::uint8_t, N> digest(const EVP_MD* algorithm, std::span<const std::uint8_t> data) {
    std::array<std::uint8_t, N> out{};
    unsigned int len = 0;
    EVP_Digest(data.data(), data.size(), out.data(), &len, algorithm, nullptr);
    return out;
}

void appendLe64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<std::uint8_t>((value >> (8 * i)) & 0xffU));
    }
}

} // namespace

std::array<std::uint8_t, 16> md5(std::span<const std::uint8_t> data) {
    return digest<16>(EVP_md5(), data);
}

std::array<std::uint8_t, 20> sha1(std::span<const std::uint8_t> data) {
    return digest<20>(EVP_sha1(), data);
}

std::array<std::uint8_t, 20> triSha1(std::span<const std::uint8_t> data) {
    constexpr std::size_t kSlice = 10U * 1024U * 1024U;
    constexpr std::size_t kWindow = 30U * 1024U * 1024U;
    std::vector<std::uint8_t> sample;
    if (data.size() <= kWindow) {
        sample.assign(data.begin(), data.end());
    } else {
        sample.reserve(kWindow);
        sample.insert(sample.end(), data.begin(), data.begin() + static_cast<std::ptrdiff_t>(kSlice));
        const std::size_t mid = data.size() / 2 - kSlice / 2;
        sample.insert(sample.end(), data.begin() + static_cast<std::ptrdiff_t>(mid),
                      data.begin() + static_cast<std::ptrdiff_t>(mid + kSlice));
        sample.insert(sample.end(), data.end() - static_cast<std::ptrdiff_t>(kSlice), data.end());
    }
    appendLe64(sample, static_cast<std::uint64_t>(data.size()));
    return sha1(sample);
}

} // namespace deepsuki::qqnt::crypto
