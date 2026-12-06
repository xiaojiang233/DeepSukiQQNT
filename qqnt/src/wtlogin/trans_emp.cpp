#include "deepsuki/qqnt/wtlogin/trans_emp.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/codec/tlv.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/crypto/secp192k1.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"

#include <openssl/rand.h>
#include <openssl/crypto.h>

#include <ctime>
#include <limits>
#include <utility>

namespace deepsuki::qqnt::wtlogin {
namespace {

using codec::ProtoReader;
using codec::ProtoWriter;
using codec::Reader;
using codec::Writer;

std::span<const std::uint8_t> bytesOf(std::string_view value) {
    return {reinterpret_cast<const std::uint8_t*>(value.data()), value.size()};
}

bool validProfile(const platform::ClientProfile& profile) {
    constexpr std::size_t maxText = 1024;
    return profile.appId > 0 && profile.subAppId > 0 &&
           profile.wtloginAppClientVersion <= 65535 &&
           profile.version.size() <= maxText && profile.deviceName.size() <= maxText &&
           profile.packageName.size() <= maxText && profile.packageVersion.size() <= maxText &&
           profile.apkSignature.size() <= maxText && profile.osName.size() <= maxText &&
           profile.networkName.size() <= maxText && profile.wtloginSdkVersion.size() <= maxText;
}

struct SensitiveVector {
    std::vector<std::uint8_t> bytes;
    ~SensitiveVector() {
        if (!bytes.empty()) OPENSSL_cleanse(bytes.data(), bytes.size());
    }
};

std::span<const std::uint8_t> resolveServerPub(const platform::ClientProfile& profile) {
    if (!profile.wtloginServerPublicKey.empty()) {
        return profile.wtloginServerPublicKey;
    }
    return crypto::kQQWtLoginServerPub;
}

constexpr std::uint32_t kDefaultWtLoginPubNo = 13172U;

void writeWtLoginPrefix(codec::Writer& payload,
                        std::uint16_t command,
                        std::uint32_t uin,
                        const platform::ClientProfile& profile) {
    payload.u16(8001);
    payload.u16(command);
    payload.u16(0);
    payload.u32(uin);
    payload.u8(0x03);
    payload.u8(0x87);
    payload.u8(0x00);
    payload.u32(profile.ntSsoVersion);
    payload.u32(kDefaultWtLoginPubNo);
    payload.u32(0);
}

std::expected<std::vector<std::uint8_t>, std::string>
wrapWtLogin(const platform::ClientProfile& profile, const TransEmp31Request& attempt,
            std::uint16_t command, std::uint32_t uin, std::span<const std::uint8_t> plain) {
    if (plain.size() > 65535 - 100) {
        return std::unexpected("wtlogin: payload too large");
    }
    auto publicKey = crypto::Secp192K1::packCompressedPublic(attempt.clientPrivate);
    if (!publicKey) return std::unexpected("wtlogin: invalid ephemeral key");
    auto shared = crypto::Secp192K1::sharedKey(attempt.clientPrivate, resolveServerPub(profile));
    if (!shared || CRYPTO_memcmp(shared->data(), attempt.shareKey.data(), shared->size()) != 0) {
        return std::unexpected("wtlogin: inconsistent ephemeral key");
    }

    Writer encHead;
    encHead.u8(0x01);
    encHead.u8(0x01);
    encHead.raw(attempt.randomKey);
    encHead.u16(0x102);
    encHead.u16(static_cast<std::uint16_t>(publicKey->size()));
    encHead.raw(*publicKey);

    const auto cipher = crypto::teaEncrypt(plain, *shared);
    Writer payload;
    writeWtLoginPrefix(payload, command, uin, profile);
    payload.raw(encHead.data());
    payload.raw(cipher);
    payload.u8(0x03);

    Writer packet;
    packet.u8(0x02);
    packet.u16(static_cast<std::uint16_t>(payload.size() + 3));
    packet.raw(payload.data());
    return packet.take();
}

void writeStr16(Writer& w, std::string_view s) {
    w.u16(static_cast<std::uint16_t>(s.size()));
    w.raw(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(s.data()), s.size()));
}

void writeTlv(Writer& w, std::uint16_t tag, std::span<const std::uint8_t> value) {
    w.u16(tag);
    w.u16(static_cast<std::uint16_t>(value.size()));
    w.raw(value);
}

std::vector<std::uint8_t> buildQrTlvs(const platform::ClientProfile& profile,
                                      std::span<const std::uint8_t, 16> guid) {
    ProtoWriter devinfo;
    devinfo.stringFieldAlways(1, profile.osName);
    devinfo.stringFieldAlways(2, profile.deviceName);
    ProtoWriter geninfo;
    geninfo.varintField(6, 1);
    ProtoWriter qrext;
    qrext.bytesField(1, devinfo.data());
    qrext.bytesField(4, geninfo.data());
    const auto qrextBytes = qrext.take();

    Writer tlvs;
    tlvs.u16(7);

    Writer v16;
    v16.u32(0);
    v16.i32(profile.appId);
    v16.i32(profile.subAppId);
    v16.raw(guid);
    writeStr16(v16, profile.packageName);
    writeStr16(v16, profile.packageVersion);
    writeStr16(v16, profile.apkSignature);
    writeTlv(tlvs, 0x16, v16.data());

    Writer v1b;
    v1b.u32(0);
    v1b.u32(0);
    v1b.u32(3);
    v1b.u32(4);
    v1b.u32(72);
    v1b.u32(2);
    v1b.u32(2);
    v1b.u16(0);
    writeTlv(tlvs, 0x1B, v1b.data());

    Writer v1d;
    v1d.u8(0x00);
    v1d.u32(profile.miscBitmap);
    v1d.u32(0);
    v1d.u8(0);
    writeTlv(tlvs, 0x1D, v1d.data());

    writeTlv(tlvs, 0x33, guid);

    Writer v35;
    v35.u32(profile.ntSsoVersion);
    writeTlv(tlvs, 0x35, v35.data());

    Writer v66;
    v66.u32(profile.ntSsoVersion);
    writeTlv(tlvs, 0x66, v66.data());

    writeTlv(tlvs, 0xD1, qrextBytes);
    return tlvs.take();
}

std::expected<QrResult, std::string> parseCode2d(std::span<const std::uint8_t> inner) {
    if (inner.size() < 5) {
        return std::unexpected("code2d: frame too short");
    }
    const std::uint8_t encFlag = inner[1];
    const std::uint16_t layer = codec::loadBe16(inner.data() + 2);
    if (layer == 0 || static_cast<std::size_t>(layer) + 5 > inner.size()) {
        return std::unexpected("code2d: bad layer length");
    }
    if (encFlag != 0) {
        return std::unexpected("code2d: encrypted layer requires StKey");
    }
    auto body = inner.subspan(5, layer);
    if (body.size() < 32) {
        return std::unexpected("code2d: body too short");
    }
    if (body[0] != 2 || codec::loadBe16(body.data() + 1) != body.size()) {
        return std::unexpected("code2d: invalid body header");
    }
    const std::uint16_t command = codec::loadBe16(body.data() + 3);

    for (const std::size_t headerSize :
         {static_cast<std::size_t>(43), static_cast<std::size_t>(39)}) {
        if (body.size() < headerSize + 9) {
            continue;
        }
        Reader tr(body.subspan(headerSize));
        std::uint16_t dummyRaw = 0;
        std::int32_t appId = 0;
        std::uint8_t retcode = 0;
        std::uint16_t sigLen = 0;
        std::span<const std::uint8_t> sigView;
        if (!tr.u16(dummyRaw) || !tr.i32(appId) || !tr.u8(retcode) ||
            !tr.u16(sigLen) || !tr.raw(sigLen, sigView)) {
            continue;
        }
        if (dummyRaw != 0 || appId <= 0) continue;
        const auto entries = codec::parseTlvList(tr.tail());
        if (!entries) continue;

        QrResult result;
        result.command = command;
        result.dummy = static_cast<std::int16_t>(dummyRaw);
        result.appId = appId;
        result.retcode = retcode;
        result.sig.assign(sigView.begin(), sigView.end());

        for (const auto& entry : entries->entries) {
            result.tlvs.push_back(
                TlvEntry{entry.tag, std::vector<std::uint8_t>(entry.value.begin(), entry.value.end())});
        }
        for (const auto& entry : result.tlvs) {
            if (entry.tag != 0xD1) {
                continue;
            }
            ProtoReader pr(entry.value);
            std::uint32_t field = 0;
            std::uint32_t wireType = 0;
            while (pr.nextField(field, wireType)) {
                if ((field == 2 || field == 3) && wireType == 2) {
                    std::span<const std::uint8_t> value;
                    if (!pr.readBytes(value)) {
                        break;
                    }
                    if (field == 2) {
                        result.qrUrl.assign(reinterpret_cast<const char*>(value.data()),
                                            value.size());
                    } else {
                        result.qrSig.assign(reinterpret_cast<const char*>(value.data()),
                                            value.size());
                    }
                } else if (!pr.skipField(wireType)) {
                    break;
                }
            }
        }
        return result;
    }
    return std::unexpected("code2d: no valid TLV block found");
}

} // namespace

