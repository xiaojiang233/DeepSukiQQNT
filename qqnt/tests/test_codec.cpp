#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/codec/service_frame.hpp"
#include "deepsuki/qqnt/codec/sso.hpp"
#include "deepsuki/qqnt/codec/tlv.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace deepsuki::qqnt;

namespace {

std::span<const std::uint8_t> asBytes(std::string_view s) {
    return std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(s.data()),
                                         s.size());
}

std::string asString(std::span<const std::uint8_t> v) {
    return std::string(reinterpret_cast<const char*>(v.data()), v.size());
}

} // namespace

TEST_CASE("wire length prefixes roundtrip", "[codec][wire]") {
    codec::Writer w;
    w.pref32Incl(asBytes("abc"));
    w.pref16Incl(asBytes("de"));

    codec::Reader r(w.data());
    std::span<const std::uint8_t> a;
    REQUIRE(r.pref32Incl(a));
    REQUIRE(asString(a) == "abc");
    std::span<const std::uint8_t> b;
    REQUIRE(r.pref16Incl(b));
    REQUIRE(asString(b) == "de");
    REQUIRE(r.remaining() == 0);
}

TEST_CASE("wire reader rejects truncated fields without consuming input", "[codec][wire]") {
    const std::array<std::uint8_t, 4> bytes{0, 0, 0, 8};
    for (std::size_t size = 0; size < 4; ++size) {
        codec::Reader reader(std::span<const std::uint8_t>(bytes.data(), size));
        std::uint32_t value = 99;
        REQUIRE_FALSE(reader.u32(value));
        REQUIRE(reader.pos() == 0);
        REQUIRE(value == 99);
        REQUIRE_FALSE(reader.seek(size + 1));
        REQUIRE(reader.pos() == 0);
    }
    codec::Reader short16(std::span<const std::uint8_t>(bytes.data(), 1));
    std::uint16_t value16 = 99;
    REQUIRE_FALSE(short16.u16(value16));
    REQUIRE(short16.pos() == 0);
    REQUIRE(value16 == 99);

    codec::Reader shortBody(bytes);
    std::span<const std::uint8_t> view;
    REQUIRE_FALSE(shortBody.pref32Incl(view));
    REQUIRE(shortBody.pos() == 0);
    std::string text;
    REQUIRE_FALSE(shortBody.str32(text));
    REQUIRE(shortBody.pos() == 0);

    const std::array<std::uint8_t, 2> pref16{0, 6};
    codec::Reader shortBody16(pref16);
    REQUIRE_FALSE(shortBody16.pref16Incl(view));
    REQUIRE(shortBody16.pos() == 0);
}

TEST_CASE("TLV lists preserve repeated tags and bound malformed inputs", "[codec][tlv]") {
    const std::array<std::uint8_t, 3> payload{1, 2, 3};
    const std::array<codec::TlvView, 3> entries{{
        {0x18, payload}, {0x18, {}}, {0x1e, payload}}};
    auto encoded = codec::encodeTlvList(entries);
    REQUIRE(encoded);
    const auto encodedSize = encoded->size();
    encoded->push_back(3); // A caller may have a trailer after the TLV list.
    const auto decoded = codec::parseTlvList(*encoded);
    REQUIRE(decoded);
    REQUIRE(decoded->entries.size() == 3);
    REQUIRE(decoded->consumed == encodedSize);
    REQUIRE(decoded->entries[0].tag == 0x18);
    REQUIRE(std::ranges::equal(decoded->entries[0].value, payload));
    REQUIRE(decoded->entries[1].tag == 0x18);
    REQUIRE(decoded->entries[1].value.empty());
    REQUIRE(decoded->entries[2].tag == 0x1e);

    const std::array<std::uint8_t, 1> shortCount{0};
    const auto truncatedCount = codec::parseTlvList(shortCount);
    REQUIRE_FALSE(truncatedCount);
    REQUIRE(truncatedCount.error() == codec::TlvError::Truncated);
    const std::array<std::uint8_t, 7> shortValue{0, 1, 0, 1, 0, 2, 0x55};
    const auto truncatedValue = codec::parseTlvList(shortValue);
    REQUIRE_FALSE(truncatedValue);
    REQUIRE(truncatedValue.error() == codec::TlvError::Truncated);
    const std::array<std::uint8_t, 2> excessiveCount{4, 1};
    const auto tooMany = codec::parseTlvList(excessiveCount);
    REQUIRE_FALSE(tooMany);
    REQUIRE(tooMany.error() == codec::TlvError::TooManyEntries);

    const std::vector<std::uint8_t> oversizedValue(65536, 0);
    const std::array<codec::TlvView, 1> oversized{{{1, oversizedValue}}};
    const auto tooLarge = codec::encodeTlvList(oversized);
    REQUIRE_FALSE(tooLarge);
    REQUIRE(tooLarge.error() == codec::TlvError::TooLarge);
    const std::vector<codec::TlvView> tooManyEntries(1025);
    REQUIRE_FALSE(codec::encodeTlvList(tooManyEntries));
    const std::vector<std::uint8_t> maxValue(65535, 0);
    const std::vector<codec::TlvView> bigList(17, codec::TlvView{1, maxValue});
    const auto totalTooLarge = codec::encodeTlvList(bigList);
    REQUIRE_FALSE(totalTooLarge);
    REQUIRE(totalTooLarge.error() == codec::TlvError::TooLarge);
}

