#pragma once

#include "deepsuki/qqnt/session/credential_store.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace deepsuki::qqnt::wtlogin {
struct Login09ReplyView;
struct QrPollResult;
}

namespace deepsuki::qqnt::session {

enum class QrLoginState {
    Idle,
    WaitingForScan,
    WaitingForConfirmation,
    Confirmed,
    Authenticated,
    Online,
    Expired,
    Cancelled,
    Failed,
};

// These are transport-independent observations, not wire-level status codes.
enum class QrPollStatus {
    WaitingForScan,
    WaitingForConfirmation,
    Confirmed,
    Expired,
    Cancelled,
    Rejected,
    NoResponse,
};

enum class QrLoginError {
    InvalidConfiguration,
    InvalidState,
    StalePoll,
    Expired,
    InvalidCredentials,
    InvalidTime,
    InvalidPollStatus,
};

// Deterministic scheduling and state transitions only. A separate transport
// must execute the due poll and translate authenticated server observations.
// All methods require caller serialization, normally on the session loop.
class QrLoginFlow {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using Duration = Clock::duration;
    using PollToken = std::uint64_t;

    std::expected<void, QrLoginError> start(TimePoint now, Duration lifetime,
                                             Duration pollInterval);
    void advance(TimePoint now) noexcept;
    [[nodiscard]] std::optional<PollToken> beginPoll(TimePoint now) noexcept;
    std::expected<void, QrLoginError> completePoll(PollToken token, QrPollStatus status,
                                                    TimePoint now) noexcept;
    std::expected<void, QrLoginError> completePoll(PollToken token,
                                                    const wtlogin::QrPollResult& status,
                                                    TimePoint now) noexcept;
    std::expected<void, QrLoginError> loginSucceeded(std::span<const std::uint8_t> a2,
                                                     std::span<const std::uint8_t> d2,
                                                     std::span<const std::uint8_t> d2Key);
    std::expected<void, QrLoginError> loginSucceeded(const wtlogin::Login09ReplyView& response);
    std::expected<void, QrLoginError> loginSucceeded(const wtlogin::Login09ReplyView& response,
                                                     std::span<const std::uint8_t, 16> tgtgtKey);
    // Restores an already-authenticated session directly from existing tickets
    // (still requires registrationSucceeded() to reach Online).
    std::expected<void, QrLoginError> restoreAuthenticated(std::span<const std::uint8_t> a2,
                                                           std::span<const std::uint8_t> d2,
                                                           std::span<const std::uint8_t> d2Key);
    // Call only after the caller has verified the server's online registration.
    std::expected<void, QrLoginError> registrationSucceeded() noexcept;
    std::expected<void, QrLoginError> loginFailed() noexcept;
    std::expected<void, QrLoginError> cancel() noexcept;
    void reset() noexcept;

    [[nodiscard]] QrLoginState state() const noexcept { return state_; }
    [[nodiscard]] std::optional<TimePoint> nextPollAt() const noexcept;
    [[nodiscard]] std::optional<TimePoint> deadline() const noexcept;
    [[nodiscard]] const CredentialStore& credentials() const noexcept { return credentials_; }

private:
    [[nodiscard]] bool waiting() const noexcept;

    QrLoginState state_{QrLoginState::Idle};
    CredentialStore credentials_;
    TimePoint deadline_{};
    TimePoint nextPoll_{};
    TimePoint pollIssuedAt_{};
    Duration interval_{};
    PollToken lastToken_{0};
    std::optional<PollToken> inFlight_;
};

} // namespace deepsuki::qqnt::session
