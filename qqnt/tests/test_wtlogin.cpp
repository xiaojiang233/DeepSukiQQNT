#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include "deepsuki/qqnt/codec/service_frame.hpp"
#include "deepsuki/qqnt/codec/sso.hpp"
#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/crypto/secp192k1.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"
#include "deepsuki/qqnt/wtlogin/trans_emp.hpp"
#include "test_vectors.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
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

std::optional<std::vector<std::uint8_t>> safeFromHex(std::string_view hex) {
    if (hex.size() % 2 != 0 || hex.size() > 32 * 1024 * 1024) return std::nullopt;
    std::vector<std::uint8_t> bytes;
    bytes.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int hi = hexNibble(hex[i]);
        const int lo = hexNibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        bytes.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    }
    return bytes;
}

template <std::size_t N>
std::array<std::uint8_t, N> fixedFromHex(std::string_view hex) {
    const auto vec = fromHex(hex);
    REQUIRE(vec.size() == N);
    std::array<std::uint8_t, N> out{};
    std::copy(vec.begin(), vec.end(), out.begin());
    return out;
}

} // namespace

TEST_CASE("trans_emp 0x31 reply decodes to the QR URL", "[wtlogin][vector]") {
    const auto frameBytes = fromHex(testdata::kReplyFrame);
    auto svc = codec::parseServiceFrame(frameBytes);
    REQUIRE(svc.has_value());
    REQUIRE(svc->protocol == codec::ServiceProtocol::Protocol12);
    REQUIRE(svc->encrypt == codec::EncryptType::Empty);
    REQUIRE(svc->layout == "request12-nod2");

    auto plain = codec::decryptServicePayload(*svc, crypto::kZeroTeaKey);
    REQUIRE(plain.has_value());

    auto sso = codec::parseSsoResponse(*plain);
    REQUIRE(sso.has_value());
    REQUIRE(sso->sequence == testdata::kReplySeq);
    const bool expectedCommand = sso->command == "wtlogin.trans_emp";
    REQUIRE(expectedCommand);
    REQUIRE(sso->dataFlag == 0);

    const auto clientPrivate = fixedFromHex<24>(testdata::kReplyClientPriv);
    auto qr = wtlogin::parseTransEmpReply(sso->payload, clientPrivate);
    REQUIRE(qr.has_value());
    REQUIRE(qr->command == 0x31);
    REQUIRE(qr->appId == 1600001604);
    REQUIRE(qr->retcode == 0);
    REQUIRE(qr->sig.size() == 24);
    REQUIRE(qr->tlvs.size() == 3);
    REQUIRE(qr->qrUrl == std::string(testdata::kReplyUrl));
    REQUIRE(qr->qrSig == std::string(testdata::kReplyQrSig));
}

