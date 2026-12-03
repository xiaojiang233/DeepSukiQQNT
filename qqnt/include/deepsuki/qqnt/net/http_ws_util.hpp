#pragma once

#include <trantor/net/TcpConnection.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace deepsuki::qqnt::net {

struct HttpRequest {
    std::string method;
    std::string path;
    std::unordered_map<std::string, std::string> query;
    std::unordered_map<std::string, std::string> headers;
    std::string body;
};

struct ParsedEndpointUrl {
    std::string scheme;
    std::string host;
    uint16_t port{80};
    std::string path{"/"};
};

[[nodiscard]] std::string toLowerAscii(std::string_view sv);
[[nodiscard]] std::string trimAscii(std::string_view sv);
[[nodiscard]] std::string urlDecode(std::string_view in);
[[nodiscard]] std::string base64Encode(std::span<const uint8_t> data);
[[nodiscard]] std::string computeWsAcceptKey(std::string_view clientKey);
[[nodiscard]] std::optional<ParsedEndpointUrl> parseSimpleUrl(std::string_view url);
[[nodiscard]] std::unordered_map<std::string, std::string> parseFormOrQuery(std::string_view raw);

[[nodiscard]] std::optional<HttpRequest> tryConsumeHttpRequest(std::string& buf, bool& malformed);

void sendHttpJsonResponse(
    const trantor::TcpConnectionPtr& conn,
    int statusCode,
    std::string_view reason,
    std::string_view jsonBody,
    bool closeConnection = true);

[[nodiscard]] std::vector<uint8_t> encodeWsFrame(
    uint8_t opcode,
    std::span<const uint8_t> payload,
    bool mask);
void sendWsText(const trantor::TcpConnectionPtr& conn, std::string_view text, bool mask = false);
void sendWsPong(
    const trantor::TcpConnectionPtr& conn,
    std::span<const uint8_t> payload,
    bool mask = false);
void sendWsClose(const trantor::TcpConnectionPtr& conn, bool mask = false);

struct WsReaderState {
    bool hasPartial{false};
    uint8_t partialOpcode{0};
    std::vector<uint8_t> fragmentBuf;
};

void drainWsFrames(
    const trantor::TcpConnectionPtr& conn,
    std::string& buf,
    WsReaderState& state,
    bool maskOutgoing,
    const std::function<void(std::string_view)>& onTextFrame);

// Returns true if authorized; otherwise sets outHttpStatus to 401 (missing) or 403 (mismatch).
[[nodiscard]] bool checkBearerOrQueryToken(
    const HttpRequest& req,
    std::string_view expectedToken,
    int& outHttpStatus);

}  // namespace deepsuki::qqnt::net
