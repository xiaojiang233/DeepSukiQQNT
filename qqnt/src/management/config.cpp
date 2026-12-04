#include "deepsuki/qqnt/management/config.hpp"

#include "deepsuki/qqnt/onebot11/config.hpp"
#include "deepsuki/qqnt/net/http_ws_util.hpp"
#include <openssl/evp.h>
#include <openssl/rand.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <unordered_set>
#ifdef _WIN32
#include <windows.h>
#endif

namespace deepsuki::qqnt::management {
namespace {
using Json = nlohmann::json;
struct Document { Json value; std::string revision; };

std::string hex(std::span<const unsigned char> bytes) {
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (auto b : bytes) { out.push_back(digits[b >> 4]); out.push_back(digits[b & 15]); }
    return out;
}

std::expected<Document, std::string> load(const std::string& path) {
    if (path.empty()) return std::unexpected("configuration file is not configured");
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::unexpected("configuration file cannot be read");
    std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() > 1024 * 1024) return std::unexpected("configuration file exceeds size limit");
    auto value = Json::parse(bytes, nullptr, false);
    if (!value.is_object() || !value.contains("onebot"))
        return std::unexpected("configuration file is invalid");
    std::array<unsigned char, 32> digest{};
    unsigned int length = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), digest.data(), &length, EVP_sha256(), nullptr) != 1)
        return std::unexpected("configuration revision failed");
    return Document{std::move(value), hex(std::span(digest.data(), length))};
}

std::expected<void, std::string> atomicWrite(const std::string& path, const std::string& bytes) {
    std::array<unsigned char, 16> random{};
    if (RAND_bytes(random.data(), static_cast<int>(random.size())) != 1)
        return std::unexpected("temporary file creation failed");
    const auto target = std::filesystem::path(path);
    const auto temp = target.parent_path() / (target.filename().string() + "." + hex(random) + ".tmp");
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        std::error_code permissionsError;
        if (out) std::filesystem::permissions(temp,
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
            std::filesystem::perm_options::replace, permissionsError);
        if (!out || permissionsError || !(out << bytes) || !out.flush()) {
            std::error_code ignored; std::filesystem::remove(temp, ignored);
            return std::unexpected("configuration write failed");
        }
    }
    std::error_code ec;
    auto perms = std::filesystem::status(target, ec).permissions();
    if (!ec) std::filesystem::permissions(temp, perms, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return std::unexpected("configuration permissions could not be preserved");
    }
#ifdef _WIN32
    if (!MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::filesystem::remove(temp, ec);
        return std::unexpected("configuration replacement failed");
    }
#else
    std::filesystem::rename(temp, target, ec);
    if (ec) {
        std::filesystem::remove(temp, ec);
        return std::unexpected("configuration replacement failed");
    }
#endif
    return {};
}

std::pair<std::string, bool> redactSignUrl(std::string value);

Json sanitize(Json endpoints) {
    for (auto& item : endpoints) {
        if (!item.is_object()) continue;
        for (const auto* key : {"access_token", "webhook_secret"}) {
            bool set = item.contains(key) && item[key].is_string() && !item[key].get<std::string>().empty();
            item.erase(key);
            item[std::string(key) + "_set"] = set;
        }
        if (item.contains("url") && item["url"].is_string()) {
            auto [safeUrl, hidden] = redactSignUrl(item["url"].get<std::string>());
            item["url"] = safeUrl;
            item["url_secret_hidden"] = hidden;
        }
    }
    return endpoints;
}

std::pair<std::string, bool> redactSignUrl(std::string value) {
    bool hidden = false;
    const auto query = value.find('?');
    const auto fragment = value.find('#');
    const auto suffix = std::min(query, fragment);
    if (suffix != std::string::npos) { value.resize(suffix); hidden = true; }
    const auto scheme = value.find("://");
    if (scheme != std::string::npos) {
        const auto begin = scheme + 3;
        const auto end = value.find('/', begin);
        const auto at = value.find('@', begin);
        if (at != std::string::npos && (end == std::string::npos || at < end)) {
            value.erase(begin, at - begin + 1);
            hidden = true;
        }
    }
    return {std::move(value), hidden};
}
} // namespace

