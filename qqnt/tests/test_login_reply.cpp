#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/codec/tlv.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"
#include "deepsuki/qqnt/session/ticket_import.hpp"
#include "deepsuki/qqnt/session/qr_login_flow.hpp"
#include "deepsuki/qqnt/wtlogin/login_reply.hpp"

#include <openssl/crypto.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

using namespace deepsuki::qqnt;
using namespace std::chrono_literals;

namespace {
std::vector<std::uint8_t> replyPacket(std::span<const std::uint8_t> plaintext,
                                      std::span<const std::uint8_t, 16> key,
                                      std::uint8_t state) {
    const auto cipher = crypto::teaEncrypt(plaintext, key);
    codec::Writer packet;
    packet.u8(2);
    packet.u16(static_cast<std::uint16_t>(17 + cipher.size()));
    packet.u16(8001);
    packet.u16(0x810);
    packet.u16(0);
    packet.u32(0); // placeholder UIN
    packet.u8(0);
    packet.u8(0);
    packet.u8(state);
    packet.raw(cipher);
    packet.u8(3);
    return packet.take();
}
}

TEST_CASE("synthetic command-9 reply imports a complete A2 and D2 set", "[wtlogin][tickets]") {
    const std::array<std::uint8_t, 16> guid{};
    const std::array<std::uint8_t, 4> a2{1, 2, 3, 4};
    const std::array<std::uint8_t, 5> d2{5, 6, 7, 8, 9};
    const std::array<std::uint8_t, 16> d2Key{10, 11, 12};
    const std::array<codec::TlvView, 3> tickets{{
        {0x10a, a2}, {0x143, d2}, {0x305, d2Key}}};
    const auto tlvs = codec::encodeTlvList(tickets);
    REQUIRE(tlvs);
    codec::Writer payload;
    payload.u16(9);
    payload.u8(0);
    payload.raw(*tlvs);
    auto attempt = wtlogin::buildTransEmp31(platform::ClientProfile{}, guid, 1700000000);
    REQUIRE(attempt);
    session::CredentialStore store;

    for (const std::uint8_t state : {std::uint8_t{0}, std::uint8_t{180}}) {
        const auto& key = state == 0 ? attempt->shareKey : attempt->randomKey;
        const auto packet = replyPacket(payload.data(), key, state);
        const auto decrypted = wtlogin::decryptLogin09Reply(packet, *attempt);
        REQUIRE(decrypted);
        const auto response = wtlogin::parseLogin09Payload(*decrypted);
        REQUIRE(response);
        REQUIRE(response->retcode == 0);
        REQUIRE(session::importLogin09Tickets(*response, store));
        REQUIRE(store.hasCredentials());
        REQUIRE(std::ranges::equal(store.a2(), a2));
        REQUIRE(std::ranges::equal(store.d2(), d2));
        REQUIRE(std::ranges::equal(store.d2Key(), d2Key));

        auto malformed = packet;
        malformed.back() = 0;
        REQUIRE_FALSE(wtlogin::decryptLogin09Reply(malformed, *attempt));
        malformed = packet;
        malformed.pop_back();
        REQUIRE_FALSE(wtlogin::decryptLogin09Reply(malformed, *attempt));
        malformed = packet;
        malformed[14] = 4;
        REQUIRE_FALSE(wtlogin::decryptLogin09Reply(malformed, *attempt));
    }
}