TEST_CASE("mini protobuf writer/reader roundtrip", "[codec][proto]") {
    codec::ProtoWriter pb;
    pb.varintField(15, 300);
    pb.stringField(24, "xyz");

    codec::ProtoReader pr(pb.data());
    std::uint32_t field = 0;
    std::uint32_t wireType = 0;
    REQUIRE(pr.nextField(field, wireType));
    REQUIRE(field == 15);
    REQUIRE(wireType == 0);
    std::uint64_t value = 0;
    REQUIRE(pr.readVarint(value));
    REQUIRE(value == 300);

    REQUIRE(pr.nextField(field, wireType));
    REQUIRE(field == 24);
    REQUIRE(wireType == 2);
    std::span<const std::uint8_t> bytes;
    REQUIRE(pr.readBytes(bytes));
    REQUIRE(asString(bytes) == "xyz");
    REQUIRE(pr.done());
}

TEST_CASE("P13 service frame roundtrips", "[codec][service]") {
    std::vector<std::uint8_t> inner(64, 0x11);
    const auto frame = codec::buildServiceFrame(codec::ServiceProtocol::Protocol13,
                                                codec::EncryptType::None, "10001", 7, inner);
    auto parsed = codec::parseServiceFrame(frame);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->protocol == codec::ServiceProtocol::Protocol13);
    REQUIRE(parsed->encrypt == codec::EncryptType::None);
    REQUIRE(parsed->uin == "10001");
    REQUIRE(parsed->layout == "request13");
    REQUIRE(parsed->cipher == inner);
}

TEST_CASE("P12 empty-encrypt frame decrypts with the zero key", "[codec][service]") {
    std::vector<std::uint8_t> inner(80, 0x22);
    const auto frame = codec::buildServiceFrame(codec::ServiceProtocol::Protocol12,
                                                codec::EncryptType::Empty, "0", 0, inner);
    auto parsed = codec::parseServiceFrame(frame);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->protocol == codec::ServiceProtocol::Protocol12);
    REQUIRE(parsed->encrypt == codec::EncryptType::Empty);
    REQUIRE(parsed->layout == "request12-nod2");
    REQUIRE(parsed->uin == "0");

    auto decrypted = codec::decryptServicePayload(*parsed, crypto::kZeroTeaKey);
    REQUIRE(decrypted.has_value());
    REQUIRE(*decrypted == inner);
}

TEST_CASE("P12 authenticated frame carries the length-prefixed D2 ticket", "[codec][service]") {
    const std::array<std::uint8_t, 16> key{1, 2, 3};
    const std::vector<std::uint8_t> ticket{0x21, 0x32, 0x43, 0x54, 0x65};
    const std::vector<std::uint8_t> payload{0x71, 0x72, 0x73};
    const auto frame = codec::buildServiceFrame(codec::ServiceProtocol::Protocol12,
                                                codec::EncryptType::D2Key, "0", 0,
                                                payload, key, ticket);
    REQUIRE(frame.size() > 13);
    REQUIRE(codec::loadBe32(frame.data() + 9) == ticket.size() + 4);
    const auto parsed = codec::parseServiceFrame(frame);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->layout == "request12");
    REQUIRE(parsed->d2 == ticket);
    const auto decrypted = codec::decryptServicePayload(*parsed, key);
    REQUIRE(decrypted.has_value());
    REQUIRE(*decrypted == payload);

    REQUIRE(codec::buildServiceFrame(codec::ServiceProtocol::Protocol13,
                                     codec::EncryptType::D2Key, "0", 0,
                                     payload, key, ticket).empty());
    REQUIRE(codec::buildServiceFrame(codec::ServiceProtocol::Protocol12,
                                     codec::EncryptType::Empty, "0", 0,
                                     payload, key, ticket).empty());
    const std::vector<std::uint8_t> oversized(4097, 0);
    REQUIRE(codec::buildServiceFrame(codec::ServiceProtocol::Protocol12,
                                     codec::EncryptType::D2Key, "0", 0,
                                     payload, key, oversized).empty());
}

