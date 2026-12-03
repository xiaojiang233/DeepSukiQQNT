#include "deepsuki/qqnt/session/credential_store.hpp"

#include <openssl/crypto.h>

#include <algorithm>
#include <utility>

namespace deepsuki::qqnt::session {
namespace {
constexpr std::size_t kMaxTicketLength = 4096;
}

CredentialStore::~CredentialStore() { clear(); }

std::expected<void, CredentialError>
CredentialStore::replace(std::span<const std::uint8_t> a2,
                         std::span<const std::uint8_t> d2,
                         std::span<const std::uint8_t> d2Key) {
    if (a2.empty()) return std::unexpected(CredentialError::EmptyA2);
    if (d2.empty()) return std::unexpected(CredentialError::EmptyD2);
    if (d2Key.size() != d2Key_.size()) {
        return std::unexpected(CredentialError::InvalidD2KeyLength);
    }
    if (a2.size() > kMaxTicketLength || d2.size() > kMaxTicketLength) {
        return std::unexpected(CredentialError::TicketTooLarge);
    }

    CredentialStore next;
    next.a2_.assign(a2.begin(), a2.end());
    next.d2_.assign(d2.begin(), d2.end());
    std::copy(d2Key.begin(), d2Key.end(), next.d2Key_.begin());
    next.valid_ = true;

    a2_.swap(next.a2_);
    d2_.swap(next.d2_);
    d2Key_.swap(next.d2Key_);
    std::swap(valid_, next.valid_);
    // next now owns the old material and wipes it on return.
    return {};
}

void CredentialStore::clear() noexcept {
    if (!a2_.empty()) OPENSSL_cleanse(a2_.data(), a2_.size());
    if (!d2_.empty()) OPENSSL_cleanse(d2_.data(), d2_.size());
    OPENSSL_cleanse(d2Key_.data(), d2Key_.size());
    a2_.clear();
    d2_.clear();
    valid_ = false;
}

} // namespace deepsuki::qqnt::session