TEST_CASE("trans_emp 0x31 builder produces a well-formed wtlogin packet",
          "[wtlogin][build]") {
    platform::ClientProfile profile;
    const auto guid = fixedFromHex<16>("00112233445566778899aabbccddeeff");

    auto req = wtlogin::buildTransEmp31(profile, guid, 1700000000);
    REQUIRE(req.has_value());
    const auto& packet = req->packet;

    REQUIRE(packet.size() > 32);
    REQUIRE(packet.front() == 0x02);
    REQUIRE(codec::loadBe16(packet.data() + 1) == packet.size());
    REQUIRE(codec::loadBe16(packet.data() + 3) == 8001);
    REQUIRE(codec::loadBe16(packet.data() + 5) == 0x0812);
    REQUIRE(packet.back() == 0x03);

    const auto expectedShare =
        crypto::Secp192K1::sharedKey(req->clientPrivate, crypto::kQQWtLoginServerPub);
    REQUIRE(expectedShare.has_value());
    REQUIRE(*expectedShare == req->shareKey);
    REQUIRE(packet.at(13) == 0x03);
    REQUIRE(packet.at(14) == 0x87);
    REQUIRE(packet.at(15) == 0x00);
    REQUIRE(codec::loadBe32(packet.data() + 16) == profile.ntSsoVersion);
    REQUIRE(codec::loadBe32(packet.data() + 20) == 13172U);
    REQUIRE(codec::loadBe32(packet.data() + 24) == 0U);

    std::size_t pos = 28;
    REQUIRE(packet.at(pos) == 0x01);
    REQUIRE(packet.at(pos + 1) == 0x01);
    REQUIRE(std::equal(req->randomKey.begin(), req->randomKey.end(),
                       packet.begin() + static_cast<std::ptrdiff_t>(pos + 2)));
    REQUIRE(codec::loadBe16(packet.data() + pos + 18) == 0x0102);
    REQUIRE(codec::loadBe16(packet.data() + pos + 20) == 25);

    auto expectedPub = crypto::Secp192K1::packCompressedPublic(req->clientPrivate);
    REQUIRE(expectedPub.has_value());
    REQUIRE(std::equal(expectedPub->begin(), expectedPub->end(),
                       packet.begin() + static_cast<std::ptrdiff_t>(pos + 22)));

    const std::size_t cipherOffset = pos + 22 + 25;
    REQUIRE(cipherOffset < packet.size());
    const std::span<const std::uint8_t> cipher(packet.data() + cipherOffset,
                                              packet.size() - 1 - cipherOffset);
    const auto wrapper = crypto::teaDecrypt(cipher, req->shareKey);
    REQUIRE(!wrapper.empty());

    codec::Reader wr(wrapper);
    std::uint8_t zero = 1;
    std::uint16_t innerLen = 0;
    std::int32_t appId = 0;
    std::uint32_t marker = 0;
    std::uint16_t reserved = 1;
    std::uint8_t reservedFlag = 1;
    REQUIRE(wr.u8(zero));
    REQUIRE(zero == 0);
    REQUIRE(wr.u16(innerLen));
    REQUIRE(innerLen > 0);
    REQUIRE(wr.i32(appId));
    REQUIRE(appId == profile.appId);
    REQUIRE(wr.u32(marker));
    REQUIRE(marker == 0x72);
    REQUIRE(wr.u16(reserved));
    REQUIRE(reserved == 0);
    REQUIRE(wr.u8(reservedFlag));
    REQUIRE(reservedFlag == 0);

    codec::Reader ir(wr.tail());
    std::uint32_t timestamp = 0;
    std::uint8_t innerFlag = 0;
    REQUIRE(ir.u32(timestamp));
    REQUIRE(timestamp == 1700000000);
    REQUIRE(ir.u8(innerFlag));
    REQUIRE(innerFlag == 0x02);

    std::uint16_t contentLen = 0;
    REQUIRE(ir.u16(contentLen));
    REQUIRE(contentLen > 3);
    std::uint16_t contentCommand = 0;
    REQUIRE(ir.u16(contentCommand));
    REQUIRE(contentCommand == 0x31);

    // Inspect QR TLV 0x1D, 0x35, and 0x66 field widths (u32, not u16) and profile mapping.
    REQUIRE(ir.tail().size() > 39);
    codec::Reader qrReader(ir.tail().subspan(38));
    std::uint16_t zeroHead = 1;
    std::int32_t qrAppId = 0;
    std::span<const std::uint8_t> qrUinRaw;
    std::uint8_t qrFlag = 1;
    std::uint16_t qrSubEmpty = 1;
    REQUIRE(qrReader.u16(zeroHead));
    REQUIRE(zeroHead == 0);
    REQUIRE(qrReader.i32(qrAppId));
    REQUIRE(qrAppId == profile.appId);
    REQUIRE(qrReader.raw(8, qrUinRaw));
    REQUIRE(codec::loadBe64(qrUinRaw.data()) == 0);
    REQUIRE(qrReader.u8(qrFlag));
    REQUIRE(qrReader.u16(qrSubEmpty));
    REQUIRE(qrReader.remaining() > 1);
    const auto qrTlvs = codec::parseTlvList(qrReader.tail().first(qrReader.remaining() - 1));
    REQUIRE(qrTlvs.has_value());
    auto findTlv = [&](std::uint16_t tag) -> std::optional<std::span<const std::uint8_t>> {
        for (const auto& e : qrTlvs->entries) {
            if (e.tag == tag) return e.value;
        }
        return std::nullopt;
    };
    const auto t1d = findTlv(0x1D);
    const auto t1b = findTlv(0x1B);
    const auto td1 = findTlv(0xD1);
    const auto t35 = findTlv(0x35);
    const auto t66 = findTlv(0x66);
    REQUIRE(t1d.has_value());
    REQUIRE(t1b.has_value());
    REQUIRE(t1b->size() == 30);
    const std::array<std::uint32_t, 7> expectedQrDimensions{0, 0, 3, 4, 72, 2, 2};
    for (std::size_t i = 0; i < expectedQrDimensions.size(); ++i) {
        REQUIRE(codec::loadBe32(t1b->data() + i * 4) == expectedQrDimensions[i]);
    }
    REQUIRE(codec::loadBe16(t1b->data() + 28) == 0);
    REQUIRE(td1.has_value());
    codec::ProtoReader ext(*td1);
    std::uint32_t extField = 0, extWire = 0;
    std::span<const std::uint8_t> dev;
    REQUIRE(ext.nextField(extField, extWire));
    REQUIRE(extField == 1);
    REQUIRE(ext.readBytes(dev));
    codec::ProtoReader devReader(dev);
    std::string devType, devName;
    REQUIRE(devReader.nextField(extField, extWire));
    REQUIRE(extField == 1);
    REQUIRE(devReader.readString(devType));
    REQUIRE(devType == profile.osName);
    REQUIRE(devReader.nextField(extField, extWire));
    REQUIRE(extField == 2);
    REQUIRE(devReader.readString(devName));
    REQUIRE(devName == profile.deviceName);
    REQUIRE(t35.has_value());
    REQUIRE(t66.has_value());
    REQUIRE(t1d->size() == 10);
    REQUIRE((*t1d)[0] == 0x00);
    REQUIRE(codec::loadBe32(t1d->data() + 1) == profile.miscBitmap);
    REQUIRE(t35->size() == 4);
    REQUIRE(codec::loadBe32(t35->data()) == profile.ntSsoVersion);
    REQUIRE(t66->size() == 4);
    REQUIRE(codec::loadBe32(t66->data()) == profile.ntSsoVersion);

    const auto linuxProf = platform::ClientProfile::linuxLatest();
    auto linuxReq = wtlogin::buildTransEmp31(linuxProf, guid, 1700000000);
    REQUIRE(linuxReq.has_value());
    const auto linuxWrapper = crypto::teaDecrypt(
        std::span<const std::uint8_t>(linuxReq->packet.data() + cipherOffset,
                                      linuxReq->packet.size() - 1 - cipherOffset),
        linuxReq->shareKey);
    REQUIRE(linuxWrapper.size() > 60);
    REQUIRE(codec::loadBe32(linuxWrapper.data() + 3) == static_cast<std::uint32_t>(linuxProf.appId));
    REQUIRE(codec::loadBe32(linuxReq->packet.data() + 16) == linuxProf.ntSsoVersion);
    REQUIRE(codec::loadBe32(linuxReq->packet.data() + 20) == 13172U);
    REQUIRE(linuxProf.miscBitmap == 0x00b7fffcU);
    REQUIRE(platform::ClientProfile::windowsLatest().miscBitmap == 0x00b7fffcU);
}

