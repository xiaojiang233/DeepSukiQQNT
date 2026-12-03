#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/session/credential_store.hpp"

#include <algorithm>
#include <array>
#include <type_traits>
#include <vector>

using namespace deepsuki::qqnt;

TEST_CASE("session credentials validate and retain the last accepted set", "[session][credentials]") {
    static_assert(!std::is_copy_constructible_v<session::CredentialStore>);
    static_assert(!std::is_move_constructible_v<session::CredentialStore>);
    session::CredentialStore store;
    const std::array<std::uint8_t, 3> a2{1, 2, 3};
    const std::array<std::uint8_t, 2> d2{4, 5};
    const std::array<std::uint8_t, 16> key{6, 7, 8};
    const std::array<std::uint8_t, 15> shortKey{};

    REQUIRE_FALSE(store.hasCredentials());
    REQUIRE(store.a2().empty());
    REQUIRE(store.d2Key().empty());
    REQUIRE(store.replace(a2, d2, key).has_value());
    REQUIRE(store.hasCredentials());
    REQUIRE(std::ranges::equal(store.a2(), a2));
    REQUIRE(std::ranges::equal(store.d2(), d2));
    REQUIRE(std::ranges::equal(store.d2Key(), key));

    auto result = store.replace({}, d2, key);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error() == session::CredentialError::EmptyA2);
    result = store.replace(a2, {}, key);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error() == session::CredentialError::EmptyD2);
    result = store.replace(a2, d2, shortKey);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error() == session::CredentialError::InvalidD2KeyLength);
    const std::vector<std::uint8_t> oversized(4097, 0);
    result = store.replace(oversized, d2, key);
    REQUIRE_FALSE(result.has_value());
    REQUIRE(result.error() == session::CredentialError::TicketTooLarge);
    REQUIRE(std::ranges::equal(store.a2(), a2));
    REQUIRE(std::ranges::equal(store.d2(), d2));
    REQUIRE(std::ranges::equal(store.d2Key(), key));

    // Replacing from the store's own views must remain safe.
    REQUIRE(store.replace(store.a2(), store.d2(), store.d2Key()).has_value());
    REQUIRE(std::ranges::equal(store.a2(), a2));
    store.clear();
    REQUIRE_FALSE(store.hasCredentials());
    REQUIRE(store.a2().empty());
    REQUIRE(store.d2().empty());
    REQUIRE(store.d2Key().empty());
}