TEST_CASE("ticket import rejects failure, partial and duplicate sets atomically", "[wtlogin][tickets]") {
    const std::array<std::uint8_t, 2> oldA2{1, 2};
    const std::array<std::uint8_t, 2> oldD2{3, 4};
    const std::array<std::uint8_t, 16> oldKey{5};
    session::CredentialStore store;
    REQUIRE(store.replace(oldA2, oldD2, oldKey));

    wtlogin::Login09ReplyView failed;
    failed.retcode = 2;
    auto result = session::importLogin09Tickets(failed, store);
    REQUIRE_FALSE(result);
    REQUIRE(result.error() == session::TicketImportError::LoginFailed);

    wtlogin::Login09ReplyView partial;
    partial.tlvs = {{0x10a, oldA2}, {0x143, oldD2}};
    result = session::importLogin09Tickets(partial, store);
    REQUIRE_FALSE(result);
    REQUIRE(result.error() == session::TicketImportError::MissingTicket);
    partial.tlvs.push_back({0x305, oldKey});
    partial.tlvs.push_back({0x10a, oldA2});
    result = session::importLogin09Tickets(partial, store);
    REQUIRE_FALSE(result);
    REQUIRE(result.error() == session::TicketImportError::DuplicateTicket);
    partial.tlvs.pop_back();
    const std::array<std::uint8_t, 15> badKey{};
    partial.tlvs.back().value = badKey;
    result = session::importLogin09Tickets(partial, store);
    REQUIRE_FALSE(result);
    REQUIRE(result.error() == session::TicketImportError::InvalidTicket);
    REQUIRE(std::ranges::equal(store.a2(), oldA2));
    REQUIRE(std::ranges::equal(store.d2(), oldD2));
    REQUIRE(std::ranges::equal(store.d2Key(), oldKey));

    const std::array<std::uint8_t, 3> failurePayload{0, 9, 2};
    const auto parsedFailure = wtlogin::parseLogin09Payload(failurePayload);
    REQUIRE(parsedFailure);
    REQUIRE(parsedFailure->retcode == 2);
    REQUIRE(parsedFailure->tlvs.empty());
    const std::array<std::uint8_t, 4> malformed{0, 9, 0, 0};
    REQUIRE_FALSE(wtlogin::parseLogin09Payload(malformed));
}

TEST_CASE("encrypted 0x119 ticket bundle imports atomically", "[wtlogin][tickets]") {
    const std::array<std::uint8_t, 16> tgtgtKey{0x1e};
    const std::array<std::uint8_t, 2> a2{1, 2};
    const std::array<std::uint8_t, 2> d2{3, 4};
    const std::array<std::uint8_t, 16> d2Key{5, 6};
    const std::array<codec::TlvView, 3> inner{{
        {0x10a, a2}, {0x143, d2}, {0x305, d2Key}}};
    auto encoded = codec::encodeTlvList(inner);
    REQUIRE(encoded);
    auto encrypted = crypto::teaEncrypt(*encoded, tgtgtKey);
    wtlogin::Login09ReplyView response;
    response.tlvs = {{0x119, encrypted}};
    session::CredentialStore store;
    REQUIRE(session::importLogin09Tickets(response, store, tgtgtKey));
    REQUIRE(std::ranges::equal(store.a2(), a2));
    REQUIRE(std::ranges::equal(store.d2(), d2));
    REQUIRE(std::ranges::equal(store.d2Key(), d2Key));

    response.tlvs.push_back({0x10a, a2});
    auto result = session::importLogin09Tickets(response, store, tgtgtKey);
    REQUIRE_FALSE(result);
    REQUIRE(result.error() == session::TicketImportError::AmbiguousTicket);
    response.tlvs.pop_back();
    auto corrupted = encrypted;
    corrupted.back() ^= 0x80;
    response.tlvs[0].value = corrupted;
    result = session::importLogin09Tickets(response, store, tgtgtKey);
    REQUIRE_FALSE(result);
    REQUIRE(result.error() == session::TicketImportError::MalformedBundle);
    encoded->push_back(0);
    auto trailing = crypto::teaEncrypt(*encoded, tgtgtKey);
    response.tlvs[0].value = trailing;
    result = session::importLogin09Tickets(response, store, tgtgtKey);
    REQUIRE_FALSE(result);
    REQUIRE(result.error() == session::TicketImportError::MalformedBundle);
    REQUIRE(std::ranges::equal(store.a2(), a2));
    REQUIRE(std::ranges::equal(store.d2(), d2));
    REQUIRE(std::ranges::equal(store.d2Key(), d2Key));
}