TEST_CASE("trans_emp 0x12 polling reuses the QR attempt and session signature", "[wtlogin][poll]") {
    platform::ClientProfile profile;
    const auto guid = fixedFromHex<16>("00112233445566778899aabbccddeeff");
    const std::array<std::uint8_t, 24> signature{1, 2, 3, 4};
    auto attempt = wtlogin::buildTransEmp31(profile, guid, 1700000000);
    REQUIRE(attempt);
    auto poll = wtlogin::buildTransEmp12(profile, *attempt, signature, 1700000001);
    REQUIRE(poll);
    REQUIRE(poll->size() == 196);
    REQUIRE(codec::loadBe16(poll->data() + 1) == poll->size());
    REQUIRE(poll->back() == 0x03);
    REQUIRE(std::equal(attempt->randomKey.begin(), attempt->randomKey.end(), poll->begin() + 30));
    auto expectedPublic = crypto::Secp192K1::packCompressedPublic(attempt->clientPrivate);
    REQUIRE(expectedPublic);
    REQUIRE(std::equal(expectedPublic->begin(), expectedPublic->end(), poll->begin() + 50));

    const std::span<const std::uint8_t> cipher(poll->data() + 75, poll->size() - 76);
    const auto plain = crypto::teaDecrypt(cipher, attempt->shareKey);
    REQUIRE(plain.size() == 107);
    REQUIRE(codec::loadBe32(plain.data() + 3) == static_cast<std::uint32_t>(profile.appId));
    REQUIRE(codec::loadBe32(plain.data() + 14) == 1700000001);
    REQUIRE(codec::loadBe16(plain.data() + 21) == 0x12);
    REQUIRE(codec::loadBe16(plain.data() + 67) == signature.size());
    REQUIRE(std::equal(signature.begin(), signature.end(), plain.begin() + 69));
    REQUIRE(std::all_of(plain.begin() + 93, plain.end() - 1,
                        [](std::uint8_t b) { return b == 0; }));
    REQUIRE(plain.back() == 0x03);

    REQUIRE_FALSE(wtlogin::buildTransEmp12(profile, *attempt, {}, 1700000001));
    const std::vector<std::uint8_t> oversized(1025, 0);
    REQUIRE_FALSE(wtlogin::buildTransEmp12(profile, *attempt, oversized, 1700000001));
    attempt->shareKey[0] ^= 1;
    REQUIRE_FALSE(wtlogin::buildTransEmp12(profile, *attempt, signature, 1700000001));
}

