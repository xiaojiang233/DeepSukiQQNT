#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/crypto/hash.hpp"
#include "deepsuki/qqnt/crypto/secp192k1.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"
#include "test_vectors.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

using namespace deepsuki::qqnt;

namespace {

int hexNibble(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::vector<std::uint8_t> fromHex(std::string_view hex) {
    REQUIRE(hex.size() % 2 == 0);
    std::vector<std::uint8_t> out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = hexNibble(hex[i]);
        const int lo = hexNibble(hex[i + 1]);
        REQUIRE(hi >= 0);
        REQUIRE(lo >= 0);
        out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    }
    return out;
}

template <std::size_t N>
std::array<std::uint8_t, N> fixedFromHex(std::string_view hex) {
    const auto vec = fromHex(hex);
    REQUIRE(vec.size() == N);
    std::array<std::uint8_t, N> out{};
    std::copy(vec.begin(), vec.end(), out.begin());
    return out;
}

std::span<const std::uint8_t> asBytes(std::string_view s) {
    return std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(s.data()),
                                         s.size());
}

std::string toHex(std::span<const std::uint8_t> data) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(data.size() * 2);
    for (const std::uint8_t b : data) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

} // namespace

TEST_CASE("TEA decrypts the Python reference ciphertext", "[crypto][tea]") {
    const auto cipher = fromHex(testdata::kTeaCipher);
    const auto key = fixedFromHex<16>(testdata::kTeaKey);
    const auto plain = crypto::teaDecrypt(cipher, key);
    REQUIRE(toHex(plain) == std::string(testdata::kTeaPlain));
}

TEST_CASE("TEA encrypts to the Python reference ciphertext with a pinned pad",
          "[crypto][tea]") {
    const auto plain = fromHex(testdata::kTeaPlain);
    const auto key = fixedFromHex<16>(testdata::kTeaKey);
    const auto pad = fromHex(testdata::kTeaPad);
    const auto cipher = crypto::teaEncrypt(plain, key, pad);
    REQUIRE(toHex(cipher) == std::string(testdata::kTeaCipher));
}

TEST_CASE("TEA roundtrips arbitrary lengths", "[crypto][tea]") {
    const auto key = fixedFromHex<16>("00112233445566778899aabbccddeeff");
    std::vector<std::uint8_t> data(96);
    std::iota(data.begin(), data.end(), std::uint8_t{0});
    for (std::size_t len = 0; len <= data.size(); ++len) {
        const std::span<const std::uint8_t> slice(data.data(), len);
        const auto cipher = crypto::teaEncrypt(slice, key);
        REQUIRE(cipher.size() % 8 == 0);
        const auto back = crypto::teaDecrypt(cipher, key);
        REQUIRE(std::equal(back.begin(), back.end(), slice.begin(), slice.end()));
    }
}

TEST_CASE("TEA rejects incomplete and corrupted ciphertext", "[crypto][tea]") {
    const auto key = fixedFromHex<16>("00112233445566778899aabbccddeeff");
    const auto plain = fromHex("0102030405060708090a");
    const auto cipher = crypto::teaEncrypt(plain, key);
    REQUIRE(crypto::teaDecrypt(cipher, key) == plain);
    auto truncated = cipher;
    truncated.pop_back();
    REQUIRE(crypto::teaDecrypt(truncated, key).empty());
    auto extended = cipher;
    extended.push_back(0);
    REQUIRE(crypto::teaDecrypt(extended, key).empty());
    auto corrupted = cipher;
    corrupted.back() ^= 0x80;
    REQUIRE(crypto::teaDecrypt(corrupted, key).empty());
}

TEST_CASE("MD5 known vectors", "[crypto][md5]") {
    REQUIRE(toHex(crypto::md5(asBytes(""))) == "d41d8cd98f00b204e9800998ecf8427e");
    REQUIRE(toHex(crypto::md5(asBytes("abc"))) == "900150983cd24fb0d6963f7d28e17f72");
}

TEST_CASE("secp192k1 derives the Python compressed public key", "[crypto][ecdh]") {
    const auto privA = fixedFromHex<24>(testdata::kK1PrivA);
    auto pub = crypto::Secp192K1::packCompressedPublic(privA);
    REQUIRE(pub.has_value());
    REQUIRE(toHex(*pub) == std::string(testdata::kK1PubACompressed));
}

TEST_CASE("secp192k1 ECDH matches the Python shared secret", "[crypto][ecdh]") {
    const auto privA = fixedFromHex<24>(testdata::kK1PrivA);
    const auto privB = fixedFromHex<24>(testdata::kK1PrivB);
    const auto pubBCompressed = fromHex(testdata::kK1PubBCompressed);
    const auto pubBUncompressed = fromHex(testdata::kK1PubBUncompressed);
    const auto pubACompressed = fromHex(testdata::kK1PubACompressed);

    auto x1 = crypto::Secp192K1::sharedX(privA, pubBCompressed);
    REQUIRE(x1.has_value());
    REQUIRE(toHex(*x1) == std::string(testdata::kK1SharedX));

    auto x2 = crypto::Secp192K1::sharedX(privA, pubBUncompressed);
    REQUIRE(x2.has_value());
    REQUIRE(toHex(*x2) == std::string(testdata::kK1SharedX));

    auto x3 = crypto::Secp192K1::sharedX(privB, pubACompressed);
    REQUIRE(x3.has_value());
    REQUIRE(toHex(*x3) == std::string(testdata::kK1SharedX));

    auto key = crypto::Secp192K1::sharedKey(privA, pubBCompressed);
    REQUIRE(key.has_value());
    REQUIRE(toHex(*key) == std::string(testdata::kK1SharedMd5));
}
