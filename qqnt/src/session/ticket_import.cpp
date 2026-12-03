#include "deepsuki/qqnt/session/ticket_import.hpp"

#include "deepsuki/qqnt/crypto/tea.hpp"

#include <openssl/crypto.h>

namespace deepsuki::qqnt::session {
namespace {
struct SensitiveVector {
    std::vector<std::uint8_t> bytes;
    ~SensitiveVector() {
        if (!bytes.empty()) OPENSSL_cleanse(bytes.data(), bytes.size());
    }
};
}

std::expected<void, TicketImportError>
importLogin09Tickets(const wtlogin::Login09ReplyView& response, CredentialStore& store) {
    if (response.retcode != 0) return std::unexpected(TicketImportError::LoginFailed);
    std::span<const std::uint8_t> a2;
    std::span<const std::uint8_t> d2;
    std::span<const std::uint8_t> d2Key;
    bool haveA2 = false;
    bool haveD2 = false;
    bool haveKey = false;
    for (const auto& tlv : response.tlvs) {
        std::span<const std::uint8_t>* value = nullptr;
        bool* present = nullptr;
        if (tlv.tag == 0x10a) { value = &a2; present = &haveA2; }
        else if (tlv.tag == 0x143) { value = &d2; present = &haveD2; }
        else if (tlv.tag == 0x305) { value = &d2Key; present = &haveKey; }
        if (!value) continue;
        if (*present) return std::unexpected(TicketImportError::DuplicateTicket);
        *present = true;
        *value = tlv.value;
    }
    if (!haveA2 || !haveD2 || !haveKey) return std::unexpected(TicketImportError::MissingTicket);
    if (!store.replace(a2, d2, d2Key)) return std::unexpected(TicketImportError::InvalidTicket);
    return {};
}

std::expected<void, TicketImportError>
importLogin09Tickets(const wtlogin::Login09ReplyView& response, CredentialStore& store,
                     std::span<const std::uint8_t, 16> tgtgtKey) {
    if (response.retcode != 0) return std::unexpected(TicketImportError::LoginFailed);
    std::span<const std::uint8_t> bundle;
    bool foundBundle = false;
    bool hasDirectTickets = false;
    for (const auto& tlv : response.tlvs) {
        if (tlv.tag == 0x119) {
            if (foundBundle) return std::unexpected(TicketImportError::DuplicateTicket);
            foundBundle = true;
            bundle = tlv.value;
        } else if (tlv.tag == 0x10a || tlv.tag == 0x143 || tlv.tag == 0x305) {
            hasDirectTickets = true;
        }
    }
    if (!foundBundle) return importLogin09Tickets(response, store);
    if (hasDirectTickets) return std::unexpected(TicketImportError::AmbiguousTicket);
    SensitiveVector plain{crypto::teaDecrypt(bundle, tgtgtKey)};
    if (plain.bytes.empty()) return std::unexpected(TicketImportError::MalformedBundle);
    auto parsed = codec::parseTlvList(plain.bytes);
    if (!parsed || parsed->consumed != plain.bytes.size()) {
        return std::unexpected(TicketImportError::MalformedBundle);
    }
    wtlogin::Login09ReplyView nested;
    nested.retcode = 0;
    nested.tlvs = std::move(parsed->entries);
    return importLogin09Tickets(nested, store);
}

} // namespace deepsuki::qqnt::session