TEST_CASE("SSO12 head matches the documented layout", "[codec][sso]") {
    codec::Sso12Options options;
    options.sequence = 0x11223344;
    options.subAppId = 537291048;
    options.command = "wtlogin.trans_emp";
    options.guidHex = std::string(32, 'a');
    options.version = "9.9.19-35184";
    options.traceParent = "01-0123456789abcdef0123456789abcdef-0123456789abcdef-01";
    options.secInfo.extra = std::vector<std::uint8_t>{0xde, 0xad, 0xbe, 0xef};
    options.tgt = std::vector<std::uint8_t>{0x74, 0x67, 0x74};

    const auto head = codec::buildSso12Head(options);
    codec::Reader r(head);

    std::int32_t seq = 0;
    std::int32_t subAppId = 0;
    std::int32_t magic = 0;
    std::uint8_t marker = 0;
    REQUIRE(r.i32(seq));
    REQUIRE(r.i32(subAppId));
    REQUIRE(r.i32(magic));
    REQUIRE(seq == options.sequence);
    REQUIRE(subAppId == options.subAppId);
    REQUIRE(magic == 2052);
    std::span<const std::uint8_t> markerRest;
    REQUIRE(r.raw(10, markerRest));
    for (const auto b : markerRest) {
        REQUIRE(b == 0);
    }
    REQUIRE(r.u8(marker));
    REQUIRE(marker == 0x02);
    REQUIRE(r.u8(marker));
    REQUIRE(marker == 0);

    std::span<const std::uint8_t> tgt;
    REQUIRE(r.pref32Incl(tgt));
    REQUIRE(asString(tgt) == "tgt");

    std::span<const std::uint8_t> command;
    REQUIRE(r.pref32Incl(command));
    REQUIRE(asString(command) == options.command);

    std::span<const std::uint8_t> cookies;
    REQUIRE(r.pref32Incl(cookies));
    REQUIRE(cookies.empty());

    std::span<const std::uint8_t> guid;
    REQUIRE(r.pref32Incl(guid));
    REQUIRE(asString(guid) == options.guidHex);

    std::span<const std::uint8_t> empty;
    REQUIRE(r.pref32Incl(empty));
    REQUIRE(empty.empty());

    std::uint16_t versionPrefix = 0;
    REQUIRE(r.u16(versionPrefix));
    REQUIRE(versionPrefix == 2 + options.version.size());
    std::span<const std::uint8_t> version;
    REQUIRE(r.raw(versionPrefix - 2, version));
    REQUIRE(asString(version) == options.version);

    std::span<const std::uint8_t> reserved;
    REQUIRE(r.pref32Incl(reserved));
    codec::ProtoReader pr(reserved);
    std::uint32_t field = 0;
    std::uint32_t wireType = 0;
    REQUIRE(pr.nextField(field, wireType));
    REQUIRE(field == 12);
    std::string reservedIdentifier;
    REQUIRE(pr.readString(reservedIdentifier));
    REQUIRE(reservedIdentifier == options.guidHex);
    REQUIRE(pr.nextField(field, wireType));
    REQUIRE(field == 15);
    std::span<const std::uint8_t> trace;
    REQUIRE(pr.readBytes(trace));
    REQUIRE(asString(trace) == options.traceParent);

    REQUIRE(pr.nextField(field, wireType));
    REQUIRE(field == 24);
    std::span<const std::uint8_t> secInfoBytes;
    REQUIRE(pr.readBytes(secInfoBytes));
    codec::ProtoReader sec(secInfoBytes);
    REQUIRE(sec.nextField(field, wireType));
    REQUIRE(field == 3);
    std::span<const std::uint8_t> extra;
    REQUIRE(sec.readBytes(extra));
    REQUIRE(extra.size() == 4);
    REQUIRE(extra[0] == 0xde);
    REQUIRE(extra[3] == 0xef);
    REQUIRE(pr.done());
}