std::pair<std::string, bool> redactSignUrlForDisplay(std::string url) {
    return redactSignUrl(std::move(url));
}

std::expected<Json, std::string> readConfig(const std::string& path) {
    auto doc = load(path);
    if (!doc) return std::unexpected(doc.error());
    auto& onebot = doc->value["onebot"];
    if (!onebot.is_object() || !onebot.contains("endpoints") || !onebot["endpoints"].is_array())
        return std::unexpected("OneBot configuration is invalid");
    std::string signUrl;
    bool signApiKeySet = false;
    if (doc->value.contains("qq") && doc->value["qq"].is_object() &&
        doc->value["qq"].contains("sign_url") && doc->value["qq"]["sign_url"].is_string())
        signUrl = doc->value["qq"]["sign_url"].get<std::string>();
    if (doc->value.contains("qq") && doc->value["qq"].is_object() &&
        doc->value["qq"].contains("sign_api_key") && doc->value["qq"]["sign_api_key"].is_string())
        signApiKeySet = !doc->value["qq"]["sign_api_key"].get<std::string>().empty();
    auto [safeSignUrl, hasQuery] = redactSignUrl(std::move(signUrl));
    return Json{{"revision", doc->revision}, {"endpoints", sanitize(onebot["endpoints"])},
                {"sign_url", safeSignUrl}, {"sign_url_has_query", hasQuery}, {"sign_api_key_set", signApiKeySet}};
}

std::expected<Json, std::string> readSukiSetting(const std::string& path) {
    auto doc = load(path);
    if (!doc) return std::unexpected(doc.error());
    if (doc->value.contains("qq") && !doc->value["qq"].is_object())
        return std::unexpected("QQ configuration is invalid");
    const auto qq = doc->value.value("qq", Json::object());
    if (qq.contains("suki_command") && !qq["suki_command"].is_boolean())
        return std::unexpected("qq.suki_command must be a boolean");
    return Json{{"revision", doc->revision}, {"enabled", qq.value("suki_command", true)}};
}

std::expected<Json, std::string> saveSukiSetting(const std::string& path, const Json& request) {
    if (!request.is_object() || request.size() != 2 || !request.contains("revision") ||
        !request["revision"].is_string() || !request.contains("enabled") || !request["enabled"].is_boolean())
        return std::unexpected("revision and boolean enabled are required");
    auto doc = load(path);
    if (!doc) return std::unexpected(doc.error());
    if (doc->revision != request["revision"].get<std::string>())
        return std::unexpected("configuration revision conflict");
    if (!doc->value.contains("qq")) doc->value["qq"] = Json::object();
    if (!doc->value["qq"].is_object()) return std::unexpected("QQ configuration is invalid");
    doc->value["qq"]["suki_command"] = request["enabled"];
    auto written = atomicWrite(path, doc->value.dump(2) + "\n");
    if (!written) return std::unexpected(written.error());
    return readSukiSetting(path);
}

