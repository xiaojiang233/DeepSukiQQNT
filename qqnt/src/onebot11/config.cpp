#include "deepsuki/qqnt/onebot11/config.hpp"
#include "deepsuki/qqnt/net/http_ws_util.hpp"

#include <trantor/net/InetAddress.h>

#include <algorithm>
#include <unordered_set>

namespace deepsuki::qqnt::onebot11 {

std::expected<std::vector<EndpointConfig>, std::string> parseEndpoints(const nlohmann::json& onebot) {
    if (!onebot.is_object() || !onebot.contains("endpoints") || !onebot["endpoints"].is_array())
        return std::unexpected(std::string("onebot.endpoints must be an array"));
    if (onebot.size() != 1) return std::unexpected(std::string("unknown onebot option; use endpoints"));
    if (onebot["endpoints"].size() > 32) return std::unexpected(std::string("too many OneBot endpoints"));
    const std::unordered_set<std::string> allowed{
        "name", "type", "enabled", "host", "port", "url", "access_token", "post_format",
        "heartbeat_ms", "enable_heartbeats", "reconnect_ms", "webhook_secret",
        "report_self_message"};
    std::unordered_set<std::string> names;
    std::vector<EndpointConfig> endpoints;
    for (const auto& item : onebot["endpoints"]) {
        if (!item.is_object()) return std::unexpected(std::string("endpoint must be an object"));
        for (auto it = item.begin(); it != item.end(); ++it)
            if (!allowed.contains(it.key())) return std::unexpected("unknown endpoint option: " + it.key());
        if (item.contains("enabled") && !item["enabled"].is_boolean())
            return std::unexpected(std::string("endpoint enabled must be boolean"));
        if (item.contains("enabled") && !item["enabled"].get<bool>()) continue;
        if (!item.contains("type") || !item["type"].is_string())
            return std::unexpected(std::string("endpoint type must be a string"));
        EndpointConfig endpoint;
        endpoint.type = item["type"].get<std::string>();
        if (item.contains("name") && !item["name"].is_string())
            return std::unexpected(std::string("endpoint name must be a string"));
        endpoint.name = item.value("name", endpoint.type + "-" + std::to_string(endpoints.size() + 1));
        if (endpoint.name.empty() || !names.insert(endpoint.name).second)
            return std::unexpected(std::string("endpoint names must be nonempty and unique"));
        auto& cfg = endpoint.server;
        cfg.enableHttp = cfg.enableWs = false;
        cfg.enableHeartbeats = false;
        for (const auto* key : {"host", "url", "access_token", "post_format", "webhook_secret"})
            if (item.contains(key) && !item[key].is_string()) return std::unexpected(std::string(key) + " must be a string");
        cfg.host = item.value("host", cfg.host);
        cfg.accessToken = item.value("access_token", std::string{});
        if (cfg.accessToken.find_first_of("\r\n") != std::string::npos)
            return std::unexpected(std::string("access_token must not contain line breaks"));
        cfg.webhookSecret = item.value("webhook_secret", std::string{});
        cfg.postFormat = item.value("post_format", std::string("array"));
        if (cfg.postFormat == "cq") cfg.postFormat = "string";
        if (cfg.postFormat != "array" && cfg.postFormat != "string")
            return std::unexpected(std::string("post_format must be array or cq"));
        for (const auto* key : {"heartbeat_ms", "reconnect_ms"}) {
            if (item.contains(key) && (!item[key].is_number_unsigned() || item[key].get<std::uint64_t>() > 3600000))
                return std::unexpected(std::string(key) + " must be between 0 and 3600000");
        }
        if (item.contains("enable_heartbeats") && !item["enable_heartbeats"].is_boolean())
            return std::unexpected(std::string("enable_heartbeats must be boolean"));
        cfg.enableHeartbeats = item.value("enable_heartbeats", true);
        if (item.contains("report_self_message") && !item["report_self_message"].is_boolean())
            return std::unexpected(std::string("report_self_message must be boolean"));
        cfg.reportSelfMessage = item.value("report_self_message", false);
        cfg.heartbeatIntervalMs = item.value("heartbeat_ms", 30000U);
        cfg.reverseWsReconnectMs = item.value("reconnect_ms", 5000U);
        if (endpoint.type == "http" || endpoint.type == "ws" || endpoint.type == "http_ws") {
            if (item.contains("url") || item.contains("reconnect_ms") || item.contains("webhook_secret"))
                return std::unexpected(std::string("forward endpoint has reverse-only options"));
            const auto defaultPort = endpoint.type == "ws" ? 6700U : 5700U;
            if (item.contains("port") && (!item["port"].is_number_unsigned() || item["port"].get<std::uint64_t>() == 0 || item["port"].get<std::uint64_t>() > 65535))
                return std::unexpected(std::string("endpoint port must be between 1 and 65535"));
            const auto port = static_cast<std::uint16_t>(item.value("port", defaultPort));
            const bool ipv6 = cfg.host.find(':') != std::string::npos;
            if (cfg.host.empty() ||
                (cfg.host != "0.0.0.0" && cfg.host != "::" && trantor::InetAddress(cfg.host, port, ipv6).isUnspecified()))
                return std::unexpected(std::string("listener host must be a numeric IP address"));
            cfg.httpPort = cfg.wsPort = port;
            cfg.enableHttp = endpoint.type != "ws";
            cfg.enableWs = endpoint.type != "http";
            cfg.sharePort = endpoint.type == "http_ws";
        } else if (endpoint.type == "reverse_ws" || endpoint.type == "reverse_http") {
            if (item.contains("host") || item.contains("port") ||
                (endpoint.type == "reverse_ws" && item.contains("webhook_secret")) ||
                (endpoint.type == "reverse_http" && item.contains("reconnect_ms")))
                return std::unexpected(std::string("reverse endpoint has incompatible options"));
            if (!item.contains("url")) return std::unexpected(std::string("reverse endpoint requires url"));
            const auto url = item["url"].get<std::string>();
            const auto parsed = net::parseSimpleUrl(url);
            if (!parsed || url.find_first_of("\r\n \t") != std::string::npos ||
                (endpoint.type == "reverse_ws" && parsed->scheme != "ws" && parsed->scheme != "wss") ||
                (endpoint.type == "reverse_http" && parsed->scheme != "http" && parsed->scheme != "https"))
                return std::unexpected(std::string("invalid reverse endpoint url"));
            if (endpoint.type == "reverse_ws") cfg.reverseWsUrls = {url};
            else cfg.httpPostUrls = {url};
        } else return std::unexpected(std::string("unknown endpoint type"));
        if (cfg.enableHttp || cfg.enableWs) {
            for (const auto& previous : endpoints) {
                const auto& other = previous.server;
                if (!(other.enableHttp || other.enableWs)) continue;
                const bool overlaps = cfg.host == other.host || cfg.host == "0.0.0.0" || other.host == "0.0.0.0" || cfg.host == "::" || other.host == "::";
                if (overlaps && cfg.httpPort == other.httpPort)
                    return std::unexpected(std::string("conflicting OneBot listener ports"));
            }
        }
        endpoints.push_back(std::move(endpoint));
    }
    return endpoints;
}

} // namespace deepsuki::qqnt::onebot11
