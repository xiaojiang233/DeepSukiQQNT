#include "deepsuki/qqnt/onebot11/config.hpp"
#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/protocol/system_services.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

using namespace deepsuki::qqnt;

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
