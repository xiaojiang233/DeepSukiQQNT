#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/session/qr_login_flow.hpp"
#include "deepsuki/qqnt/wtlogin/login_reply.hpp"

#include <array>
#include <chrono>
#include <utility>

using namespace deepsuki::qqnt::session;
using namespace std::chrono_literals;

TEST_CASE("QR login schedules one poll and gates online state on registration", "[session][qr]") {
    QrLoginFlow flow;
    const QrLoginFlow::TimePoint now{100s};
    REQUIRE(flow.start(now, 30s, 3s));
    REQUIRE(flow.state() == QrLoginState::WaitingForScan);
    REQUIRE(flow.deadline() == now + 30s);
    REQUIRE(flow.nextPollAt() == now);

    const auto first = flow.beginPoll(now);
    REQUIRE(first);
    REQUIRE_FALSE(flow.beginPoll(now));
    REQUIRE_FALSE(flow.nextPollAt());
    REQUIRE(flow.completePoll(*first, QrPollStatus::WaitingForScan, now + 1s));
    REQUIRE(flow.nextPollAt() == now + 4s);
    REQUIRE_FALSE(flow.beginPoll(now + 3s));

    const auto second = flow.beginPoll(now + 4s);
    REQUIRE(second);
    REQUIRE(*second != *first);
    REQUIRE_FALSE(flow.completePoll(*first, QrPollStatus::Confirmed, now + 5s));
    const auto early = flow.completePoll(*second, QrPollStatus::Confirmed, now + 3s);
    REQUIRE_FALSE(early);
    REQUIRE(early.error() == QrLoginError::InvalidTime);
    REQUIRE(flow.completePoll(*second, QrPollStatus::WaitingForConfirmation, now + 5s));
    REQUIRE(flow.state() == QrLoginState::WaitingForConfirmation);
    const auto third = flow.beginPoll(now + 8s);
    REQUIRE(third);
    REQUIRE(flow.completePoll(*third, QrPollStatus::WaitingForScan, now + 8s));
    REQUIRE(flow.state() == QrLoginState::WaitingForConfirmation);
    const auto fourth = flow.beginPoll(now + 11s);
    REQUIRE(fourth);
    REQUIRE(flow.completePoll(*fourth, QrPollStatus::Confirmed, now + 11s));
    REQUIRE(flow.state() == QrLoginState::Confirmed);
    REQUIRE_FALSE(flow.deadline());
    REQUIRE_FALSE(flow.beginPoll(now + 12s));
    REQUIRE_FALSE(flow.registrationSucceeded());

    const std::array<std::uint8_t, 2> a2{1, 2};
    const std::array<std::uint8_t, 2> d2{3, 4};
    const std::array<std::uint8_t, 15> invalidKey{};
    const std::array<std::uint8_t, 16> key{5, 6};
    REQUIRE_FALSE(flow.loginSucceeded(a2, d2, invalidKey));
    REQUIRE(flow.state() == QrLoginState::Confirmed);
    REQUIRE_FALSE(flow.credentials().hasCredentials());
    REQUIRE(flow.loginSucceeded(a2, d2, key));
    REQUIRE(flow.state() == QrLoginState::Authenticated);
    REQUIRE(flow.credentials().hasCredentials());
    REQUIRE(flow.registrationSucceeded());
    REQUIRE(flow.state() == QrLoginState::Online);
    REQUIRE(flow.credentials().hasCredentials());
    REQUIRE_FALSE(flow.start(now + 12s, 30s, 3s));
    REQUIRE_FALSE(flow.cancel());
    flow.reset();
    REQUIRE(flow.state() == QrLoginState::Idle);
    REQUIRE_FALSE(flow.credentials().hasCredentials());
}