TEST_CASE("synthetic QR confirmation through ticket import forms a local session", "[wtlogin][session][fixture]") {
    const std::array<std::uint8_t, 16> guid{};
    const std::array<std::uint8_t, 16> tgtgtKey{0x1e};
    const std::array<std::uint8_t, 16> noPicSig{0x19};
    const std::array<std::uint8_t, 16> a1{0x18};
    const std::array<codec::TlvView, 3> confirmationTlvs{{
        {0x1e, tgtgtKey}, {0x19, noPicSig}, {0x18, a1}}};
    const auto encodedConfirmation = codec::encodeTlvList(confirmationTlvs);
    REQUIRE(encodedConfirmation);
    codec::Writer body;
    body.u8(2);
    body.u16(0);
    body.u16(0x12);
    while (body.size() < 43) body.u8(0);
    body.u16(0);
    body.i32(1600001604);
    body.u8(0);
    body.i64(10001); // placeholder UIN
    body.u32(0);
    body.raw(*encodedConfirmation);
    body.u8(3);
    auto bodyBytes = body.take();
    bodyBytes[1] = static_cast<std::uint8_t>(bodyBytes.size() >> 8);
    bodyBytes[2] = static_cast<std::uint8_t>(bodyBytes.size());
    codec::Writer wrapper;
    wrapper.u8(0);
    wrapper.u8(0);
    wrapper.u16(static_cast<std::uint16_t>(bodyBytes.size()));
    wrapper.u8(0);
    wrapper.raw(bodyBytes);

    session::QrLoginFlow flow;
    const session::QrLoginFlow::TimePoint now{100s};
    REQUIRE(flow.start(now, 30s, 2s));
    const auto token = flow.beginPoll(now);
    REQUIRE(token);
    wtlogin::QrPollResult incomplete;
    incomplete.state = wtlogin::QrPollState::Confirmed;
    REQUIRE_FALSE(flow.completePoll(*token, incomplete, now + 1s));
    const auto confirmation = wtlogin::parseTransEmp12Code2d(wrapper.data(), 1600001604);
    REQUIRE(confirmation);
    REQUIRE(confirmation->confirmation);
    REQUIRE(flow.completePoll(*token, *confirmation, now + 1s));
    REQUIRE(flow.state() == session::QrLoginState::Confirmed);

    auto attempt = wtlogin::buildTransEmp31(platform::ClientProfile{}, guid, 1700000000);
    REQUIRE(attempt);
    const auto request = wtlogin::buildQrLogin09FromConfirmation(
        platform::ClientProfile{}, *attempt, guid, *confirmation->confirmation);
    REQUIRE(request);
    REQUIRE(codec::loadBe16(request->data() + 5) == 0x810);
    REQUIRE(codec::loadBe32(request->data() + 9) == 10001);

    const std::array<std::uint8_t, 2> a2{1, 2};
    const std::array<std::uint8_t, 2> d2{3, 4};
    const std::array<std::uint8_t, 16> d2Key{5, 6};
    const std::array<codec::TlvView, 3> ticketTlvs{{
        {0x10a, a2}, {0x143, d2}, {0x305, d2Key}}};
    const auto encodedTickets = codec::encodeTlvList(ticketTlvs);
    REQUIRE(encodedTickets);
    const auto encryptedTickets = crypto::teaEncrypt(*encodedTickets, tgtgtKey);
    const std::array<codec::TlvView, 1> outerTlvs{{{0x119, encryptedTickets}}};
    const auto encodedOuter = codec::encodeTlvList(outerTlvs);
    REQUIRE(encodedOuter);
    codec::Writer loginPayload;
    loginPayload.u16(9);
    loginPayload.u8(0);
    loginPayload.raw(*encodedOuter);
    const auto packet = replyPacket(loginPayload.data(), attempt->shareKey, 0);
    auto decrypted = wtlogin::decryptLogin09Reply(packet, *attempt);
    REQUIRE(decrypted);
    const auto response = wtlogin::parseLogin09Payload(*decrypted);
    REQUIRE(response);
    REQUIRE(flow.loginSucceeded(*response, tgtgtKey));
    OPENSSL_cleanse(decrypted->data(), decrypted->size());
    REQUIRE(flow.state() == session::QrLoginState::Authenticated);
    REQUIRE(flow.registrationSucceeded()); // synthetic registration outcome
    REQUIRE(flow.state() == session::QrLoginState::Online);
    REQUIRE(std::ranges::equal(flow.credentials().a2(), a2));
    REQUIRE(std::ranges::equal(flow.credentials().d2(), d2));
    REQUIRE(std::ranges::equal(flow.credentials().d2Key(), d2Key));
    flow.reset();
    REQUIRE_FALSE(flow.credentials().hasCredentials());
}
