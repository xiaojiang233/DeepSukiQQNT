#pragma once

#include <array>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace deepsuki::qqnt::session {

// On-disk login snapshot. Binary tickets are base64 in JSON, matching the
// fields Uin, Uid, Guid, and WLoginSigs.
// The destructor wipes ticket bytes. Never log this object.
struct KeystoreSnapshot {
    std::uint64_t uin{0};
    std::string uid;
    std::string deviceName;
    std::array<std::uint8_t, 16> guid{};
    std::vector<std::uint8_t> a2;
    std::vector<std::uint8_t> d2;
    std::array<std::uint8_t, 16> d2Key{};

    KeystoreSnapshot() = default;
    ~KeystoreSnapshot();
    KeystoreSnapshot(const KeystoreSnapshot&);
    KeystoreSnapshot& operator=(const KeystoreSnapshot&);
    KeystoreSnapshot(KeystoreSnapshot&&) noexcept;
    KeystoreSnapshot& operator=(KeystoreSnapshot&&) noexcept;

    [[nodiscard]] bool canFastLogin() const noexcept;
};

[[nodiscard]] std::expected<KeystoreSnapshot, std::string> loadKeystoreFile(const std::string& path);
[[nodiscard]] std::expected<void, std::string> saveKeystoreFile(
    const std::string& path,
    const KeystoreSnapshot& snapshot);

} // namespace deepsuki::qqnt::session
