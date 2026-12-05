#include "deepsuki/qqnt/session/qr_login_flow.hpp"
#include "deepsuki/qqnt/session/ticket_import.hpp"

namespace deepsuki::qqnt::session {

bool QrLoginFlow::waiting() const noexcept {
    return state_ == QrLoginState::WaitingForScan ||
           state_ == QrLoginState::WaitingForConfirmation;
}

std::expected<void, QrLoginError>
QrLoginFlow::start(TimePoint now, Duration lifetime, Duration pollInterval) {
    if (waiting() || state_ == QrLoginState::Confirmed ||
        state_ == QrLoginState::Authenticated || state_ == QrLoginState::Online) {
        return std::unexpected(QrLoginError::InvalidState);
    }
    if (lifetime <= Duration::zero() || lifetime > std::chrono::hours(24) ||
        pollInterval <= Duration::zero() || pollInterval > lifetime ||
        now > TimePoint::max() - lifetime) {
        return std::unexpected(QrLoginError::InvalidConfiguration);
    }
    credentials_.clear();
    inFlight_.reset();
    interval_ = pollInterval;
    deadline_ = now + lifetime;
    nextPoll_ = now;
    state_ = QrLoginState::WaitingForScan;
    return {};
}

void QrLoginFlow::advance(TimePoint now) noexcept {
    if (waiting() && now >= deadline_) {
        inFlight_.reset();
        state_ = QrLoginState::Expired;
    }
}

std::optional<QrLoginFlow::PollToken> QrLoginFlow::beginPoll(TimePoint now) noexcept {
    advance(now);
    if (!waiting() || inFlight_ || now < nextPoll_) return std::nullopt;
    ++lastToken_;
    if (lastToken_ == 0) ++lastToken_;
    inFlight_ = lastToken_;
    pollIssuedAt_ = now;
    return inFlight_;
}

std::expected<void, QrLoginError>
QrLoginFlow::completePoll(PollToken token, QrPollStatus status, TimePoint now) noexcept {
    advance(now);
    if (state_ == QrLoginState::Expired) return std::unexpected(QrLoginError::Expired);
    if (!waiting() || !inFlight_ || *inFlight_ != token) {
        return std::unexpected(QrLoginError::StalePoll);
    }
    if (now < pollIssuedAt_) return std::unexpected(QrLoginError::InvalidTime);
    inFlight_.reset();
    switch (status) {
        case QrPollStatus::NoResponse:
        case QrPollStatus::WaitingForScan:
            // A delayed server observation must not undo a scan already seen.
            break;
        case QrPollStatus::WaitingForConfirmation:
            state_ = QrLoginState::WaitingForConfirmation;
            break;
        case QrPollStatus::Confirmed:
            state_ = QrLoginState::Confirmed;
            return {};
        case QrPollStatus::Expired:
            state_ = QrLoginState::Expired;
            return {};
        case QrPollStatus::Cancelled:
            state_ = QrLoginState::Cancelled;
            return {};
        case QrPollStatus::Rejected:
            state_ = QrLoginState::Failed;
            return {};
        default:
            state_ = QrLoginState::Failed;
            return std::unexpected(QrLoginError::InvalidPollStatus);
    }
    nextPoll_ = (deadline_ - now <= interval_) ? deadline_ : now + interval_;
    return {};
}

std::expected<void, QrLoginError>
QrLoginFlow::completePoll(PollToken token, const wtlogin::QrPollResult& result,
                          TimePoint now) noexcept {
    advance(now);
    if (state_ == QrLoginState::Expired) return std::unexpected(QrLoginError::Expired);
    switch (result.state) {
        case wtlogin::QrPollState::WaitingForScan:
            return completePoll(token, QrPollStatus::WaitingForScan, now);
        case wtlogin::QrPollState::WaitingForConfirmation:
            return completePoll(token, QrPollStatus::WaitingForConfirmation, now);
        case wtlogin::QrPollState::Confirmed:
            if (!result.confirmation) return std::unexpected(QrLoginError::InvalidPollStatus);
            return completePoll(token, QrPollStatus::Confirmed, now);
        case wtlogin::QrPollState::Expired:
            return completePoll(token, QrPollStatus::Expired, now);
        case wtlogin::QrPollState::Cancelled:
            return completePoll(token, QrPollStatus::Cancelled, now);
        case wtlogin::QrPollState::Invalid:
            return completePoll(token, QrPollStatus::Rejected, now);
    }
    return std::unexpected(QrLoginError::InvalidPollStatus);
}

std::expected<void, QrLoginError>
QrLoginFlow::loginSucceeded(std::span<const std::uint8_t> a2,
                            std::span<const std::uint8_t> d2,
                            std::span<const std::uint8_t> d2Key) {
    if (state_ != QrLoginState::Confirmed) return std::unexpected(QrLoginError::InvalidState);
    if (!credentials_.replace(a2, d2, d2Key)) {
        return std::unexpected(QrLoginError::InvalidCredentials);
    }
    state_ = QrLoginState::Authenticated;
    return {};
}

std::expected<void, QrLoginError> QrLoginFlow::loginFailed() noexcept {
    if (state_ != QrLoginState::Confirmed) return std::unexpected(QrLoginError::InvalidState);
    credentials_.clear();
    state_ = QrLoginState::Failed;
    return {};
}

std::expected<void, QrLoginError>
QrLoginFlow::loginSucceeded(const wtlogin::Login09ReplyView& response) {
    if (state_ != QrLoginState::Confirmed) return std::unexpected(QrLoginError::InvalidState);
    if (!importLogin09Tickets(response, credentials_)) {
        return std::unexpected(QrLoginError::InvalidCredentials);
    }
    state_ = QrLoginState::Authenticated;
    return {};
}

std::expected<void, QrLoginError>
QrLoginFlow::loginSucceeded(const wtlogin::Login09ReplyView& response,
                            std::span<const std::uint8_t, 16> tgtgtKey) {
    if (state_ != QrLoginState::Confirmed) return std::unexpected(QrLoginError::InvalidState);
    if (!importLogin09Tickets(response, credentials_, tgtgtKey)) {
        return std::unexpected(QrLoginError::InvalidCredentials);
    }
    state_ = QrLoginState::Authenticated;
    return {};
}

std::expected<void, QrLoginError>
QrLoginFlow::restoreAuthenticated(std::span<const std::uint8_t> a2,
                                  std::span<const std::uint8_t> d2,
                                  std::span<const std::uint8_t> d2Key) {
    if (waiting() || state_ == QrLoginState::Confirmed ||
        state_ == QrLoginState::Authenticated || state_ == QrLoginState::Online) {
        return std::unexpected(QrLoginError::InvalidState);
    }
    if (!credentials_.replace(a2, d2, d2Key)) {
        return std::unexpected(QrLoginError::InvalidCredentials);
    }
    inFlight_.reset();
    state_ = QrLoginState::Authenticated;
    return {};
}

std::expected<void, QrLoginError> QrLoginFlow::registrationSucceeded() noexcept {
    if (state_ != QrLoginState::Authenticated) return std::unexpected(QrLoginError::InvalidState);
    state_ = QrLoginState::Online;
    return {};
}

std::expected<void, QrLoginError> QrLoginFlow::cancel() noexcept {
    if (!waiting() && state_ != QrLoginState::Confirmed) {
        return std::unexpected(QrLoginError::InvalidState);
    }
    inFlight_.reset();
    credentials_.clear();
    state_ = QrLoginState::Cancelled;
    return {};
}

void QrLoginFlow::reset() noexcept {
    inFlight_.reset();
    credentials_.clear();
    state_ = QrLoginState::Idle;
}

std::optional<QrLoginFlow::TimePoint> QrLoginFlow::nextPollAt() const noexcept {
    if (!waiting() || inFlight_) return std::nullopt;
    return nextPoll_;
}

std::optional<QrLoginFlow::TimePoint> QrLoginFlow::deadline() const noexcept {
    if (!waiting()) return std::nullopt;
    return deadline_;
}

} // namespace deepsuki::qqnt::session