QrPollResult::Confirmation::~Confirmation() { clear(); }

QrPollResult::Confirmation::Confirmation(Confirmation&& other) noexcept
    : uin(std::exchange(other.uin, 0)), tlv1e(std::move(other.tlv1e)),
      tlv19(std::move(other.tlv19)), tlv18(std::move(other.tlv18)) {
    other.clear();
}

QrPollResult::Confirmation& QrPollResult::Confirmation::operator=(Confirmation&& other) noexcept {
    if (this != &other) {
        clear();
        uin = std::exchange(other.uin, 0);
        tlv1e = std::move(other.tlv1e);
        tlv19 = std::move(other.tlv19);
        tlv18 = std::move(other.tlv18);
        other.clear();
    }
    return *this;
}

void QrPollResult::Confirmation::clear() noexcept {
    for (auto* value : {&tlv1e, &tlv19, &tlv18}) {
        if (!value->empty()) OPENSSL_cleanse(value->data(), value->size());
        value->clear();
    }
    uin = 0;
}

std::expected<TransEmp31Request, std::string>
buildTransEmp31(const platform::ClientProfile& profile,
                std::span<const std::uint8_t, 16> guid,
                std::int64_t timestamp) {
    if (!validProfile(profile)) return std::unexpected("trans_emp31: invalid client profile");
    auto keypair = crypto::Secp192K1::generate();
    if (!keypair) {
        return std::unexpected("trans_emp31: " + keypair.error());
    }
    auto share = crypto::Secp192K1::sharedKey(keypair->privateKey, resolveServerPub(profile));
    if (!share) {
        return std::unexpected("trans_emp31: " + share.error());
    }

    std::array<std::uint8_t, 16> randomKey{};
    if (RAND_bytes(randomKey.data(), static_cast<int>(randomKey.size())) != 1) {
        return std::unexpected("trans_emp31: RAND_bytes failed");
    }

    const auto tlvs = buildQrTlvs(profile, guid);

    Writer body;
    body.u16(0);
    body.i32(profile.appId);
    body.i64(0);
    body.u8(0);
    body.u16(0);
    body.raw(tlvs);

    Writer content;
    content.u16(0x31);
    for (int i = 0; i < 21; ++i) {
        content.u8(0);
    }
    content.u8(0x03);
    content.u16(0);
    content.u16(0x32);
    content.u32(0);
    content.i64(0);
    content.raw(body.data());
    content.u8(0x03);

    const auto ts = timestamp > 0
                        ? static_cast<std::uint32_t>(timestamp & 0xFFFFFFFF)
                        : static_cast<std::uint32_t>(std::time(nullptr) & 0xFFFFFFFF);
    Writer inner;
    inner.u32(ts);
    inner.u8(0x02);
    inner.u16(static_cast<std::uint16_t>(content.size() + 3));
    inner.raw(content.data());

    Writer wrapper;
    wrapper.u8(0);
    wrapper.u16(static_cast<std::uint16_t>(inner.size()));
    wrapper.i32(profile.appId);
    wrapper.u32(0x72);
    wrapper.u16(0);
    wrapper.u8(0);
    wrapper.raw(inner.data());

    Writer encHead;
    encHead.u8(0x01);
    encHead.u8(0x01);
    encHead.raw(randomKey);
    encHead.u16(0x102);
    encHead.u16(static_cast<std::uint16_t>(keypair->publicKeyCompressed.size()));
    encHead.raw(keypair->publicKeyCompressed);

    const auto teaBody = crypto::teaEncrypt(wrapper.data(), *share);

    Writer payload;
    writeWtLoginPrefix(payload, 0x812, 0, profile);
    payload.raw(encHead.data());
    payload.raw(teaBody);
    payload.u8(0x03);

    Writer packet;
    packet.u8(0x02);
    packet.u16(static_cast<std::uint16_t>(payload.size() + 3));
    packet.raw(payload.data());

    TransEmp31Request out;
    out.packet = packet.take();
    out.shareKey = *share;
    out.clientPrivate = keypair->privateKey;
    out.randomKey = randomKey;
    return out;
}