std::expected<Json, std::string> updateEndpoints(const std::string& path, const Json& request, bool save) {
    if (!request.is_object() || !request.contains("revision") || !request["revision"].is_string() ||
        !request.contains("endpoints") || !request["endpoints"].is_array())
        return std::unexpected("revision and endpoints are required");
    auto doc = load(path);
    if (!doc) return std::unexpected(doc.error());
    if (doc->revision != request["revision"].get<std::string>())
        return std::unexpected("configuration revision conflict");
    if (!doc->value["onebot"].is_object() || !doc->value["onebot"].contains("endpoints") ||
        !doc->value["onebot"]["endpoints"].is_array())
        return std::unexpected("OneBot configuration is invalid");
    Json candidate = request["endpoints"];
    for (auto& endpoint : candidate) {
        if (!endpoint.is_object()) return std::unexpected("endpoint must be an object");
        endpoint.erase("access_token_set");
        endpoint.erase("webhook_secret_set");
        endpoint.erase("url_secret_hidden");
        if (!endpoint.contains("name") || !endpoint["name"].is_string())
            return std::unexpected("endpoint name is required");
        const auto name = endpoint["name"].get<std::string>();
        for (const auto& old : doc->value["onebot"]["endpoints"]) {
            if (!old.is_object() || !old.contains("name") || !old["name"].is_string() || old["name"].get<std::string>() != name) continue;
            if (!endpoint.contains("access_token") && old.contains("access_token"))
                endpoint["access_token"] = old["access_token"];
            // A type change must not carry a reverse-HTTP signing secret onto another endpoint.
            const auto nextType = endpoint.contains("type") && endpoint["type"].is_string()
                ? endpoint["type"].get<std::string>() : std::string{};
            if (nextType == "reverse_http" && !endpoint.contains("webhook_secret") && old.contains("webhook_secret"))
                endpoint["webhook_secret"] = old["webhook_secret"];
            if (old.contains("url") && old["url"].is_string() &&
                endpoint.contains("url") && endpoint["url"].is_string()) {
                const auto oldUrl = old["url"].get<std::string>();
                if (endpoint["url"].get<std::string>() == redactSignUrl(oldUrl).first)
                    endpoint["url"] = oldUrl;
            }
        }
    }
    Json onebot = {{"endpoints", candidate}};
    auto valid = onebot11::parseEndpoints(onebot);
    if (!valid) return std::unexpected(valid.error());
    for (const auto& endpoint : *valid) {
        if ((endpoint.server.enableHttp || endpoint.server.enableWs) &&
            endpoint.server.host != "127.0.0.1" && endpoint.server.host != "::1" &&
            endpoint.server.accessToken.empty())
            return std::unexpected("non-loopback endpoints require an access token");
    }
    if (request.contains("sign_url")) {
        if (!request["sign_url"].is_string()) return std::unexpected("sign_url must be a string");
        const auto url = request["sign_url"].get<std::string>();
        if (!url.empty()) {
            auto parsed = net::parseSimpleUrl(url);
            if (!parsed || (parsed->scheme != "http" && parsed->scheme != "https") ||
                url.find('?') != std::string::npos)
                return std::unexpected("sign_url must be an HTTP(S) URL without query credentials");
        }
        if (!doc->value.contains("qq")) doc->value["qq"] = Json::object();
        if (!doc->value["qq"].is_object()) return std::unexpected("QQ configuration is invalid");
        const auto old = doc->value["qq"].value("sign_url", std::string{});
        const auto oldBase = redactSignUrl(old).first;
        if (url != oldBase) doc->value["qq"]["sign_url"] = url;
    }
    if (request.contains("sign_api_key")) {
        if (!request["sign_api_key"].is_string()) return std::unexpected("sign_api_key must be a string");
        const auto key = request["sign_api_key"].get<std::string>();
        if (key.size() > 512 || std::any_of(key.begin(), key.end(), [](unsigned char c) { return c < 0x21 || c > 0x7e; }))
            return std::unexpected("sign_api_key must contain printable ASCII without spaces");
        if (!doc->value.contains("qq")) doc->value["qq"] = Json::object();
        if (!doc->value["qq"].is_object()) return std::unexpected("QQ configuration is invalid");
        doc->value["qq"]["sign_api_key"] = key;
    }
    if (save) {
        doc->value["onebot"] = std::move(onebot);
        auto written = atomicWrite(path, doc->value.dump(2) + "\n");
        if (!written) return std::unexpected(written.error());
        return readConfig(path);
    }
    return Json{{"valid", true}, {"restart_required", true}};
}
} // namespace deepsuki::qqnt::management