TEST_CASE("wtlogin command 9 encodes a bounded caller-supplied TLV envelope", "[wtlogin][exchange]") {
    platform::ClientProfile profile;
    const auto guid = fixedFromHex<16>("00112233445566778899aabbccddeeff");
    auto attempt = wtlogin::buildTransEmp31(profile, guid, 1700000000);
    REQUIRE(attempt);
    // Tags and lengths are from the offline behavior oracle; values are
    // synthetic placeholders rather than reference implementation data.
    const std::array<std::uint16_t, 15> tags{
        0x106, 0x144, 0x116, 0x142, 0x145, 0x18, 0x141, 0x177,
        0x191, 0x100, 0x107, 0x318, 0x16a, 0x166, 0x521};
    const std::array<std::size_t, 15> lengths{
        16, 120, 10, 18, 16, 22, 15, 23, 1, 22, 6, 0, 16, 1, 13};
    std::vector<std::vector<std::uint8_t>> values;
    std::vector<codec::TlvView> tlvs;
    values.reserve(tags.size());
    tlvs.reserve(tags.size());
    for (std::size_t i = 0; i < tags.size(); ++i) {
        values.emplace_back(lengths[i], static_cast<std::uint8_t>(tags[i] & 0xff));
        tlvs.push_back({tags[i], values.back()});
    }
    auto packet = wtlogin::buildWtLogin09(profile, *attempt, 0, tlvs);
    REQUIRE(packet);
    REQUIRE(packet->size() == 452);
    REQUIRE(codec::loadBe16(packet->data() + 1) == packet->size());
    REQUIRE(codec::loadBe16(packet->data() + 3) == 8001);
    REQUIRE(codec::loadBe16(packet->data() + 5) == 0x810);
    REQUIRE(codec::loadBe32(packet->data() + 9) == 0);
    const std::span<const std::uint8_t> cipher(packet->data() + 75, packet->size() - 76);
    const auto plain = crypto::teaDecrypt(cipher, attempt->shareKey);
    REQUIRE(plain.size() == 363);
    REQUIRE(codec::loadBe16(plain.data()) == 9);
    const auto parsed = codec::parseTlvList(std::span<const std::uint8_t>(plain).subspan(2));
    REQUIRE(parsed);
    REQUIRE(parsed->entries.size() == tags.size());
    for (std::size_t i = 0; i < tags.size(); ++i) {
        REQUIRE(parsed->entries[i].tag == tags[i]);
        REQUIRE(parsed->entries[i].value.size() == lengths[i]);
        REQUIRE(std::equal(parsed->entries[i].value.begin(), parsed->entries[i].value.end(),
                           values[i].begin(), values[i].end()));
    }
    const std::vector<codec::TlvView> excessive(1025);
    REQUIRE_FALSE(wtlogin::buildWtLogin09(profile, *attempt, 0, excessive));
}