TEST_CASE("SSO security fields retain their protocol meanings", "[codec][sso]") {
    codec::SecInfo info;
    info.sign = {0x53};
    info.token = {0x54, 0x54};
    info.extra = {0x45, 0x45, 0x45};
    const auto encoded = codec::buildSecInfoBytes(info);
    codec::ProtoReader reader(encoded);
    std::uint32_t field = 0, wire = 0;
    for (const auto& [expectedField, expected] :
         {std::pair{1U, info.sign}, std::pair{2U, info.token}, std::pair{3U, info.extra}}) {
        REQUIRE(reader.nextField(field, wire));
        REQUIRE(field == expectedField);
        REQUIRE(wire == 2);
        std::span<const std::uint8_t> bytes;
        REQUIRE(reader.readBytes(bytes));
        REQUIRE(std::equal(bytes.begin(), bytes.end(), expected.begin(), expected.end()));
    }
    REQUIRE(reader.done());
}

TEST_CASE("SSO13 head carries the command and a trace parent", "[codec][sso]") {
    codec::SecInfo security;
    security.sign = {0x53};
    security.extra = {0x45};
    const auto head = codec::buildSso13Head(
        "Heartbeat.Alive", "01-0123456789abcdef0123456789abcdef-0123456789abcdef-01", security);
    codec::Reader r(head);
    std::span<const std::uint8_t> command;
    REQUIRE(r.pref32Incl(command));
    REQUIRE(asString(command) == "Heartbeat.Alive");
    std::span<const std::uint8_t> cookies;
    REQUIRE(r.pref32Incl(cookies));
    REQUIRE(cookies.empty());
    std::span<const std::uint8_t> reserved;
    REQUIRE(r.pref32Incl(reserved));

    codec::ProtoReader pr(reserved);
    std::uint32_t field = 0;
    std::uint32_t wireType = 0;
    std::uint64_t number = 0;
    REQUIRE(pr.nextField(field, wireType));
    REQUIRE(field == 9);
    REQUIRE(pr.readVarint(number));
    REQUIRE(pr.nextField(field, wireType));
    REQUIRE(field == 11);
    REQUIRE(pr.readVarint(number));
    REQUIRE(pr.nextField(field, wireType));
    REQUIRE(field == 15);
    std::span<const std::uint8_t> trace;
    REQUIRE(pr.readBytes(trace));
    REQUIRE(asString(trace) ==
            "01-0123456789abcdef0123456789abcdef-0123456789abcdef-01");
    for (const auto expected : {19U, 20U, 21U}) {
        REQUIRE(pr.nextField(field, wireType));
        REQUIRE(field == expected);
        REQUIRE(pr.readVarint(number));
        REQUIRE(number == (expected == 21 ? 2 : 0));
    }
    REQUIRE(pr.nextField(field, wireType));
    REQUIRE(field == 24);
    std::span<const std::uint8_t> secured;
    REQUIRE(pr.readBytes(secured));
    REQUIRE(std::ranges::equal(secured, codec::buildSecInfoBytes(security)));
    REQUIRE(pr.done());
}

TEST_CASE("SSO response with a zlib payload parses", "[codec][sso]") {
    std::vector<std::uint8_t> payload(300);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::uint8_t>(i * 7);
    }
    const auto compressed = codec::zlibDeflate(payload);
    REQUIRE(!compressed.empty());

    codec::Writer head;
    head.i32(0x11223344);
    head.i32(0);
    head.pref32Incl({});  // extra
    head.pref32Incl(asBytes("wtlogin.trans_emp"));
    head.pref32Incl({});  // cookies
    head.i32(1);          // dataFlag: zlib
    head.pref32Incl({});  // reserve

    const auto frame = codec::buildSsoFrame(head.data(), compressed);
    auto resp = codec::parseSsoResponse(frame);
    REQUIRE(resp.has_value());
    REQUIRE(resp->sequence == 0x11223344);
    REQUIRE(resp->retcode == 0);
    REQUIRE(resp->command == "wtlogin.trans_emp");
    REQUIRE(resp->dataFlag == 1);
    REQUIRE(resp->payload == payload);
}

TEST_CASE("SSO response rejects unsupported data flags", "[codec][sso]") {
    codec::Writer head;
    head.i32(1);
    head.i32(0);
    head.pref32Incl({});
    head.pref32Incl(asBytes("example"));
    head.pref32Incl({});
    head.i32(2);
    head.pref32Incl({});
    const auto frame = codec::buildSsoFrame(head.data(), asBytes("payload"));
    REQUIRE_FALSE(codec::parseSsoResponse(frame).has_value());
}

TEST_CASE("SSO zlib inflation has a bounded output", "[codec][sso]") {
    const std::vector<std::uint8_t> oversized(16 * 1024 * 1024 + 1, 0);
    const auto compressed = codec::zlibDeflate(oversized);
    REQUIRE(!compressed.empty());
    const auto inflated = codec::zlibInflate(compressed);
    REQUIRE_FALSE(inflated.has_value());
}