TEST_CASE("QR timeout and cancellation invalidate stale poll responses", "[session][qr]") {
    QrLoginFlow flow;
    const QrLoginFlow::TimePoint now{200s};
    REQUIRE_FALSE(flow.start(now, 0s, 1s));
    REQUIRE_FALSE(flow.start(now, 10s, 0s));
    REQUIRE_FALSE(flow.start(now, 10s, 11s));
    REQUIRE_FALSE(flow.start(QrLoginFlow::TimePoint::max() - 1s, 2s, 1s));
    REQUIRE(flow.start(now, 10s, 2s));
    REQUIRE_FALSE(flow.start(now, 10s, 2s));
    const auto expiredPoll = flow.beginPoll(now);
    REQUIRE(expiredPoll);
    const auto late = flow.completePoll(*expiredPoll, QrPollStatus::Confirmed, now + 10s);
    REQUIRE_FALSE(late);
    REQUIRE(late.error() == QrLoginError::Expired);
    REQUIRE(flow.state() == QrLoginState::Expired);
    REQUIRE_FALSE(flow.credentials().hasCredentials());

    REQUIRE(flow.start(now + 11s, 10s, 2s));
    const auto activePoll = flow.beginPoll(now + 11s);
    REQUIRE(activePoll);
    REQUIRE(*activePoll != *expiredPoll);
    REQUIRE_FALSE(flow.completePoll(*expiredPoll, QrPollStatus::Confirmed, now + 12s));
    REQUIRE(flow.cancel());
    REQUIRE(flow.state() == QrLoginState::Cancelled);
    REQUIRE_FALSE(flow.completePoll(*activePoll, QrPollStatus::Confirmed, now + 12s));
    REQUIRE(flow.start(now + 20s, 10s, 2s));
    flow.advance(now + 30s);
    REQUIRE(flow.state() == QrLoginState::Expired);
}

TEST_CASE("QR login handles terminal observations and failed ticket exchange", "[session][qr]") {
    const QrLoginFlow::TimePoint now{300s};
    for (const auto [status, expected] : {
             std::pair{QrPollStatus::Expired, QrLoginState::Expired},
             std::pair{QrPollStatus::Cancelled, QrLoginState::Cancelled},
             std::pair{QrPollStatus::Rejected, QrLoginState::Failed}}) {
        QrLoginFlow flow;
        REQUIRE(flow.start(now, 10s, 1s));
        const auto token = flow.beginPoll(now);
        REQUIRE(token);
        REQUIRE(flow.completePoll(*token, status, now + 1s));
        REQUIRE(flow.state() == expected);
        REQUIRE_FALSE(flow.nextPollAt());
        REQUIRE_FALSE(flow.credentials().hasCredentials());
        REQUIRE(flow.start(now + 2s, 10s, 1s));
    }

    QrLoginFlow flow;
    REQUIRE(flow.start(now, 10s, 1s));
    const auto token = flow.beginPoll(now);
    REQUIRE(token);
    REQUIRE(flow.completePoll(*token, QrPollStatus::Confirmed, now + 1s));
    REQUIRE(flow.loginFailed());
    REQUIRE(flow.state() == QrLoginState::Failed);
    REQUIRE_FALSE(flow.credentials().hasCredentials());
    REQUIRE(flow.start(now + 2s, 10s, 1s));
    const auto malformed = flow.beginPoll(now + 2s);
    REQUIRE(malformed);
    const auto result = flow.completePoll(*malformed, static_cast<QrPollStatus>(255), now + 3s);
    REQUIRE_FALSE(result);
    REQUIRE(result.error() == QrLoginError::InvalidPollStatus);
    REQUIRE(flow.state() == QrLoginState::Failed);
}

TEST_CASE("QR flow imports only a complete successful login reply", "[session][qr][tickets]") {
    QrLoginFlow flow;
    const QrLoginFlow::TimePoint now{400s};
    REQUIRE(flow.start(now, 10s, 1s));
    const auto token = flow.beginPoll(now);
    REQUIRE(token);
    REQUIRE(flow.completePoll(*token, QrPollStatus::Confirmed, now + 1s));
    const std::array<std::uint8_t, 2> a2{1, 2};
    const std::array<std::uint8_t, 2> d2{3, 4};
    const std::array<std::uint8_t, 16> key{5, 6};
    deepsuki::qqnt::wtlogin::Login09ReplyView response;
    response.tlvs = {{0x10a, a2}, {0x143, d2}};
    REQUIRE_FALSE(flow.loginSucceeded(response));
    REQUIRE(flow.state() == QrLoginState::Confirmed);
    REQUIRE_FALSE(flow.credentials().hasCredentials());
    response.tlvs.push_back({0x305, key});
    REQUIRE(flow.loginSucceeded(response));
    REQUIRE(flow.state() == QrLoginState::Authenticated);
    REQUIRE(flow.registrationSucceeded());
    REQUIRE(flow.state() == QrLoginState::Online);
    REQUIRE(flow.credentials().hasCredentials());
    flow.reset();
    REQUIRE_FALSE(flow.credentials().hasCredentials());
}