TEST_CASE("QR login command 9 matches the observed Windows TLV structure", "[wtlogin][exchange]") {
    platform::ClientProfile profile;
    const auto guid = fixedFromHex<16>("00112233445566778899aabbccddeeff");
    const auto key = fixedFromHex<16>("0102030405060708090a0b0c0d0e0f10");
    const std::array<std::uint8_t, 16> a1{0x21, 0x22};
    const std::array<std::uint8_t, 16> noPicSig{0x31, 0x32};
    auto attempt = wtlogin::buildTransEmp31(profile, guid, 1700000000);
    REQUIRE(attempt);
    auto packet = wtlogin::buildQrLogin09(profile, *attempt, 10001, guid, a1, noPicSig, key);
    REQUIRE(packet);
    REQUIRE(packet->size() == 452);
    REQUIRE(codec::loadBe16(packet->data() + 5) == 0x810);
    REQUIRE(codec::loadBe32(packet->data() + 9) == 10001);
    const std::span<const std::uint8_t> cipher(packet->data() + 75, packet->size() - 76);
    const auto plain = crypto::teaDecrypt(cipher, attempt->shareKey);
    REQUIRE(plain.size() == 363);
    REQUIRE(codec::loadBe16(plain.data()) == 9);
    auto list = codec::parseTlvList(std::span<const std::uint8_t>(plain).subspan(2));
    REQUIRE(list);
    const std::array<std::uint16_t, 15> tags{
        0x106, 0x144, 0x116, 0x142, 0x145, 0x18, 0x141, 0x177,
        0x191, 0x100, 0x107, 0x318, 0x16a, 0x166, 0x521};
    REQUIRE(list->entries.size() == tags.size());
    for (std::size_t i = 0; i < tags.size(); ++i) REQUIRE(list->entries[i].tag == tags[i]);
    REQUIRE(std::ranges::equal(list->entries[0].value, a1));
    REQUIRE(std::ranges::equal(list->entries[12].value, noPicSig));
    REQUIRE(std::ranges::equal(list->entries[4].value, guid));
    REQUIRE(std::ranges::equal(list->entries[2].value, fromHex("0000b7fffc0000000000")));
    REQUIRE(std::ranges::equal(list->entries[5].value,
                               fromHex("0000000000050000000000001f410000271100000000")));
    REQUIRE(std::ranges::equal(list->entries[9].value,
                               fromHex("0000000000055f5e164420066928000089700a1e10e0")));
    REQUIRE(std::ranges::equal(list->entries[10].value, fromHex("00010d000001")));
    REQUIRE(list->entries[11].value.empty());
    REQUIRE(std::ranges::equal(list->entries[13].value, fromHex("05")));
    REQUIRE(std::ranges::equal(list->entries[14].value, fromHex("0000001300076261736963696d")));

    const auto nestedPlain = crypto::teaDecrypt(list->entries[1].value, key);
    REQUIRE(nestedPlain.size() == 108);
    const auto nested = codec::parseTlvList(nestedPlain);
    REQUIRE(nested);
    REQUIRE(nested->entries.size() == 4);
    REQUIRE(nested->entries[0].tag == 0x16e);
    REQUIRE(std::string(nested->entries[0].value.begin(), nested->entries[0].value.end()) ==
            profile.deviceName);
    REQUIRE(nested->entries[1].tag == 0x147);
    REQUIRE(std::ranges::equal(nested->entries[1].value,
        fromHex("5f5e16440005322e302e30000e636f6d2e74656e63656e742e7171")));
    REQUIRE(nested->entries[2].tag == 0x128);
    auto expectedDevice = fromHex("000000000000000000000757696e646f77730010");
    expectedDevice.insert(expectedDevice.end(), guid.begin(), guid.end());
    expectedDevice.insert(expectedDevice.end(), {0, 0});
    REQUIRE(std::ranges::equal(nested->entries[2].value, expectedDevice));
    REQUIRE(nested->entries[3].tag == 0x124);
    REQUIRE(nested->entries[3].value.size() == 12);
    REQUIRE(std::ranges::all_of(nested->entries[3].value,
                                [](std::uint8_t value) { return value == 0; }));
    REQUIRE_FALSE(wtlogin::buildQrLogin09(profile, *attempt, 0, guid, {}, noPicSig, key));
    profile.deviceName.assign(1025, 'x');
    REQUIRE_FALSE(wtlogin::buildQrLogin09(profile, *attempt, 0, guid, a1, noPicSig, key));
}

TEST_CASE("55173 QR login encodes the platform-specific device name", "[wtlogin][exchange]") {
    auto profile = GENERATE(platform::ClientProfile::linuxLatest(), platform::ClientProfile::windowsLatest());
    profile.deviceName = "Fixture-Host";
    const auto guid = fixedFromHex<16>("00112233445566778899aabbccddeeff");
    const auto key = fixedFromHex<16>("0102030405060708090a0b0c0d0e0f10");
    const std::array<std::uint8_t, 16> a1{0x21, 0x22};
    const std::array<std::uint8_t, 16> noPicSig{0x31, 0x32};
    const auto attempt = wtlogin::buildTransEmp31(profile, guid, 1700000000);
    REQUIRE(attempt);
    const auto packet = wtlogin::buildQrLogin09(profile, *attempt, 10001, guid, a1, noPicSig, key);
    REQUIRE(packet);
    REQUIRE(packet->size() > 76);
    const std::span<const std::uint8_t> cipher(packet->data() + 75, packet->size() - 76);
    const auto plain = crypto::teaDecrypt(cipher, attempt->shareKey);
    REQUIRE(plain.size() > 2);
    const auto tlvs = codec::parseTlvList(std::span<const std::uint8_t>(plain).subspan(2));
    REQUIRE(tlvs);
    REQUIRE(tlvs->entries.size() == 15);
    REQUIRE(tlvs->entries[9].tag == 0x100);
    REQUIRE(tlvs->entries[9].value.size() == 22);
    CHECK(codec::loadBe32(tlvs->entries[9].value.data() + 14) == 13172);
    REQUIRE(tlvs->entries[1].tag == 0x144);
    const auto nestedPlain = crypto::teaDecrypt(tlvs->entries[1].value, key);
    const auto nested = codec::parseTlvList(nestedPlain);
    REQUIRE(nested);
    REQUIRE(nested->entries.size() == 4);
    REQUIRE(nested->entries[2].tag == 0x128);
    const auto name = profile.osName == "Linux" ? std::string_view(profile.deviceName) : std::string_view{};
    auto expected = std::vector<std::uint8_t>(9, 0);
    expected.insert(expected.end(), {0, static_cast<std::uint8_t>(name.size())});
    expected.insert(expected.end(), name.begin(), name.end());
    expected.insert(expected.end(), {0, 16});
    expected.insert(expected.end(), guid.begin(), guid.end());
    expected.insert(expected.end(), {0, 0});
    CHECK(std::ranges::equal(nested->entries[2].value, expected));
}