std::expected<std::vector<std::uint8_t>, std::string>
buildTransEmp12(const platform::ClientProfile& profile,
                const TransEmp31Request& attempt,
                std::span<const std::uint8_t> qrSessionSig,
                std::int64_t timestamp) {
    if (!validProfile(profile)) return std::unexpected("trans_emp12: invalid client profile");
    if (qrSessionSig.empty() || qrSessionSig.size() > 1024) {
        return std::unexpected("trans_emp12: invalid QR session signature length");
    }
    // Layout validated against the reference's live, unscanned poll behavior.
    Writer content;
    content.u16(0x12);
    for (int i = 0; i < 21; ++i) content.u8(0);
    content.u8(0x03);
    content.u16(0);
    content.u16(0x32);
    content.u32(0);
    content.i64(0);
    content.u16(0);
    content.i32(profile.appId);
    content.u16(static_cast<std::uint16_t>(qrSessionSig.size()));
    content.raw(qrSessionSig);
    for (int i = 0; i < 13; ++i) content.u8(0);
    content.u8(0x03);
    SensitiveVector contentSecret{content.take()};

    const auto ts = timestamp > 0
                        ? static_cast<std::uint32_t>(timestamp & 0xFFFFFFFF)
                        : static_cast<std::uint32_t>(std::time(nullptr) & 0xFFFFFFFF);
    Writer inner;
    inner.u32(ts);
    inner.u8(0x02);
    inner.u16(static_cast<std::uint16_t>(contentSecret.bytes.size() + 3));
    inner.raw(contentSecret.bytes);
    SensitiveVector innerSecret{inner.take()};

    Writer wrapper;
    wrapper.u8(0);
    wrapper.u16(static_cast<std::uint16_t>(innerSecret.bytes.size()));
    wrapper.i32(profile.appId);
    wrapper.u32(0x72);
    wrapper.u16(0);
    wrapper.u8(0);
    wrapper.raw(innerSecret.bytes);

    SensitiveVector plain{wrapper.take()};
    return wrapWtLogin(profile, attempt, 0x812, 0, plain.bytes);
}

