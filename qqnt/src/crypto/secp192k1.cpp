#include "deepsuki/qqnt/crypto/secp192k1.hpp"

#include "deepsuki/qqnt/crypto/hash.hpp"

#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/bn.h>
#include <openssl/ec.h>
#include <openssl/obj_mac.h>

#include <memory>

namespace deepsuki::qqnt::crypto {
namespace {

using GroupPtr = std::unique_ptr<EC_GROUP, decltype(&EC_GROUP_free)>;
using PointPtr = std::unique_ptr<EC_POINT, decltype(&EC_POINT_free)>;
using BnPtr = std::unique_ptr<BIGNUM, decltype(&BN_free)>;
using CtxPtr = std::unique_ptr<BN_CTX, decltype(&BN_CTX_free)>;
using KeyPtr = std::unique_ptr<EC_KEY, decltype(&EC_KEY_free)>;

GroupPtr makeGroup() {
    return GroupPtr(EC_GROUP_new_by_curve_name(NID_secp192k1), &EC_GROUP_free);
}

std::expected<std::array<std::uint8_t, 24>, std::string>
affineX(const EC_GROUP* group, const EC_POINT* point, BN_CTX* ctx) {
    BnPtr x(BN_new(), &BN_free);
    BnPtr y(BN_new(), &BN_free);
    if (!x || !y) {
        return std::unexpected("BN_new failed");
    }
    if (EC_POINT_get_affine_coordinates(group, point, x.get(), y.get(), ctx) != 1) {
        return std::unexpected("EC_POINT_get_affine_coordinates failed");
    }
    std::array<std::uint8_t, 24> out{};
    if (BN_bn2binpad(x.get(), out.data(), static_cast<int>(out.size())) !=
        static_cast<int>(out.size())) {
        return std::unexpected("BN_bn2binpad failed");
    }
    return out;
}

} // namespace

std::expected<Secp192K1::KeyPair, std::string> Secp192K1::generate() {
    KeyPtr key(EC_KEY_new_by_curve_name(NID_secp192k1), &EC_KEY_free);
    if (!key) {
        return std::unexpected("secp192k1 unavailable in this OpenSSL build");
    }
    if (EC_KEY_generate_key(key.get()) != 1) {
        return std::unexpected("EC_KEY_generate_key failed");
    }

    KeyPair out{};
    const BIGNUM* priv = EC_KEY_get0_private_key(key.get());
    if (priv == nullptr ||
        BN_bn2binpad(priv, out.privateKey.data(), static_cast<int>(out.privateKey.size())) !=
            static_cast<int>(out.privateKey.size())) {
        return std::unexpected("private key serialization failed");
    }

    const EC_GROUP* group = EC_KEY_get0_group(key.get());
    const EC_POINT* pub = EC_KEY_get0_public_key(key.get());
    if (group == nullptr || pub == nullptr) {
        return std::unexpected("EC_KEY missing group/public point");
    }
    if (EC_POINT_point2oct(group, pub, POINT_CONVERSION_COMPRESSED,
                           out.publicKeyCompressed.data(), out.publicKeyCompressed.size(),
                           nullptr) != out.publicKeyCompressed.size()) {
        return std::unexpected("compressed public key serialization failed");
    }
    if (EC_POINT_point2oct(group, pub, POINT_CONVERSION_UNCOMPRESSED,
                           out.publicKeyUncompressed.data(), out.publicKeyUncompressed.size(),
                           nullptr) != out.publicKeyUncompressed.size()) {
        return std::unexpected("uncompressed public key serialization failed");
    }
    return out;
}

std::expected<std::array<std::uint8_t, 25>, std::string>
Secp192K1::packCompressedPublic(std::span<const std::uint8_t, 24> privateKey) {
    GroupPtr group = makeGroup();
    CtxPtr ctx(BN_CTX_new(), &BN_CTX_free);
    BnPtr priv(BN_bin2bn(privateKey.data(), static_cast<int>(privateKey.size()), nullptr),
               &BN_free);
    if (!group || !ctx || !priv) {
        return std::unexpected("secp192k1 allocation failed");
    }
    PointPtr pub(EC_POINT_new(group.get()), &EC_POINT_free);
    if (!pub) {
        return std::unexpected("EC_POINT_new failed");
    }
    if (EC_POINT_mul(group.get(), pub.get(), priv.get(), nullptr, nullptr, ctx.get()) != 1) {
        return std::unexpected("EC_POINT_mul failed");
    }
    std::array<std::uint8_t, 25> out{};
    if (EC_POINT_point2oct(group.get(), pub.get(), POINT_CONVERSION_COMPRESSED, out.data(),
                           out.size(), ctx.get()) != out.size()) {
        return std::unexpected("compressed encoding failed");
    }
    return out;
}

std::expected<std::array<std::uint8_t, 24>, std::string>
Secp192K1::sharedX(std::span<const std::uint8_t, 24> privateKey,
                   std::span<const std::uint8_t> peerPublic) {
    GroupPtr group = makeGroup();
    CtxPtr ctx(BN_CTX_new(), &BN_CTX_free);
    BnPtr priv(BN_bin2bn(privateKey.data(), static_cast<int>(privateKey.size()), nullptr),
               &BN_free);
    if (!group || !ctx || !priv) {
        return std::unexpected("secp192k1 allocation failed");
    }

    BnPtr order(BN_new(), &BN_free);
    if (!order || EC_GROUP_get_order(group.get(), order.get(), ctx.get()) != 1) {
        return std::unexpected("EC_GROUP_get_order failed");
    }
    if (BN_is_zero(priv.get()) || BN_cmp(priv.get(), order.get()) >= 0) {
        return std::unexpected("private key out of range");
    }
    BN_set_flags(priv.get(), BN_FLG_CONSTTIME);

    PointPtr peer(EC_POINT_new(group.get()), &EC_POINT_free);
    if (!peer) {
        return std::unexpected("EC_POINT_new failed");
    }
    if (EC_POINT_oct2point(group.get(), peer.get(), peerPublic.data(), peerPublic.size(),
                           ctx.get()) != 1) {
        return std::unexpected("invalid peer public key");
    }
    if (EC_POINT_is_at_infinity(group.get(), peer.get()) == 1) {
        return std::unexpected("peer public key at infinity");
    }

    PointPtr shared(EC_POINT_new(group.get()), &EC_POINT_free);
    if (!shared) {
        return std::unexpected("EC_POINT_new failed");
    }
    // r = n*G + m*q; putting priv on q computes priv*peer (m must be non-null
    // whenever q is non-null).
    if (EC_POINT_mul(group.get(), shared.get(), nullptr, peer.get(), priv.get(), ctx.get()) != 1) {
        return std::unexpected("ECDH point multiplication failed");
    }
    if (EC_POINT_is_at_infinity(group.get(), shared.get()) == 1) {
        return std::unexpected("shared point at infinity");
    }
    return affineX(group.get(), shared.get(), ctx.get());
}

std::expected<std::array<std::uint8_t, 16>, std::string>
Secp192K1::sharedKey(std::span<const std::uint8_t, 24> privateKey,
                     std::span<const std::uint8_t> peerPublic) {
    auto x = sharedX(privateKey, peerPublic);
    if (!x) {
        return std::unexpected(x.error());
    }
    return md5(*x);
}

} // namespace deepsuki::qqnt::crypto