TEST_CASE("QR confirmation maps temporary fields into the login request", "[wtlogin][exchange]") {
    platform::ClientProfile profile;
    const auto guid = fixedFromHex<16>("00112233445566778899aabbccddeeff");
    auto attempt = wtlogin::buildTransEmp31(profile, guid, 1700000000);
    REQUIRE(attempt);
    wtlogin::QrPollResult::Confirmation confirmation;
    confirmation.uin = 10001;
    confirmation.tlv1e.assign(16, 0x1e);
    confirmation.tlv19.assign(16, 0x19);
    confirmation.tlv18.assign(16, 0x18);
    auto packet = wtlogin::buildQrLogin09FromConfirmation(profile, *attempt, guid, confirmation);
    REQUIRE(packet);
    REQUIRE(codec::loadBe32(packet->data() + 9) == 10001);
    const auto plain = crypto::teaDecrypt(
        std::span<const std::uint8_t>(packet->data() + 75, packet->size() - 76),
        attempt->shareKey);
    REQUIRE(plain.size() >= 2);
    const auto list = codec::parseTlvList(std::span<const std::uint8_t>(plain).subspan(2));
    REQUIRE(list);
    REQUIRE(list->entries.size() == 15);
    REQUIRE(std::ranges::equal(list->entries[0].value, confirmation.tlv18));
    REQUIRE(std::ranges::equal(list->entries[12].value, confirmation.tlv19));
    const std::span<const std::uint8_t, 16> key(confirmation.tlv1e.data(), 16);
    const auto nested = crypto::teaDecrypt(list->entries[1].value, key);
    REQUIRE(codec::parseTlvList(nested));

    confirmation.tlv1e.pop_back();
    REQUIRE_FALSE(wtlogin::buildQrLogin09FromConfirmation(profile, *attempt, guid, confirmation));
    confirmation.uin = std::uint64_t{1} << 32;
    REQUIRE_FALSE(wtlogin::buildQrLogin09FromConfirmation(profile, *attempt, guid, confirmation));
}

