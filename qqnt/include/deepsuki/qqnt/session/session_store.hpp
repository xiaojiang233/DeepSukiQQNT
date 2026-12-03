#pragma once

#include "deepsuki/qqnt/session/credential_store.hpp"
#include "deepsuki/qqnt/session/ticket_import.hpp"
#include "deepsuki/qqnt/wtlogin/login_reply.hpp"

#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace deepsuki::qqnt::session {

struct DeviceIdentity {
    std::array<std::uint8_t, 16> guid{};
    std::string deviceName{"DeepSuki-QQNT"};

    static std::expected<DeviceIdentity, std::string> generateRandom(
        std::string deviceName = "DeepSuki-QQNT");
};

struct AccountProfile {
    std::uint16_t faceId{0};
    std::uint8_t age{0};
    std::uint8_t gender{0};
    std::string nickname;
};

// In-memory session credential and identity store. Non-copyable; cleanses all
// secret material on replacement, reset, and destruction. Never log secrets.
class SessionStore {
public:
    SessionStore() = default;
    ~SessionStore();
    SessionStore(const SessionStore&) = delete;
    SessionStore& operator=(const SessionStore&) = delete;
    SessionStore(SessionStore&&) = delete;
    SessionStore& operator=(SessionStore&&) = delete;

    void clear() noexcept;

    void setIdentity(std::uint64_t uin, std::string uid);
    void setAccountProfile(AccountProfile profile);
    void setDeviceIdentity(DeviceIdentity device);

    std::expected<void, CredentialError> replaceCoreTickets(
        std::span<const std::uint8_t> a2,
        std::span<const std::uint8_t> d2,
        std::span<const std::uint8_t> d2Key);

    void setExtraTicket(std::uint16_t tag, std::span<const std::uint8_t> value);
    void setTgtgtKey(std::span<const std::uint8_t> value);
    void setPsKey(std::string domain, std::string key);
    void clearPsKeys() noexcept;

    [[nodiscard]] bool hasCredentials() const noexcept { return credentials_.hasCredentials(); }
    [[nodiscard]] const CredentialStore& credentials() const noexcept { return credentials_; }
    [[nodiscard]] std::uint64_t uin() const noexcept { return uin_; }
    [[nodiscard]] const std::string& uid() const noexcept { return uid_; }
    [[nodiscard]] const std::optional<AccountProfile>& accountProfile() const noexcept {
        return accountProfile_;
    }
    [[nodiscard]] const DeviceIdentity& device() const noexcept { return device_; }

    [[nodiscard]] std::span<const std::uint8_t> a1() const noexcept { return a1_; }
    [[nodiscard]] std::span<const std::uint8_t> a1Key() const noexcept { return a1Key_; }
    [[nodiscard]] std::span<const std::uint8_t> a2Key() const noexcept { return a2Key_; }
    [[nodiscard]] std::span<const std::uint8_t> noPicSig() const noexcept { return noPicSig_; }
    [[nodiscard]] std::span<const std::uint8_t> tgtgtKey() const noexcept { return tgtgtKey_; }
    [[nodiscard]] std::span<const std::uint8_t> st() const noexcept { return st_; }
    [[nodiscard]] std::span<const std::uint8_t> stKey() const noexcept { return stKey_; }
    [[nodiscard]] std::span<const std::uint8_t> stWeb() const noexcept { return stWeb_; }
    [[nodiscard]] std::span<const std::uint8_t> skey() const noexcept { return skey_; }
    [[nodiscard]] std::span<const std::uint8_t> superKey() const noexcept { return superKey_; }
    [[nodiscard]] std::span<const std::uint8_t> ksid() const noexcept { return ksid_; }
    [[nodiscard]] std::span<const std::uint8_t> wtSessionTicket() const noexcept {
        return wtSessionTicket_;
    }
    [[nodiscard]] std::span<const std::uint8_t> wtSessionTicketKey() const noexcept {
        return wtSessionTicketKey_;
    }
    [[nodiscard]] const std::map<std::string, std::string>& pskeys() const noexcept {
        return pskeys_;
    }

private:
    CredentialStore credentials_;
    std::uint64_t uin_{0};
    std::string uid_;
    std::optional<AccountProfile> accountProfile_;
    DeviceIdentity device_;

    std::vector<std::uint8_t> a1_;
    std::vector<std::uint8_t> a1Key_;
    std::vector<std::uint8_t> a2Key_;
    std::vector<std::uint8_t> noPicSig_;
    std::vector<std::uint8_t> tgtgtKey_;
    std::vector<std::uint8_t> st_;
    std::vector<std::uint8_t> stKey_;
    std::vector<std::uint8_t> stWeb_;
    std::vector<std::uint8_t> skey_;
    std::vector<std::uint8_t> superKey_;
    std::vector<std::uint8_t> ksid_;
    std::vector<std::uint8_t> wtSessionTicket_;
    std::vector<std::uint8_t> wtSessionTicketKey_;
    std::map<std::string, std::string> pskeys_;
};

// Imports complete A2/D2/D2Key tickets plus supplementary session metadata
// (UID from 0x543, profile from 0x11A, PSKeys from 0x512, A1/St/SKey/etc.)
// atomically with respect to core ticket validation.
std::expected<void, TicketImportError>
importLogin09Session(const wtlogin::Login09ReplyView& response,
                     std::uint64_t uin,
                     SessionStore& store,
                     std::span<const std::uint8_t, 16> tgtgtKey);

} // namespace deepsuki::qqnt::session
