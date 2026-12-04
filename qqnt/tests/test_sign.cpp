#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/sign/qsign_client.hpp"

#include <trantor/net/EventLoop.h>
#include <trantor/net/EventLoopThread.h>
#include <trantor/net/TcpConnection.h>
#include <trantor/net/TcpServer.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <future>
#include <mutex>
#include <string>
#include <thread>

using namespace deepsuki::qqnt;

TEST_CASE("QQNT can use an explicitly configured external signing service", "[sign][external]") {
    const char* url = std::getenv("DEEPSUKI_TEST_QSIGN_URL");
    if (!url || !*url) SKIP("DEEPSUKI_TEST_QSIGN_URL is not set");
    trantor::EventLoopThread thread("external-qsign-test");
    thread.run();
    auto* loop = thread.getLoop();
    {
        sign::QSignClient client(loop);
        const std::string machineId = "000102030405060708090a0b0c0d0e0f";
        std::promise<std::expected<sign::SecurityChannelBatch, std::string>> session;
        client.updateChannelSession(url, "0", machineId, "", std::chrono::seconds{10},
            [&](auto result) { session.set_value(std::move(result)); });
        const auto sessionResult = session.get_future().get();
        REQUIRE(sessionResult.has_value());
        REQUIRE(sessionResult->supported);
        const std::array<std::uint8_t, 8> src{0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
        std::promise<std::expected<sign::QSignResult, std::string>> signedPromise;
        client.signWithTimeout(url, "wtlogin.trans_emp", 4096, src, std::chrono::seconds{10},
            [&](auto result) { signedPromise.set_value(std::move(result)); }, "0", machineId);
        const auto result = signedPromise.get_future().get();
        REQUIRE(result.has_value());
        CHECK_FALSE(result->sign.empty());
        client.closeChannelSession(url, machineId);
    }
    loop->quit();
    thread.wait();
}

TEST_CASE("qsign bounds requests queued while its loop is busy", "[sign][backpressure]") {
    trantor::EventLoopThread thread("qsign-backpressure-test");
    thread.run();
    auto* loop = thread.getLoop();
    std::promise<void> entered;
    std::promise<void> release;
    auto enteredFuture = entered.get_future();
    auto releaseFuture = release.get_future().share();
    std::mutex mutex;
    std::condition_variable cv;
    std::size_t completed = 0;
    std::size_t rejected = 0;
    std::size_t invalid = 0;
    bool wrongThread = false;
    bool enteredOnTime = false;
    bool completedOnTime = false;

    {
        sign::QSignClient client(loop);
        loop->queueInLoop([&entered, releaseFuture] {
            entered.set_value();
            releaseFuture.wait();
        });
        enteredOnTime = enteredFuture.wait_for(std::chrono::seconds(5)) ==
                        std::future_status::ready;
        if (enteredOnTime) {
            const std::array<std::uint8_t, 1> body{0};
            for (int i = 0; i < 65; ++i) {
                client.sign("invalid", "test", i, body,
                            [&](std::expected<sign::QSignResult, std::string> result) {
                    std::lock_guard lock(mutex);
                    wrongThread = wrongThread || !loop->isInLoopThread();
                    if (!result && result.error() == "qsign: too many pending requests") {
                        ++rejected;
                    } else if (!result && result.error() == "qsign: invalid sign URL") {
                        ++invalid;
                    }
                    ++completed;
                    cv.notify_all();
                });
            }
        }
        release.set_value();
        if (enteredOnTime) {
            std::unique_lock lock(mutex);
            completedOnTime = cv.wait_for(lock, std::chrono::seconds(5),
                                           [&] { return completed == 65; });
        }
    }
    loop->quit();
    thread.wait();

    REQUIRE(enteredOnTime);
    REQUIRE(completedOnTime);
    REQUIRE_FALSE(wrongThread);
    REQUIRE(invalid == 64);
    REQUIRE(rejected == 1);
}

TEST_CASE("qsign optional channel endpoints handle 404 fallback and inline channel requests", "[sign][channel]") {
    trantor::EventLoopThread thread("qsign-channel-test");
    thread.run();
    auto* loop = thread.getLoop();

    trantor::TcpServer mockServer(loop, trantor::InetAddress("127.0.0.1", 0), "MockQSignChannel", true, false);
    std::atomic<int> mode{0}; // 0: 404 on /channel/*, 1: 200 on /sign with channel_requests
    mockServer.setRecvMessageCallback(
        [&mode](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
            const std::string raw(buf->peek(), buf->readableBytes());
            buf->retrieveAll();
            if (raw.find("POST /channel/") != std::string::npos && mode.load() == 0) {
                const std::string body = R"({"error":"not found"})";
                conn->send("HTTP/1.1 404 Not Found\r\nContent-Type: application/json\r\nContent-Length: " +
                           std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                conn->shutdown();
                return;
            }
            const std::string body =
                R"({"value":{"sign":"0102","token":"","extra":"0304"},"channel_requests":[{"id":7,"cmd":"trpc.o3.report.Report.SsoReport","data":"abcd"}]})";
            conn->send("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                       std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
            conn->shutdown();
        });

    std::promise<uint16_t> portPromise;
    loop->runInLoop([&] {
        mockServer.start();
        portPromise.set_value(mockServer.address().toPort());
    });
    const uint16_t port = portPromise.get_future().get();
    const std::string signUrl = "http://127.0.0.1:" + std::to_string(port) + "/sign";

    {
        sign::QSignClient client(loop);
        std::promise<std::expected<sign::SecurityChannelBatch, std::string>> sessPromise;
        client.updateChannelSession(
            signUrl, "0", "000102030405060708090a0b0c0d0e0f", "",
            std::chrono::seconds{3},
            [&](auto res) { sessPromise.set_value(std::move(res)); });
        auto sessRes = sessPromise.get_future().get();
        REQUIRE(sessRes.has_value());
        CHECK_FALSE(sessRes->supported);
        CHECK(sessRes->requests.empty());

        std::promise<std::expected<sign::SecurityChannelBatch, std::string>> pollPromise;
        client.pollChannelRequests(
            signUrl, "000102030405060708090a0b0c0d0e0f",
            std::chrono::milliseconds{0}, std::chrono::seconds{3},
            [&](auto res) { pollPromise.set_value(std::move(res)); });
        auto pollRes = pollPromise.get_future().get();
        REQUIRE(pollRes.has_value());
        CHECK_FALSE(pollRes->supported);

        mode.store(1);
        std::promise<std::expected<sign::QSignResult, std::string>> signPromise;
        const std::array<std::uint8_t, 2> src{0x11, 0x22};
        client.signWithTimeout(
            signUrl, "wtlogin.trans_emp", 100, src, std::chrono::seconds{3},
            [&](auto res) { signPromise.set_value(std::move(res)); },
            "0", "000102030405060708090a0b0c0d0e0f");
        auto signRes = signPromise.get_future().get();
        REQUIRE(signRes.has_value());
        CHECK(signRes->sign == std::vector<std::uint8_t>{0x01, 0x02});
        REQUIRE(signRes->channelRequests.size() == 1);
        CHECK(signRes->channelRequests[0].id == 7);
        CHECK(signRes->channelRequests[0].command == "trpc.o3.report.Report.SsoReport");
        CHECK(signRes->channelRequests[0].payload == std::vector<std::uint8_t>{0xAB, 0xCD});
    }

    std::promise<void> stopPromise;
    loop->runInLoop([&] {
        mockServer.stop();
        stopPromise.set_value();
    });
    stopPromise.get_future().get();
    loop->quit();
    thread.wait();
}

TEST_CASE("qsign sends the API key on signing and every channel endpoint", "[sign][auth]") {
    trantor::EventLoopThread thread("qsign-auth-test");
    thread.run();
    auto* loop = thread.getLoop();
    trantor::TcpServer mock(loop, trantor::InetAddress("127.0.0.1", 0), "auth-mock", true, false);
    std::atomic<int> authorized{0}, unauthorized{0};
    mock.setRecvMessageCallback([&](const trantor::TcpConnectionPtr& conn, trantor::MsgBuffer* buf) {
        const std::string request(buf->peek(), buf->readableBytes());
        buf->retrieveAll();
        if (request.find("Authorization: Bearer fixture-key\r\n") == std::string::npos) {
            ++unauthorized;
            const std::string body = R"({"error":"unauthorized"})";
            conn->send("HTTP/1.1 401 Unauthorized\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        } else {
            ++authorized;
            const std::string body = request.find("POST /sign ") != std::string::npos
                ? R"({"value":{"sign":"0102","token":"","extra":""}})"
                : R"({"ok":true,"requests":[]})";
            conn->send("HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
        }
        conn->shutdown();
    });
    std::promise<uint16_t> portPromise;
    loop->runInLoop([&] { mock.start(); portPromise.set_value(mock.address().toPort()); });
    const auto port = portPromise.get_future().get();
    const std::string url = "http://127.0.0.1:" + std::to_string(port) + "/sign";
    const std::array<std::uint8_t, 1> src{1};
    {
        sign::QSignClient client(loop, "fixture-key");
        std::promise<std::expected<sign::QSignResult, std::string>> signPromise;
        client.sign(url, "test", 1, src, [&](auto result) { signPromise.set_value(std::move(result)); });
        REQUIRE(signPromise.get_future().get().has_value());
        std::promise<std::expected<sign::SecurityChannelBatch, std::string>> sessionPromise;
        client.updateChannelSession(url, "0", "00000000000000000000000000000000", "", std::chrono::seconds(3),
            [&](auto result) { sessionPromise.set_value(std::move(result)); });
        REQUIRE(sessionPromise.get_future().get().has_value());
        std::promise<std::expected<sign::SecurityChannelBatch, std::string>> pollPromise;
        client.pollChannelRequests(url, "00000000000000000000000000000000", std::chrono::milliseconds(0), std::chrono::seconds(3),
            [&](auto result) { pollPromise.set_value(std::move(result)); });
        REQUIRE(pollPromise.get_future().get().has_value());
        std::promise<std::expected<sign::SecurityChannelBatch, std::string>> completePromise;
        client.completeChannelRequest(url, "00000000000000000000000000000000", 1, true, "ok", {}, std::chrono::seconds(3),
            [&](auto result) { completePromise.set_value(std::move(result)); });
        REQUIRE(completePromise.get_future().get().has_value());
        client.closeChannelSession(url, "00000000000000000000000000000000");
        for (int i = 0; i < 50 && authorized.load() < 5; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CHECK(authorized.load() == 5);
    }
    {
        sign::QSignClient client(loop, "wrong-key");
        std::promise<std::expected<sign::QSignResult, std::string>> promise;
        client.sign(url, "test", 1, src, [&](auto result) { promise.set_value(std::move(result)); });
        const auto result = promise.get_future().get();
        REQUIRE_FALSE(result.has_value());
        CHECK(unauthorized.load() == 1);
    }
    {
        sign::QSignClient client(loop, "bad\r\nInjected: value");
        std::promise<std::expected<sign::QSignResult, std::string>> promise;
        client.sign(url, "test", 1, src, [&](auto result) { promise.set_value(std::move(result)); });
        const auto result = promise.get_future().get();
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error() == "qsign: invalid API key");
        CHECK(unauthorized.load() == 1);
    }
    std::promise<void> stopped;
    loop->runInLoop([&] { mock.stop(); stopped.set_value(); });
    stopped.get_future().get();
    loop->quit();
    thread.wait();
}
