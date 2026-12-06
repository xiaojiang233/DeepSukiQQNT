#include <catch2/catch_test_macros.hpp>

#include "deepsuki/qqnt/logging/console_logger.hpp"

#include <sstream>
#include <string>

using namespace deepsuki::qqnt::logging;

TEST_CASE("ConsoleLogger formats plain and colored lines consistently", "[logging]") {
    std::ostringstream out;
    std::ostringstream err;

    ConsoleLogger plain(out, err, ColorMode::Never);
    EventLog webuiLog(8);

    plain.record(&webuiLog, Level::Success, "session", "Online! UIN=10001 Nickname=Suki", "QQ 会话已上线");
    plain.error("login", "Failed (code=45): denied");
    plain.message(12, true, 999888, 10001, "Alice", "hello");
    plain.message(13, false, 10002, 10002, "Bob", "hi");

    const std::string outText = out.str();
    const std::string errText = err.str();
    REQUIRE(outText.find("\x1b[") == std::string::npos);
    REQUIRE(errText.find("\x1b[") == std::string::npos);
    REQUIRE(outText.find("[session] Online! UIN=10001 Nickname=Suki") != std::string::npos);
    REQUIRE(outText.find("[msg#12] [group:999888] 10001(Alice): hello") != std::string::npos);
    REQUIRE(outText.find("[msg#13] [private:10002] (Bob): hi") != std::string::npos);
    REQUIRE(errText.find("[login] Failed (code=45): denied") != std::string::npos);

    const auto snap = webuiLog.snapshot();
    REQUIRE(snap["items"].size() == 1);
    REQUIRE(snap["items"][0]["level"] == "info");
    REQUIRE(snap["items"][0]["source"] == "qqnt");
    REQUIRE(snap["items"][0]["message"] == "QQ 会话已上线");

    std::ostringstream cOut;
    std::ostringstream cErr;
    ConsoleLogger colored(cOut, cErr, ColorMode::Always);
    colored.success("session", "Online! UIN=10001 Nickname=Suki");
    colored.event("notice", "group_poke");
    colored.warn("qr", "QR code expired.");
    colored.error("config", "bad port");

    REQUIRE(cOut.str().find("\x1b[1;32m[session]\x1b[0m \x1b[1;32mOnline!\x1b[0m") != std::string::npos);
    REQUIRE(cOut.str().find("\x1b[1;35m[notice]\x1b[0m") != std::string::npos);
    REQUIRE(cErr.str().find("\x1b[1;33m[qr]\x1b[0m") != std::string::npos);
    REQUIRE(cErr.str().find("\x1b[1;31m[config]\x1b[0m") != std::string::npos);
}
