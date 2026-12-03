#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>

namespace deepsuki::qqnt::session {

enum class CredentialError {
    EmptyA2,
    EmptyD2,
    InvalidD2KeyLength,
    TicketTooLarge,
};

// An in-memory, single-owner store. Access must be serialized by the caller.
// Views expire on replace(), clear() or destruction and must not be logged.
// Wiping applies to this store's allocations, not copies held by callers.
class CredentialStore {
public:
    CredentialStore() = default;
    ~CredentialStore();
    CredentialStore(const CredentialStore&) = delete;
    CredentialStore& operator=(const CredentialStore&) = delete;
    CredentialStore(CredentialStore&&) = delete;
    CredentialStore& operator=(CredentialStore&&) = delete;

    // Replacement is atomic with respect to validation and allocation: a
    // rejected replacement leaves the previous credentials unchanged.
    std::expected<void, CredentialError> replace(std::span<const std::uint8_t> a2,
                                                  std::span<const std::uint8_t> d2,
                                                  std::span<const std::uint8_t> d2Key);
    void clear() noexcept;

    [[nodiscard]] bool hasCredentials() const noexcept { return valid_; }
    [[nodiscard]] std::span<const std::uint8_t> a2() const noexcept { return a2_; }
    [[nodiscard]] std::span<const std::uint8_t> d2() const noexcept { return d2_; }
    [[nodiscard]] std::span<const std::uint8_t> d2Key() const noexcept {
        return valid_ ? std::span<const std::uint8_t>(d2Key_) : std::span<const std::uint8_t>{};
    }

private:
    std::vector<std::uint8_t> a2_;
    std::vector<std::uint8_t> d2_;
    std::array<std::uint8_t, 16> d2Key_{};
    bool valid_{false};
};

} // namespace deepsuki::qqnt::session