std::expected<std::vector<std::uint8_t>, std::string>
buildWtLogin09(const platform::ClientProfile& profile,
               const TransEmp31Request& attempt,
               std::uint32_t uin,
               std::span<const codec::TlvView> tlvs) {
    if (!validProfile(profile)) return std::unexpected("wtlogin09: invalid client profile");
    auto encoded = codec::encodeTlvList(tlvs);
    if (!encoded) return std::unexpected("wtlogin09: invalid TLV list");
    SensitiveVector encodedSecret{std::move(*encoded)};
    Writer body;
    body.u16(9);
    body.raw(encodedSecret.bytes);
    SensitiveVector plain{body.take()};
    return wrapWtLogin(profile, attempt, 0x810, uin, plain.bytes);
}

std::expected<std::vector<std::uint8_t>, std::string>
buildQrLogin09(const platform::ClientProfile& profile,
               const TransEmp31Request& attempt,
               std::uint32_t uin,
               std::span<const std::uint8_t, 16> guid,
               std::span<const std::uint8_t> a1,
               std::span<const std::uint8_t> noPicSig,
               std::span<const std::uint8_t, 16> tgtgtKey) {
    if (!validProfile(profile)) return std::unexpected("qrlogin09: invalid client profile");
    if (a1.empty() || noPicSig.empty() || a1.size() > 4096 || noPicSig.size() > 4096) {
        return std::unexpected("qrlogin09: invalid login material");
    }

    // Nested device TLVs are encrypted under the caller's temporary TGTGT key.
    Writer appInfo;
    appInfo.i32(profile.appId);
    writeStr16(appInfo, profile.packageVersion);
    writeStr16(appInfo, profile.apkSignature);

    Writer deviceInfo;
    for (int i = 0; i < 9; ++i) deviceInfo.u8(0);
    std::string_view deviceInfoName;
    switch (profile.tlv128Name) {
        case platform::Tlv128Name::OsName:
            deviceInfoName = profile.osName;
            break;
        case platform::Tlv128Name::DeviceName:
            deviceInfoName = profile.deviceName;
            break;
        case platform::Tlv128Name::Empty:
            break;
    }
    writeStr16(deviceInfo, deviceInfoName);
    deviceInfo.u16(static_cast<std::uint16_t>(guid.size()));
    deviceInfo.raw(guid);
    deviceInfo.u16(0);
    const std::array<std::uint8_t, 12> emptyDeviceFields{};
    const std::array<codec::TlvView, 4> nested{{
        {0x16e, bytesOf(profile.deviceName)}, {0x147, appInfo.data()},
        {0x128, deviceInfo.data()}, {0x124, emptyDeviceFields}}};
    auto encodedNested = codec::encodeTlvList(nested);
    if (!encodedNested) return std::unexpected("qrlogin09: invalid device TLVs");
    SensitiveVector nestedPlain{std::move(*encodedNested)};
    const auto encryptedDevice = crypto::teaEncrypt(nestedPlain.bytes, tgtgtKey);

    Writer sigMaps;
    sigMaps.u8(0);
    sigMaps.u32(profile.miscBitmap);
    sigMaps.u32(profile.subSigMap);
    sigMaps.u8(0);
    Writer package;
    package.u16(0);
    writeStr16(package, profile.packageName);
    Writer identity;
    identity.u16(0);
    identity.u32(profile.ssoVersion);
    identity.u32(0);
    identity.u32(8001);
    identity.u32(uin);
    identity.u16(0);
    identity.u16(0);
    Writer network;
    network.u16(0);
    writeStr16(network, profile.networkName);
    network.u16(0);
    network.u16(0);
    Writer sdk;
    sdk.u8(1);
    sdk.u32(0);
    writeStr16(sdk, profile.wtloginSdkVersion);
    Writer app;
    app.u16(0);
    app.u32(profile.ssoVersion);
    app.i32(profile.appId);
    app.i32(profile.subAppId);
    app.u32(profile.wtloginAppClientVersion);
    app.u32(profile.mainSigMap);
    const std::array<std::uint8_t, 1> zeroFlag{0};
    const std::array<std::uint8_t, 6> challenge{0, 1, 13, 0, 0, 1};
    const std::array<std::uint8_t, 1> loginMode{5};
    Writer client;
    client.u32(19);
    writeStr16(client, "basicim");

    const std::array<codec::TlvView, 15> entries{{
        {0x106, a1}, {0x144, encryptedDevice}, {0x116, sigMaps.data()},
        {0x142, package.data()}, {0x145, guid}, {0x18, identity.data()},
        {0x141, network.data()}, {0x177, sdk.data()}, {0x191, zeroFlag},
        {0x100, app.data()}, {0x107, challenge}, {0x318, {}},
        {0x16a, noPicSig}, {0x166, loginMode}, {0x521, client.data()}}};
    return buildWtLogin09(profile, attempt, uin, entries);
}