TEST_CASE("trans_emp 0x12 maps status responses and rejects malformed data", "[wtlogin][poll]") {
    static_assert(!std::is_copy_constructible_v<wtlogin::QrPollResult::Confirmation>);
    const auto makeResponse = [](std::uint8_t status, std::size_t headerSize,
                                 std::int32_t appId, std::span<const std::uint8_t> extra) {
        codec::Writer body;
        body.u8(2);
        body.u16(0);
        body.u16(0x12);
        while (body.size() < headerSize) body.u8(0);
        body.u16(0);
        body.i32(appId);
        body.u8(status);
        body.raw(extra);
        codec::Writer wrapper;
        wrapper.u8(0);
        wrapper.u8(0);
        auto bodyBytes = body.take();
        bodyBytes[1] = static_cast<std::uint8_t>(bodyBytes.size() >> 8);
        bodyBytes[2] = static_cast<std::uint8_t>(bodyBytes.size());
        wrapper.u16(static_cast<std::uint16_t>(bodyBytes.size()));
        wrapper.u8(0);
        wrapper.raw(bodyBytes);
        return wrapper.take();
    };
    constexpr std::int32_t appId = 1600001604;
    for (const auto [code, expected] : {
             std::pair{std::uint8_t{0x11}, wtlogin::QrPollState::Expired},
             std::pair{std::uint8_t{0x30}, wtlogin::QrPollState::WaitingForScan},
             std::pair{std::uint8_t{0x35}, wtlogin::QrPollState::WaitingForConfirmation},
             std::pair{std::uint8_t{0x36}, wtlogin::QrPollState::Cancelled},
             std::pair{std::uint8_t{0x90}, wtlogin::QrPollState::Invalid}}) {
        const auto response = makeResponse(code, 43, appId, {});
        const auto parsed = wtlogin::parseTransEmp12Code2d(response, appId);
        REQUIRE(parsed);
        REQUIRE(parsed->state == expected);
        REQUIRE_FALSE(parsed->confirmation);
    }
    codec::Writer fixture;
    fixture.i64(10001); // placeholder UIN
    fixture.u32(0);
    fixture.u16(3);
    for (const std::uint16_t tag : {std::uint16_t{0x1e}, std::uint16_t{0x19},
                                    std::uint16_t{0x18}}) {
        fixture.u16(tag);
        fixture.u16(1);
        fixture.u8(static_cast<std::uint8_t>(tag));
    }
    fixture.u8(3);
    const auto confirmed = makeResponse(0, 39, appId, fixture.data());
    const auto parsed = wtlogin::parseTransEmp12Code2d(confirmed, appId);
    REQUIRE(parsed);
    REQUIRE(parsed->state == wtlogin::QrPollState::Confirmed);
    REQUIRE(parsed->confirmation);
    REQUIRE(parsed->confirmation->uin == 10001);
    REQUIRE(parsed->confirmation->tlv1e == std::vector<std::uint8_t>{0x1e});
    REQUIRE(parsed->confirmation->tlv19 == std::vector<std::uint8_t>{0x19});
    REQUIRE(parsed->confirmation->tlv18 == std::vector<std::uint8_t>{0x18});

    // The local V2 behavioral oracle also accepted a 1024-tag synthetic
    // response and selected exactly these three tags from it.
    codec::Writer oracleFixture;
    oracleFixture.i64(10001);
    oracleFixture.u32(0);
    oracleFixture.u16(1024);
    for (std::uint16_t tag = 0; tag < 1024; ++tag) {
        oracleFixture.u16(tag);
        oracleFixture.u16(2);
        oracleFixture.u16(tag);
    }
    oracleFixture.u8(3);
    const auto oracleResponse = makeResponse(0, 43, appId, oracleFixture.data());
    const auto oracleParsed = wtlogin::parseTransEmp12Code2d(oracleResponse, appId);
    REQUIRE(oracleParsed);
    REQUIRE(oracleParsed->confirmation);
    REQUIRE(oracleParsed->confirmation->uin == 10001);
    REQUIRE((oracleParsed->confirmation->tlv1e == std::vector<std::uint8_t>{0, 0x1e}));
    REQUIRE((oracleParsed->confirmation->tlv19 == std::vector<std::uint8_t>{0, 0x19}));
    REQUIRE((oracleParsed->confirmation->tlv18 == std::vector<std::uint8_t>{0, 0x18}));

    REQUIRE_FALSE(wtlogin::parseTransEmp12Code2d(confirmed, appId + 1));
    REQUIRE_FALSE(wtlogin::parseTransEmp12Code2d(makeResponse(0xfe, 43, appId, {}), appId));
    REQUIRE_FALSE(wtlogin::parseTransEmp12Code2d(makeResponse(0, 43, appId, {}), appId));
    const auto incomplete = std::span<const std::uint8_t>(fixture.data()).first(fixture.size() - 3);
    REQUIRE_FALSE(wtlogin::parseTransEmp12Code2d(makeResponse(0, 43, appId, incomplete), appId));
    auto malformed = makeResponse(0x30, 43, appId, {});
    malformed[3] = 0xff;
    REQUIRE_FALSE(wtlogin::parseTransEmp12Code2d(malformed, appId));
    malformed = makeResponse(0x30, 43, appId, {});
    malformed[9] = 0x31;
    REQUIRE_FALSE(wtlogin::parseTransEmp12Code2d(malformed, appId));

    const auto priv = fixedFromHex<24>(testdata::kReplyClientPriv);
    const auto shareKey = crypto::Secp192K1::sharedKey(priv, crypto::kQQWtLoginServerPub);
    REQUIRE(shareKey);
    const auto enc0Plain = makeResponse(0x30, 43, appId, {});
    const auto enc0Cipher = crypto::teaEncrypt(enc0Plain, *shareKey);
    codec::Writer wtReply;
    wtReply.u8(0x02);
    wtReply.u16(static_cast<std::uint16_t>(17 + enc0Cipher.size()));
    wtReply.u16(8001);
    wtReply.u16(0x0812);
    wtReply.u16(0);
    wtReply.u32(0);
    wtReply.u8(0);
    wtReply.u8(0); // encrypt type 0 (single-layer shareKey TEA)
    wtReply.u8(0); // state 0
    wtReply.raw(enc0Cipher);
    wtReply.u8(0x03);
    auto wtBytes = wtReply.take();
    const auto dec0 = wtlogin::decryptTransEmpCode2d(wtBytes, priv);
    REQUIRE(dec0);
    const auto dec0Parsed = wtlogin::parseTransEmp12Code2d(*dec0, appId);
    REQUIRE(dec0Parsed);
    REQUIRE(dec0Parsed->state == wtlogin::QrPollState::WaitingForScan);
    wtBytes[15] = 1; // unsupported non-zero state for encType 0
    REQUIRE_FALSE(wtlogin::decryptTransEmpCode2d(wtBytes, priv));
}

