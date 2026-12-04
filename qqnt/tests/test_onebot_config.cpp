#include "deepsuki/qqnt/onebot11/config.hpp"
#include "deepsuki/qqnt/management/config.hpp"
#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>

using namespace deepsuki::qqnt;

TEST_CASE("management suki setting preserves other configuration and checks revision") {
    const auto path = std::filesystem::temp_directory_path() /
        ("deepsuki-suki-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ec; std::filesystem::remove(path, ec); } } cleanup{path};
    { std::ofstream out(path); out << R"({"onebot":{"endpoints":[]},"qq":{"guid":"keep","sign_api_key":"secret"}})"; }
    auto current = management::readSukiSetting(path.string());
    REQUIRE(current);
    CHECK((*current)["enabled"] == true);
    nlohmann::json request = {{"revision", (*current)["revision"]}, {"enabled", false}};
    auto saved = management::saveSukiSetting(path.string(), request);
    REQUIRE(saved);
    CHECK((*saved)["enabled"] == false);
    CHECK_FALSE(management::saveSukiSetting(path.string(), request));
    request["revision"] = (*saved)["revision"];
    request["enabled"] = "true";
    CHECK_FALSE(management::saveSukiSetting(path.string(), request));
    std::ifstream in(path);
    const auto stored = nlohmann::json::parse(in);
    CHECK(stored["qq"]["guid"] == "keep");
    CHECK(stored["qq"]["sign_api_key"] == "secret");
    CHECK(stored["qq"]["suki_command"] == false);
}
TEST_CASE("management configuration protects secrets and detects conflicts") {
    const auto path = std::filesystem::temp_directory_path() /
        ("deepsuki-config-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ec; std::filesystem::remove(path, ec); } } cleanup{path};
    {
        std::ofstream out(path);
        out << R"({"onebot":{"endpoints":[{"name":"api","type":"http","host":"127.0.0.1","port":5700,"access_token":"secret"},{"name":"reverse","type":"reverse_ws","url":"ws://127.0.0.1:9999/ws?token=private"}]},"qq":{"guid":"unchanged","sign_url":"http://127.0.0.1:18080/sign?token=private","sign_api_key":"sign-secret"}})";
    }
    auto current = management::readConfig(path.string());
    REQUIRE(current.has_value());
    CHECK((*current)["endpoints"][0]["access_token_set"] == true);
    CHECK_FALSE((*current)["endpoints"][0].contains("access_token"));
    CHECK((*current)["sign_url"] == "http://127.0.0.1:18080/sign");
    CHECK((*current)["sign_url_has_query"] == true);
    CHECK((*current)["sign_api_key_set"] == true);
    CHECK_FALSE(current->contains("sign_api_key"));
    CHECK((*current)["endpoints"][1]["url"] == "ws://127.0.0.1:9999/ws");
    CHECK((*current)["endpoints"][1]["url_secret_hidden"] == true);
    auto proposal = *current;
    proposal["endpoints"][0]["port"] = std::uint64_t{5701};
    auto validation = management::updateEndpoints(path.string(), proposal, false);
    INFO((validation ? "valid" : validation.error()));
    REQUIRE(validation.has_value());
    REQUIRE(management::updateEndpoints(path.string(), proposal, true).has_value());
    std::ifstream in(path);
    auto stored = nlohmann::json::parse(in);
    in.close();
    CHECK(stored["qq"]["guid"] == "unchanged");
    CHECK(stored["qq"]["sign_url"] == "http://127.0.0.1:18080/sign?token=private");
    CHECK(stored["qq"]["sign_api_key"] == "sign-secret");
    CHECK(stored["onebot"]["endpoints"][1]["url"] == "ws://127.0.0.1:9999/ws?token=private");
    CHECK(stored["onebot"]["endpoints"][0]["access_token"] == "secret");
    CHECK(stored["onebot"]["endpoints"][0]["port"] == 5701);
    CHECK_FALSE(management::updateEndpoints(path.string(), proposal, true).has_value());
    auto next = management::readConfig(path.string());
    REQUIRE(next.has_value());
    (*next)["sign_api_key"] = "";
    REQUIRE(management::updateEndpoints(path.string(), *next, true).has_value());
    next = management::readConfig(path.string());
    REQUIRE(next.has_value());
    CHECK((*next)["sign_api_key_set"] == false);
    (*next)["endpoints"][0]["host"] = "0.0.0.0";
    (*next)["endpoints"][0]["access_token"] = "";
    CHECK_FALSE(management::updateEndpoints(path.string(), *next, true).has_value());
}

TEST_CASE("endpoint type changes do not keep reverse-only secrets") {
    const auto path = std::filesystem::temp_directory_path() /
        ("deepsuki-config-type-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".json");
    struct Cleanup { std::filesystem::path path; ~Cleanup() { std::error_code ec; std::filesystem::remove(path, ec); } } cleanup{path};
    {
        std::ofstream out(path);
        out << R"({"onebot":{"endpoints":[{"name":"reports","type":"reverse_http","url":"https://example.test/event","access_token":"keep-me","webhook_secret":"sign-me"}]},"qq":{"guid":"device-stays"}})";
    }
    auto current = management::readConfig(path.string());
    REQUIRE(current.has_value());
    CHECK((*current)["endpoints"][0]["webhook_secret_set"] == true);
    REQUIRE(management::updateEndpoints(path.string(), *current, true).has_value());
    {
        std::ifstream in(path);
        const auto stored = nlohmann::json::parse(in);
        CHECK(stored["onebot"]["endpoints"][0]["webhook_secret"] == "sign-me");
        CHECK(stored["qq"]["guid"] == "device-stays");
    }
    auto changed = management::readConfig(path.string());
    REQUIRE(changed.has_value());
    auto& endpoint = (*changed)["endpoints"][0];
    endpoint["type"] = "http";
    endpoint.erase("url");
    endpoint.erase("url_secret_hidden");
    endpoint["host"] = "127.0.0.1";
    endpoint["port"] = std::uint64_t{5710};
    endpoint["post_format"] = "array";
    endpoint["heartbeat_ms"] = std::uint64_t{15000};
    endpoint["enable_heartbeats"] = false;
    endpoint["report_self_message"] = true;
    auto saved = management::updateEndpoints(path.string(), *changed, true);
    INFO((saved ? "valid" : saved.error()));
    REQUIRE(saved.has_value());
    std::ifstream in(path);
    const auto stored = nlohmann::json::parse(in);
    const auto& written = stored["onebot"]["endpoints"][0];
    CHECK(written["type"] == "http");
    CHECK(written["access_token"] == "keep-me");
    CHECK(written["post_format"] == "array");
    CHECK(written["heartbeat_ms"] == 15000);
    CHECK(written["enable_heartbeats"] == false);
    CHECK(written["report_self_message"] == true);
    CHECK_FALSE(written.contains("webhook_secret"));
    CHECK_FALSE(written.contains("url"));
    CHECK(stored["qq"]["guid"] == "device-stays");
}

TEST_CASE("endpoint configuration supports independent transports and formats") {
    const auto input = nlohmann::json::parse(R"({"endpoints":[
        {"name":"api","type":"http","host":"127.0.0.1","port":5700,"access_token":"a"},
        {"name":"events","type":"ws","host":"127.0.0.1","port":6700,"post_format":"cq","report_self_message":true},
        {"name":"combined","type":"http_ws","host":"127.0.0.1","port":7700},
        {"name":"connect","type":"reverse_ws","url":"wss://example.test/ws","reconnect_ms":1500},
        {"name":"report","type":"reverse_http","url":"https://example.test/event","webhook_secret":"b"},
        {"name":"off","type":"ws","enabled":false}
    ]})");
    auto parsed = onebot11::parseEndpoints(input);
    REQUIRE(parsed.has_value());
    REQUIRE(parsed->size() == 5);
    CHECK((*parsed)[0].server.enableHttp);
    CHECK_FALSE((*parsed)[0].server.enableWs);
    CHECK_FALSE((*parsed)[0].server.reportSelfMessage);
    CHECK((*parsed)[1].server.reportSelfMessage);
    CHECK((*parsed)[1].server.postFormat == "string");
    CHECK((*parsed)[1].server.enableWs);
    CHECK((*parsed)[2].server.sharePort);
    CHECK((*parsed)[3].server.reverseWsUrls[0] == "wss://example.test/ws");
    CHECK((*parsed)[4].server.httpPostUrls[0] == "https://example.test/event");
    CHECK((*parsed)[4].server.webhookSecret == "b");
}

TEST_CASE("endpoint configuration rejects invalid and conflicting settings") {
    const auto parse = [](std::string_view value) { return onebot11::parseEndpoints(nlohmann::json::parse(value)); };
    CHECK_FALSE(parse(R"({"endpoints":[{"type":"ws","port":70000}]})"));
    CHECK_FALSE(parse(R"({"endpoints":[{"type":"reverse_ws","url":"http://localhost"}]})"));
    CHECK_FALSE(parse(R"({"endpoints":[{"type":"http","post_format":"garbage"}]})"));
    CHECK_FALSE(parse(R"({"endpoints":[{"type":"ws","port":5700},{"type":"http","port":5700}]})"));
    CHECK_FALSE(parse(R"({"endpoints":[{"type":"http","bogus":1}]})"));
    CHECK_FALSE(parse(R"({"endpoints":[{"type":"http","report_self_message":"yes"}]})"));
    CHECK_FALSE(parse(R"({"endpoints":[{"type":"http","host":"not-an-address"}]})"));
    CHECK_FALSE(parse(R"({"endpoints":[{"type":"reverse_ws","url":"ws://localhost","access_token":"bad\nheader"}]})"));
    CHECK_FALSE(parse(R"({"http_port":5700})"));
}

TEST_CASE("input status uses the required envelope and peer identity") {
    auto envelope = protocol::decodeOidb(protocol::buildInputStatusOidb("u_fixture", 1));
    REQUIRE(envelope.has_value());
    CHECK(envelope->command == 0xcd4);
    CHECK(envelope->service == 1);
    codec::ProtoReader outer(envelope->body);
    std::uint32_t field = 0, wire = 0;
    REQUIRE(outer.nextField(field, wire));
    REQUIRE(field == 1);
    std::span<const std::uint8_t> nested;
    REQUIRE(outer.readBytes(nested));
    codec::ProtoReader reader(nested);
    REQUIRE(reader.nextField(field, wire));
    CHECK(field == 1);
    std::string uid;
    REQUIRE(reader.readString(uid));
    CHECK(uid == "u_fixture");
    REQUIRE(reader.nextField(field, wire));
    CHECK(field == 2);
    std::uint32_t value = 99;
    REQUIRE(reader.readU32(value));
    CHECK(value == 0);
    REQUIRE(reader.nextField(field, wire));
    CHECK(field == 3);
    REQUIRE(reader.readU32(value));
    CHECK(value == 1);
}