std::expected<std::vector<std::uint8_t>, std::string>
buildQrLogin09FromConfirmation(const platform::ClientProfile& profile,
                               const TransEmp31Request& attempt,
                               std::span<const std::uint8_t, 16> guid,
                               const QrPollResult::Confirmation& confirmation) {
    if (confirmation.uin > std::numeric_limits<std::uint32_t>::max() ||
        confirmation.tlv1e.size() != 16) {
        return std::unexpected("qrlogin09: invalid confirmation material");
    }
    const std::span<const std::uint8_t, 16> tgtgtKey(confirmation.tlv1e.data(), 16);
    return buildQrLogin09(profile, attempt, static_cast<std::uint32_t>(confirmation.uin),
                          guid, confirmation.tlv18, confirmation.tlv19, tgtgtKey);
}

std::expected<std::vector<std::uint8_t>, std::string>
decryptTransEmpCode2d(std::span<const std::uint8_t> wtloginPacket,
                      std::span<const std::uint8_t, 24> clientPrivate,
                      std::span<const std::uint8_t> serverPublicKey) {
    Reader r(wtloginPacket);
    std::uint8_t headFlag = 0;
    std::uint16_t bodyLen = 0;
    std::uint16_t version = 0;
    std::uint16_t reportCommand = 0;
    std::uint16_t sequence = 0;
    std::uint32_t uin = 0;
    std::uint8_t flag = 0;
    std::uint8_t encType = 0;
    std::uint8_t state = 0;
    if (!r.u8(headFlag) || !r.u16(bodyLen) || !r.u16(version) || !r.u16(reportCommand) ||
        !r.u16(sequence) || !r.u32(uin) || !r.u8(flag) || !r.u8(encType) || !r.u8(state)) {
        return std::unexpected("wtlogin reply: truncated header");
    }
    if (headFlag != 0x02) {
        return std::unexpected("wtlogin reply: unexpected header flag");
    }
    auto rest = r.tail();
    if (rest.size() < 2) {
        return std::unexpected("wtlogin reply: missing trailer");
    }
    auto cipher = rest.first(rest.size() - 1); // drop 0x03 trailer
    if (encType != 0 && encType != 4) {
        return std::unexpected("wtlogin reply: unsupported encrypt type " +
                               std::to_string(encType));
    }
    if (encType == 0 && state != 0) {
        return std::unexpected("wtlogin reply: unsupported encrypt state " +
                               std::to_string(state));
    }

    auto shareKey = crypto::Secp192K1::sharedKey(
        clientPrivate,
        serverPublicKey.empty() ? std::span<const std::uint8_t>(crypto::kQQWtLoginServerPub)
                                : serverPublicKey);
    if (!shareKey) {
        return std::unexpected("wtlogin reply: " + shareKey.error());
    }
    auto layer1 = crypto::teaDecrypt(cipher, *shareKey);
    if (layer1.empty()) {
        return std::unexpected("wtlogin reply: first TEA layer failed");
    }
    if (encType == 0) {
        return layer1;
    }
    if (layer1.size() < 3) {
        return std::unexpected("wtlogin reply: first TEA layer failed");
    }
    Reader l1(layer1);
    std::uint16_t ephemLen = 0;
    std::span<const std::uint8_t> ephem;
    if (!l1.u16(ephemLen) || !l1.raw(ephemLen, ephem) || ephem.empty() ||
        (ephemLen != 25 && ephemLen != 49)) {
        return std::unexpected("wtlogin reply: bad ephemeral public key");
    }
    auto layer2Key = crypto::Secp192K1::sharedKey(clientPrivate, ephem);
    if (!layer2Key) {
        return std::unexpected("wtlogin reply: " + layer2Key.error());
    }
    auto layer2 = crypto::teaDecrypt(l1.tail(), *layer2Key);
    if (layer2.empty()) {
        return std::unexpected("wtlogin reply: second TEA layer failed");
    }
    return layer2;
}