// Opt-in cross-check: a reference process sends an ephemeral private key, a
// live reply and its independently decoded URL/signature through stdin. The
// comparison reports only success/failure; the values are never logged.
TEST_CASE("live trans_emp reply matches the reference decoder", "[wtlogin][live][.]") {
    std::string privateHex;
    std::string frameHex;
    std::string urlHex;
    std::string sigHex;
    REQUIRE(static_cast<bool>(std::cin >> privateHex >> frameHex >> urlHex >> sigHex));

    const auto privateBytes = safeFromHex(privateHex);
    const auto frame = safeFromHex(frameHex);
    const auto url = safeFromHex(urlHex);
    const auto signature = safeFromHex(sigHex);
    REQUIRE(privateBytes.has_value());
    REQUIRE(privateBytes->size() == 24);
    REQUIRE(frame.has_value());
    REQUIRE(url.has_value());
    REQUIRE(signature.has_value());
    std::array<std::uint8_t, 24> clientPrivate{};
    std::copy(privateBytes->begin(), privateBytes->end(), clientPrivate.begin());

    auto service = codec::parseServiceFrame(*frame);
    REQUIRE(service.has_value());
    auto plain = codec::decryptServicePayload(*service, crypto::kZeroTeaKey);
    REQUIRE(plain.has_value());
    auto sso = codec::parseSsoResponse(*plain);
    REQUIRE(sso.has_value());
    REQUIRE(sso->retcode == 0);
    const bool expectedCommand = sso->command == "wtlogin.trans_emp";
    REQUIRE(expectedCommand);
    auto qr = wtlogin::parseTransEmpReply(sso->payload, clientPrivate);
    REQUIRE(qr.has_value());
    const std::string expectedUrl(url->begin(), url->end());
    const std::string expectedSignature(signature->begin(), signature->end());
    const bool exactMatch = qr->qrUrl == expectedUrl && qr->qrSig == expectedSignature;
    REQUIRE(exactMatch);
}

TEST_CASE("QR login command 9 matches reference plaintext", "[wtlogin][reference][.]") {
    std::array<std::string, 5> hex;
    for (auto& value : hex) REQUIRE(static_cast<bool>(std::cin >> value));
    const auto guidBytes = safeFromHex(hex[0]);
    const auto a1 = safeFromHex(hex[1]);
    const auto noPicSig = safeFromHex(hex[2]);
    const auto keyBytes = safeFromHex(hex[3]);
    const auto reference = safeFromHex(hex[4]);
    REQUIRE(guidBytes);
    REQUIRE(a1);
    REQUIRE(noPicSig);
    REQUIRE(keyBytes);
    REQUIRE(reference);
    REQUIRE(guidBytes->size() == 16);
    REQUIRE(keyBytes->size() == 16);
    REQUIRE(reference->size() >= 2);
    std::array<std::uint8_t, 16> guid{};
    std::array<std::uint8_t, 16> key{};
    std::copy(guidBytes->begin(), guidBytes->end(), guid.begin());
    std::copy(keyBytes->begin(), keyBytes->end(), key.begin());
    platform::ClientProfile profile;
    auto attempt = wtlogin::buildTransEmp31(profile, guid);
    REQUIRE(attempt);
    auto packet = wtlogin::buildQrLogin09(profile, *attempt, 0, guid, *a1, *noPicSig, key);
    REQUIRE(packet);
    REQUIRE(packet->size() > 76);
    const auto plain = crypto::teaDecrypt(
        std::span<const std::uint8_t>(packet->data() + 75, packet->size() - 76),
        attempt->shareKey);
    REQUIRE(plain.size() >= 2);
    REQUIRE(codec::loadBe16(plain.data()) == 9);
    REQUIRE(codec::loadBe16(reference->data()) == 9);
    const auto actual = codec::parseTlvList(std::span<const std::uint8_t>(plain).subspan(2));
    const auto expected = codec::parseTlvList(std::span<const std::uint8_t>(*reference).subspan(2));
    REQUIRE(actual);
    REQUIRE(expected);
    REQUIRE(actual->entries.size() == expected->entries.size());
    for (std::size_t i = 0; i < actual->entries.size(); ++i) {
        REQUIRE(actual->entries[i].tag == expected->entries[i].tag);
        bool same = false;
        if (actual->entries[i].tag == 0x144) {
            const auto actualNested = crypto::teaDecrypt(actual->entries[i].value, key);
            const auto expectedNested = crypto::teaDecrypt(expected->entries[i].value, key);
            same = !actualNested.empty() && actualNested == expectedNested;
        } else {
            same = std::ranges::equal(actual->entries[i].value, expected->entries[i].value);
        }
        // Compare a boolean to avoid writing material to test output on failure.
        REQUIRE(same);
    }
}