std::expected<QrResult, std::string>
parseTransEmpReply(std::span<const std::uint8_t> wtloginPacket,
                   std::span<const std::uint8_t, 24> clientPrivate,
                   std::span<const std::uint8_t> serverPublicKey) {
    auto code2d = decryptTransEmpCode2d(wtloginPacket, clientPrivate, serverPublicKey);
    if (!code2d) return std::unexpected(code2d.error());
    SensitiveVector plain{std::move(*code2d)};
    return parseCode2d(plain.bytes);
}

std::expected<QrPollResult, std::string>
parseTransEmp12Code2d(std::span<const std::uint8_t> code2d, std::int32_t expectedAppId) {
    if (expectedAppId <= 0 || code2d.size() < 10 || code2d[1] != 0) {
        return std::unexpected("trans_emp12: invalid code2d wrapper");
    }
    const auto length = codec::loadBe16(code2d.data() + 2);
    if (length < 5 || static_cast<std::size_t>(length) + 5 > code2d.size()) {
        return std::unexpected("trans_emp12: invalid code2d length");
    }
    const auto body = code2d.subspan(5, length);
    if (body[0] != 2 || codec::loadBe16(body.data() + 1) != body.size()) {
        return std::unexpected("trans_emp12: invalid code2d body header");
    }
    if (codec::loadBe16(body.data() + 3) != 0x12) {
        return std::unexpected("trans_emp12: unexpected code2d command");
    }
    for (const std::size_t headerSize : {std::size_t{43}, std::size_t{39}}) {
        if (body.size() < headerSize + 7) continue;
        Reader reader(body.subspan(headerSize));
        std::uint16_t reserved = 0;
        std::int32_t appId = 0;
        std::uint8_t status = 0;
        if (!reader.u16(reserved) || !reader.i32(appId) || !reader.u8(status) ||
            reserved != 0 || appId != expectedAppId) continue;

        QrPollResult result;
        switch (status) {
            case 0x00: {
                Reader confirmed(reader.tail());
                std::span<const std::uint8_t> uinBytes;
                std::span<const std::uint8_t> reservedBytes;
                if (!confirmed.raw(8, uinBytes) || !confirmed.raw(4, reservedBytes)) {
                    return std::unexpected("trans_emp12: malformed confirmation");
                }
                const auto entries = codec::parseTlvList(confirmed.tail());
                if (!entries) return std::unexpected("trans_emp12: malformed confirmation TLV");
                QrPollResult::Confirmation data;
                data.uin = codec::loadBe64(uinBytes.data());
                for (const auto& entry : entries->entries) {
                    std::vector<std::uint8_t>* destination = nullptr;
                    if (entry.tag == 0x1e) destination = &data.tlv1e;
                    else if (entry.tag == 0x19) destination = &data.tlv19;
                    else if (entry.tag == 0x18) destination = &data.tlv18;
                    if (destination) {
                        if (!destination->empty() || entry.value.empty()) {
                            return std::unexpected("trans_emp12: invalid confirmation TLV");
                        }
                        destination->assign(entry.value.begin(), entry.value.end());
                    }
                }
                if (data.tlv1e.empty() || data.tlv19.empty() || data.tlv18.empty()) {
                    return std::unexpected("trans_emp12: missing confirmation TLV");
                }
                result.state = QrPollState::Confirmed;
                result.confirmation = std::move(data);
                break;
            }
            case 0x11: result.state = QrPollState::Expired; break;
            case 0x30: result.state = QrPollState::WaitingForScan; break;
            case 0x35: result.state = QrPollState::WaitingForConfirmation; break;
            case 0x36: result.state = QrPollState::Cancelled; break;
            case 0x90: result.state = QrPollState::Invalid; break;
            default: return std::unexpected("trans_emp12: unsupported status");
        }
        return result;
    }
    return std::unexpected("trans_emp12: invalid app ID or response header");
}

} // namespace deepsuki::qqnt::wtlogin
