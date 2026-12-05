#include "deepsuki/qqnt/logging/event_log.hpp"
#include "deepsuki/qqnt/onebot11/cq_codec.hpp"
#include "deepsuki/qqnt/onebot11/config.hpp"
#include "deepsuki/qqnt/onebot11/server.hpp"
#include "deepsuki/qqnt/management/config.hpp"
#include "deepsuki/qqnt/net/http_ws_util.hpp"
#include "deepsuki/qqnt/version.hpp"
#include "deepsuki/qqnt/platform/profile.hpp"
#include "deepsuki/qqnt/runtime/bot_client.hpp"
#include "deepsuki/qqnt/session/bot_session.hpp"
#include "deepsuki/qqnt/session/keystore_file.hpp"
#include "deepsuki/qqnt/util/qr_code.hpp"

#include <nlohmann/json.hpp>
#include <trantor/net/EventLoopThread.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

using namespace deepsuki::qqnt;

std::mutex gStopMutex;
std::condition_variable gStopCv;
std::atomic<bool> gStopRequested{false};
std::atomic<int> gExitCode{0};

void requestStop(int exitCode = 0) {
    if (exitCode != 0) {
        gExitCode.store(exitCode);
    }
    if (!gStopRequested.exchange(true)) {
        gStopCv.notify_all();
    }
}

#ifdef _WIN32
BOOL WINAPI consoleCtrlHandler(DWORD ctrlType) {
    switch (ctrlType) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            requestStop(0);
            return TRUE;
        default:
            return FALSE;
    }
}

bool initConsoleOutput() {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD mode = 0;
    if (!GetConsoleMode(hOut, &mode)) {
        return false;
    }
#ifdef ENABLE_VIRTUAL_TERMINAL_PROCESSING
    SetConsoleMode(hOut, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#endif
    return true;
}
#else
void posixSignalHandler(int) {
    requestStop(0);
}

bool initConsoleOutput() {
    return ::isatty(STDOUT_FILENO) != 0;
}
#endif

std::string sanitizeForLog(std::string_view input, std::size_t maxLen = 120) {
    std::string out;
    out.reserve(std::min(input.size(), maxLen));
    for (const unsigned char ch : input) {
        if (out.size() >= maxLen) {
            out.append("...");
            break;
        }
        if (ch == '\r' || ch == '\n' || ch == '\t') {
            out.push_back(' ');
        } else if (ch < 0x20 || ch == 0x7F) {
            continue;
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

std::string sanitizeKickText(std::string text, std::size_t maxLen) {
    constexpr std::string_view hidden = "[链接已隐藏]";
    for (std::size_t scheme = text.find("://"); scheme != std::string::npos;) {
        auto begin = scheme;
        while (begin > 0) {
            const char ch = text[begin - 1];
            if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                  (ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '.')) break;
            --begin;
        }
        const auto end = text.find_first_of(" \r\n\t<>\"'", scheme + 3);
        text.replace(begin, end == std::string::npos ? end : end - begin, hidden);
        scheme = text.find("://", begin + hidden.size());
    }
    if (text.size() > maxLen) {
        auto end = maxLen;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
        text.resize(end);
        text.append("...");
    }
    return sanitizeForLog(text, text.size());
}

std::string toHex(std::span<const std::uint8_t> data) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(data.size() * 2);
    for (const std::uint8_t b : data) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 0x0F]);
    }
    return out;
}

std::optional<std::array<std::uint8_t, 16>> parseGuidHex(std::string_view hex) {
    std::string clean;
    clean.reserve(32);
    for (const char c : hex) {
        if (c == '-' || c == ' ') continue;
        clean.push_back(c);
    }
    if (clean.size() != 32) {
        return std::nullopt;
    }
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::array<std::uint8_t, 16> out{};
    for (std::size_t i = 0; i < 16; ++i) {
        const int hi = nibble(clean[i * 2]);
        const int lo = nibble(clean[i * 2 + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        out[i] = static_cast<std::uint8_t>((hi << 4) | lo);
    }
    return out;
}

bool parseHostPort(std::string_view text, std::string& host, std::uint16_t& port) {
    const auto colon = text.rfind(':');
    if (colon == std::string_view::npos || colon == 0 || colon + 1 >= text.size()) {
        return false;
    }
    try {
        const auto p = std::stoul(std::string(text.substr(colon + 1)));
        if (p == 0 || p > 65535) return false;
        host = std::string(text.substr(0, colon));
        port = static_cast<std::uint16_t>(p);
        return true;
    } catch (...) {
        return false;
    }
}

struct ServerCliOptions {
    onebot11::OneBot11Config ob11;
    std::vector<onebot11::EndpointConfig> endpoints;
    bool configuredEndpoints{false};
    bool checkConfig{false};

    std::string platformName{"linux-latest"};
    std::string deviceName{"DeepSuki-QQNT"};
    std::string guidHex;
    std::string signUrl{std::string(platform::kDefaultQSignUrl)};
    bool signUrlFromCli{false};
    std::string signApiKey;
    std::string msfHost{std::string(platform::kMsfHost)};
    std::uint16_t msfPort{platform::kMsfPort};
    std::string proxyHost;
    std::uint16_t proxyPort{0};
    int qrLifetimeSeconds{120};
    int pollIntervalSeconds{2};
    int ssoHeartbeatSeconds{270};

    std::string keystorePath;
    bool autoLogin{true};
    bool deferLogin{false};
    bool sukiCommand{true};
    bool sukiCommandForcedOff{false};
    std::string qrFile{"qrcode.png"};
    bool keepQr{false};
    bool qrAscii{false};
    bool qrNoColor{false};
    bool qrColorExplicit{false};
    bool autoRefresh{true};
    int maxRefresh{5};

    std::string configPath;
    std::string initConfigPath;
};

void printUsage() {
    std::cout
        << "usage: qqnt_onebot [options]\n"
        << "\nOneBot 11 options:\n"
        << "  --config PATH              load JSON configuration file\n"
        << "  --init-config PATH         write template JSON config (with random GUID) and exit\n"
        << "  --check-config             validate configuration and exit\n"
        << "  --host IP                  OneBot 11 listen address (default 127.0.0.1)\n"
        << "  --http-port PORT           OneBot 11 HTTP API port (default 5700)\n"
        << "  --ws-port PORT             OneBot 11 Forward WebSocket port (default 6700)\n"
        << "  --share-port               serve HTTP API and Forward WebSocket on --http-port\n"
        << "  --no-http                  disable OneBot 11 HTTP API listener\n"
        << "  --no-ws                    disable OneBot 11 Forward WebSocket listener\n"
        << "  --token TOKEN              OneBot 11 access_token\n"
        << "  --post-format FMT          message format: array | cq (default array)\n"
        << "  --reverse-ws URL           add Reverse WebSocket URL (repeatable)\n"
        << "  --webhook URL              add HTTP Webhook POST URL (repeatable)\n"
        << "  --webhook-secret SECRET    HMAC-SHA1 secret for HTTP Webhooks\n"
        << "  --heartbeat-ms N           OneBot heartbeat interval ms (default 30000)\n"
        << "  --no-heartbeat             disable OneBot meta heartbeat events\n"
        << "\nQQ & QR login options:\n"
        << "  --sign-url URL             qsign URL (default http://127.0.0.1:18080/sign)\n"
        << "                             API key: DEEPSUKI_QSIGN_API_TOKEN or qq.sign_api_key\n"
        << "  --msf-host HOST            QQ MSF host (default msfwifi.3g.qq.com)\n"
        << "  --msf-port PORT            QQ MSF port (default 8080)\n"
        << "  --proxy HOST:PORT          optional HTTP CONNECT proxy (default direct)\n"
        << "  --platform P               linux-latest | windows-latest | linux | windows | macos (default linux-latest)\n"
        << "  --device-name NAME         virtual device name (default DeepSuki-QQNT)\n"
        << "  --guid 32_HEX              fixed 16-byte device GUID in hex\n"
        << "  --keystore PATH            login ticket file (default keystore.json beside --config)\n"
        << "  --no-auto-login            ignore a saved keystore and always show a QR code\n"
        << "  --defer-login              wait for a management request before starting QR login\n"
        << "  --no-suki-command          disable the built-in #suki status command\n"
        << "  --qr-file PATH             output QR PNG path (default qrcode.png)\n"
        << "  --keep-qr                  do not delete QR PNG after login finishes\n"
        << "  --qr-ascii                 render terminal QR with 7-bit ASCII (#^.)\n"
        << "  --qr-no-color              render Unicode half-blocks without ANSI colors\n"
        << "  --qr-color                 force ANSI high-contrast terminal QR colors\n"
        << "  --no-auto-refresh          stop instead of refreshing when QR expires\n"
        << "  --max-refresh N            max automatic QR refreshes on expiry (default 5)\n";
}

nlohmann::json buildConfigJson(const ServerCliOptions& opt) {
    return {
        {"onebot", {{"endpoints", nlohmann::json::array({
            {{"name", "http"}, {"type", "http"}, {"host", "127.0.0.1"}, {"port", 5700},
             {"access_token", ""}, {"report_self_message", false}},
            {{"name", "ws"}, {"type", "ws"}, {"host", "127.0.0.1"}, {"port", 6700},
             {"access_token", ""}, {"post_format", "array"}, {"heartbeat_ms", 30000},
             {"report_self_message", false}},
            {{"name", "reverse-ws"}, {"type", "reverse_ws"}, {"enabled", false},
             {"url", "ws://127.0.0.1:8082/ws"}, {"access_token", ""}, {"post_format", "array"},
             {"reconnect_ms", 5000}, {"report_self_message", false}},
            {{"name", "reverse-http"}, {"type", "reverse_http"}, {"enabled", false},
             {"url", "http://127.0.0.1:8080/onebot"}, {"access_token", ""}, {"webhook_secret", ""},
             {"post_format", "array"}, {"report_self_message", false}}
        })}}},
        {"qq", {
            {"platform", opt.platformName},
            {"device_name", opt.deviceName},
            {"guid", opt.guidHex},
            {"keystore", opt.keystorePath.empty() ? "keystore.json" : opt.keystorePath},
            {"auto_login", opt.autoLogin},
            {"suki_command", opt.sukiCommand},
            {"sign_url", opt.signUrl},
            {"sign_api_key", ""},
            {"msf_host", opt.msfHost},
            {"msf_port", opt.msfPort},
            {"proxy", opt.proxyHost.empty() ? "" : (opt.proxyHost + ":" + std::to_string(opt.proxyPort))},
            {"qr_lifetime_seconds", opt.qrLifetimeSeconds},
            {"qr_poll_interval_seconds", opt.pollIntervalSeconds},
            {"heartbeat_seconds", opt.ssoHeartbeatSeconds},
        }},
        {"qr", {
            {"file", opt.qrFile},
            {"keep_file", opt.keepQr},
            {"style", opt.qrAscii ? "ascii" : (opt.qrNoColor ? "plain" : "color")},
            {"auto_refresh", opt.autoRefresh},
            {"max_refresh", opt.maxRefresh},
        }},
    };
}

bool applyConfigJson(const std::string& path, ServerCliOptions& opt, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "could not open config file: " + path;
        return false;
    }
    const auto j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        error = "invalid JSON config file: " + path;
        return false;
    }
    if (j.contains("onebot")) {
        auto endpoints = onebot11::parseEndpoints(j["onebot"]);
        if (!endpoints) { error = endpoints.error(); return false; }
        opt.endpoints = std::move(*endpoints);
        opt.configuredEndpoints = true;
    }
    if (j.contains("qq") && j["qq"].is_object()) {
        const auto& qq = j["qq"];
        if (qq.contains("platform") && qq["platform"].is_string()) opt.platformName = qq["platform"].get<std::string>();
        if (qq.contains("device_name") && qq["device_name"].is_string()) opt.deviceName = qq["device_name"].get<std::string>();
        if (qq.contains("guid") && qq["guid"].is_string()) opt.guidHex = qq["guid"].get<std::string>();
        if (qq.contains("keystore") && qq["keystore"].is_string()) opt.keystorePath = qq["keystore"].get<std::string>();
        if (qq.contains("auto_login") && qq["auto_login"].is_boolean()) opt.autoLogin = qq["auto_login"].get<bool>();
        if (qq.contains("suki_command")) {
            if (!qq["suki_command"].is_boolean()) {
                error = "qq.suki_command must be a boolean";
                return false;
            }
            opt.sukiCommand = qq["suki_command"].get<bool>();
        }
        if (qq.contains("sign_url") && qq["sign_url"].is_string()) opt.signUrl = qq["sign_url"].get<std::string>();
        if (qq.contains("sign_api_key")) {
            if (!qq["sign_api_key"].is_string()) { error = "qq.sign_api_key must be a string"; return false; }
            opt.signApiKey = qq["sign_api_key"].get<std::string>();
        }
        if (qq.contains("msf_host") && qq["msf_host"].is_string()) opt.msfHost = qq["msf_host"].get<std::string>();
        if (qq.contains("msf_port") && qq["msf_port"].is_number_unsigned()) opt.msfPort = qq["msf_port"].get<std::uint16_t>();
        if (qq.contains("proxy") && qq["proxy"].is_string()) {
            const auto p = qq["proxy"].get<std::string>();
            if (!p.empty() && !parseHostPort(p, opt.proxyHost, opt.proxyPort)) {
                error = "invalid qq.proxy in config (must be HOST:PORT)";
                return false;
            }
        }
        if (qq.contains("qr_lifetime_seconds") && qq["qr_lifetime_seconds"].is_number_integer()) {
            opt.qrLifetimeSeconds = qq["qr_lifetime_seconds"].get<int>();
        }
        if (qq.contains("qr_poll_interval_seconds") && qq["qr_poll_interval_seconds"].is_number_integer()) {
            opt.pollIntervalSeconds = qq["qr_poll_interval_seconds"].get<int>();
        }
        if (qq.contains("heartbeat_seconds") && qq["heartbeat_seconds"].is_number_integer()) {
            opt.ssoHeartbeatSeconds = qq["heartbeat_seconds"].get<int>();
        }
    }
    if (j.contains("qr") && j["qr"].is_object()) {
        const auto& qr = j["qr"];
        if (qr.contains("file") && qr["file"].is_string()) opt.qrFile = qr["file"].get<std::string>();
        if (qr.contains("keep_file") && qr["keep_file"].is_boolean()) opt.keepQr = qr["keep_file"].get<bool>();
        if (qr.contains("style") && qr["style"].is_string()) {
            const auto s = qr["style"].get<std::string>();
            if (s == "ascii") opt.qrAscii = true;
            else if (s == "plain") opt.qrNoColor = true;
            else if (s == "color") opt.qrColorExplicit = true;
        }
        if (qr.contains("auto_refresh") && qr["auto_refresh"].is_boolean()) opt.autoRefresh = qr["auto_refresh"].get<bool>();
        if (qr.contains("max_refresh") && qr["max_refresh"].is_number_integer()) opt.maxRefresh = qr["max_refresh"].get<int>();
    }
    return true;
}

bool parseArgs(int argc, char** argv, ServerCliOptions& opt) {
    // First pass: load --config or handle --init-config / --help before CLI overrides.
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            printUsage();
            std::exit(0);
        }
        if (arg == "--config" && i + 1 < argc) {
            opt.configPath = argv[++i];
        } else if (arg == "--init-config" && i + 1 < argc) {
            opt.initConfigPath = argv[++i];
        }
    }

    if (!opt.configPath.empty()) {
        std::string err;
        if (!applyConfigJson(opt.configPath, opt, err)) {
            std::cerr << "[config] " << err << "\n";
            return false;
        }
    }

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (opt.configuredEndpoints && (arg == "--host" || arg == "--http-port" || arg == "--ws-port" ||
            arg == "--share-port" || arg == "--no-http" || arg == "--no-ws" || arg == "--token" ||
            arg == "--post-format" || arg == "--reverse-ws" || arg == "--webhook" ||
            arg == "--webhook-secret" || arg == "--heartbeat-ms" || arg == "--no-heartbeat")) {
            std::cerr << "[config] configure OneBot endpoints in the JSON file, not with CLI endpoint flags\n";
            return false;
        }
        auto next = [&](std::string& out) -> bool {
            if (i + 1 >= argc) {
                std::cerr << "missing value for " << arg << "\n";
                return false;
            }
            out = argv[++i];
            return true;
        };

        if (arg == "--check-config") {
            opt.checkConfig = true;
        } else if (arg == "--config" || arg == "--init-config") {
            std::string dummy;
            if (!next(dummy)) return false;
        } else if (arg == "--host") {
            if (!next(opt.ob11.host)) return false;
        } else if (arg == "--http-port") {
            std::string v;
            if (!next(v)) return false;
            opt.ob11.httpPort = static_cast<std::uint16_t>(std::stoul(v));
        } else if (arg == "--ws-port") {
            std::string v;
            if (!next(v)) return false;
            opt.ob11.wsPort = static_cast<std::uint16_t>(std::stoul(v));
        } else if (arg == "--share-port") {
            opt.ob11.sharePort = true;
        } else if (arg == "--no-http") {
            opt.ob11.enableHttp = false;
        } else if (arg == "--no-ws") {
            opt.ob11.enableWs = false;
        } else if (arg == "--token") {
            if (!next(opt.ob11.accessToken)) return false;
        } else if (arg == "--post-format") {
            if (!next(opt.ob11.postFormat)) return false;
            if (opt.ob11.postFormat == "cq") opt.ob11.postFormat = "string";
            if (opt.ob11.postFormat != "array" && opt.ob11.postFormat != "string") {
                std::cerr << "--post-format must be 'array' or 'string'\n";
                return false;
            }
        } else if (arg == "--reverse-ws") {
            std::string u;
            if (!next(u)) return false;
            opt.ob11.reverseWsUrls.push_back(std::move(u));
        } else if (arg == "--webhook") {
            std::string u;
            if (!next(u)) return false;
            opt.ob11.httpPostUrls.push_back(std::move(u));
        } else if (arg == "--webhook-secret") {
            if (!next(opt.ob11.webhookSecret)) return false;
        } else if (arg == "--heartbeat-ms") {
            std::string v;
            if (!next(v)) return false;
            opt.ob11.heartbeatIntervalMs = static_cast<std::uint32_t>(std::stoul(v));
        } else if (arg == "--no-heartbeat") {
            opt.ob11.enableHeartbeats = false;
        } else if (arg == "--sign-url") {
            if (!next(opt.signUrl)) return false;
            opt.signUrlFromCli = true;
        } else if (arg == "--msf-host") {
            if (!next(opt.msfHost)) return false;
        } else if (arg == "--msf-port") {
            std::string v;
            if (!next(v)) return false;
            opt.msfPort = static_cast<std::uint16_t>(std::stoul(v));
        } else if (arg == "--proxy") {
            std::string v;
            if (!next(v)) return false;
            if (!parseHostPort(v, opt.proxyHost, opt.proxyPort)) {
                std::cerr << "--proxy must be HOST:PORT\n";
                return false;
            }
        } else if (arg == "--platform") {
            if (!next(opt.platformName)) return false;
        } else if (arg == "--device-name") {
            if (!next(opt.deviceName)) return false;
        } else if (arg == "--guid") {
            if (!next(opt.guidHex)) return false;
        } else if (arg == "--keystore") {
            if (!next(opt.keystorePath)) return false;
        } else if (arg == "--no-auto-login") {
            opt.autoLogin = false;
        } else if (arg == "--defer-login") {
            opt.deferLogin = true;
        } else if (arg == "--no-suki-command") {
            opt.sukiCommand = false;
            opt.sukiCommandForcedOff = true;
        } else if (arg == "--qr-file") {
            if (!next(opt.qrFile)) return false;
        } else if (arg == "--keep-qr") {
            opt.keepQr = true;
        } else if (arg == "--qr-ascii") {
            opt.qrAscii = true;
        } else if (arg == "--qr-no-color") {
            opt.qrNoColor = true;
        } else if (arg == "--qr-color") {
            opt.qrColorExplicit = true;
            opt.qrNoColor = false;
            opt.qrAscii = false;
        } else if (arg == "--no-auto-refresh") {
            opt.autoRefresh = false;
        } else if (arg == "--max-refresh") {
            std::string v;
            if (!next(v)) return false;
            opt.maxRefresh = std::stoi(v);
        } else {
            std::cerr << "unknown argument: " << arg << "\n";
            return false;
        }
    }

    if (const char* key = std::getenv("DEEPSUKI_QSIGN_API_TOKEN"); key && *key) opt.signApiKey = key;
    if (opt.signApiKey.size() > 512 || !std::all_of(opt.signApiKey.begin(), opt.signApiKey.end(),
        [](unsigned char c) { return c >= 0x21 && c <= 0x7e; })) {
        std::cerr << "[config] invalid signing API key\n";
        return false;
    }
    if (!opt.guidHex.empty() && !parseGuidHex(opt.guidHex).has_value()) {
        std::cerr << "--guid must be 32 hexadecimal characters\n";
        return false;
    }
    if (opt.ob11.postFormat != "array" && opt.ob11.postFormat != "string") {
        std::cerr << "post_format must be 'array' or 'string'\n";
        return false;
    }
    if (opt.platformName != "linux-latest" && opt.platformName != "windows-latest" &&
        opt.platformName != "linux" && opt.platformName != "windows" &&
        opt.platformName != "macos") {
        std::cerr << "--platform must be one of: linux-latest, windows-latest, linux, windows, macos\n";
        return false;
    }
    return true;
}

platform::ClientProfile buildClientProfile(std::string_view platformName) {
    if (platformName == "linux-latest") return platform::ClientProfile::linuxLatest();
    if (platformName == "windows-latest") return platform::ClientProfile::windowsLatest();
    if (platformName == "linux") return platform::ClientProfile::linux();
    if (platformName == "macos") return platform::ClientProfile::macos();
    return platform::ClientProfile::windows();
}

void removeQrFileIfNeeded(const std::string& qrFile, bool keepQr) {
    if (keepQr || qrFile.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::remove(qrFile, ec);
}

void writeQrImageFile(
    const std::string& path,
    const std::vector<std::uint8_t>& tlvPng,
    const std::optional<util::QrCode>& fallbackQr) {
    if (path.empty()) {
        return;
    }
    std::vector<std::uint8_t> bytes = tlvPng;
    if (bytes.empty() && fallbackQr.has_value()) {
        auto generated = fallbackQr->encodePng(8, 4);
        if (generated.has_value()) {
            bytes = std::move(*generated);
        }
    }
    if (bytes.empty()) {
        std::cout << "[qr] warning: no PNG payload returned and fallback PNG generation failed.\n";
        return;
    }

    std::error_code ec;
    const auto fsPath = std::filesystem::path(path);
    if (fsPath.has_parent_path()) {
        std::filesystem::create_directories(fsPath.parent_path(), ec);
    }
    std::ofstream out(fsPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "[qr] failed to write QR image file: " << path << "\n";
        return;
    }
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.flush();
    const auto absPath = std::filesystem::weakly_canonical(fsPath, ec);
    std::cout << "[qr] QR image saved to: "
              << (ec ? fsPath.string() : absPath.string()) << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    const bool consoleTty = initConsoleOutput();

#ifdef _WIN32
    SetConsoleCtrlHandler(consoleCtrlHandler, TRUE);
#else
    std::signal(SIGINT, posixSignalHandler);
    std::signal(SIGTERM, posixSignalHandler);
    std::signal(SIGPIPE, SIG_IGN);
#endif

    ServerCliOptions opt;
    if (!parseArgs(argc, argv, opt)) {
        return 2;
    }

    if (opt.checkConfig) {
        if (opt.configPath.empty()) {
            std::cerr << "[config] --check-config requires --config\n";
            return 2;
        }
        std::cout << "[config] valid; OneBot endpoints: " << opt.endpoints.size() << "\n";
        return 0;
    }

    if (!opt.initConfigPath.empty()) {
        if (opt.guidHex.empty()) {
            if (auto dev = session::DeviceIdentity::generateRandom(opt.deviceName)) {
                opt.guidHex = toHex(dev->guid);
            }
        }
        std::ofstream out(opt.initConfigPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::cerr << "[config] failed to write " << opt.initConfigPath << "\n";
            return 1;
        }
        out << buildConfigJson(opt).dump(2) << "\n";
        std::cout << "[config] wrote template configuration to: " << opt.initConfigPath << "\n";
        return 0;
    }

    util::TerminalQrStyle qrStyle = util::TerminalQrStyle::ColorHalfBlock;
    if (opt.qrAscii) {
        qrStyle = util::TerminalQrStyle::AsciiCompat;
    } else if (opt.qrNoColor || (!consoleTty && !opt.qrColorExplicit)) {
        qrStyle = util::TerminalQrStyle::PlainHalfBlock;
    }

    session::BotSessionConfig sessionCfg;
    sessionCfg.transport.msf.host = opt.msfHost;
    sessionCfg.transport.msf.port = opt.msfPort;
    sessionCfg.transport.msf.proxyHost = opt.proxyHost;
    sessionCfg.transport.msf.proxyPort = opt.proxyPort;
    sessionCfg.transport.signUrl = opt.signUrl;
    sessionCfg.transport.signApiKey = opt.signApiKey;
    sessionCfg.transport.profile = buildClientProfile(opt.platformName);
    sessionCfg.deviceName = opt.deviceName;
    sessionCfg.transport.profile.deviceName = opt.deviceName;
    sessionCfg.qrLifetime = std::chrono::seconds{std::max(15, opt.qrLifetimeSeconds)};
    sessionCfg.qrPollInterval = std::chrono::seconds{std::max(1, opt.pollIntervalSeconds)};
    sessionCfg.ssoHeartbeatInterval = std::chrono::seconds{std::max(0, opt.ssoHeartbeatSeconds)};

    if (opt.keystorePath.empty()) {
        if (!opt.configPath.empty()) {
            const auto parent = std::filesystem::path(opt.configPath).parent_path();
            opt.keystorePath = (parent.empty() ? std::filesystem::path("keystore.json")
                                               : parent / "keystore.json")
                                   .string();
        } else {
            opt.keystorePath = "keystore.json";
        }
    }

    std::optional<session::KeystoreSnapshot> restored;
    std::atomic<bool> fastLogin{false};
    if (opt.autoLogin && std::filesystem::exists(opt.keystorePath)) {
        auto loaded = session::loadKeystoreFile(opt.keystorePath);
        if (!loaded.has_value()) {
            std::cerr << "[session] keystore could not be read (" << loaded.error()
                      << "). QR login will be used.\n";
        } else {
            const auto savedGuid = toHex(loaded->guid);
            if (!opt.guidHex.empty() && opt.guidHex != savedGuid) {
                std::cout << "[session] config GUID differs from the keystore; using the saved device id.\n";
            }
            opt.guidHex = savedGuid;
            if (!loaded->deviceName.empty()) {
                opt.deviceName = loaded->deviceName;
                sessionCfg.deviceName = loaded->deviceName;
                sessionCfg.transport.profile.deviceName = loaded->deviceName;
            }
            std::cout << "[session] keystore found for UIN=" << loaded->uin << ". Trying fast login.\n";
            restored = std::move(*loaded);
        }
    }

    if (!opt.guidHex.empty()) {
        if (auto guid = parseGuidHex(opt.guidHex)) {
            sessionCfg.transport.guid = *guid;
        }
    }

    std::cout << "============================================================\n"
              << "  DeepSuki QQNT OneBot 11 Server\n"
              << "============================================================\n"
              << "提示：本软件是免费软件，如果你是收费获得的，那么你就被骗了\n"
              << "开源地址：https://github.com/xiaojiang233/DeepSukiQQNT\n"
              << "============================================================\n";
    std::cout.flush();
    std::cout << "[init] platform=" << opt.platformName
              << " version=" << sessionCfg.transport.profile.version
              << " device=" << opt.deviceName << "\n"
              << "[init] msf=" << opt.msfHost << ":" << opt.msfPort
              << (opt.proxyHost.empty() ? " (direct)" : (" via proxy " + opt.proxyHost + ":" + std::to_string(opt.proxyPort)))
              << "\n"
              << "[init] qsign=" << (opt.signUrl.empty() ? "<disabled>" : opt.signUrl) << "\n"
              << "[init] suki=" << (opt.sukiCommand ? "on" : "off") << "\n";

    trantor::EventLoopThread loopThread("DeepSukiQQNT");
    loopThread.run();
    trantor::EventLoop* loop = loopThread.getLoop();

    auto botSession = std::make_shared<session::BotSession>(loop, std::move(sessionCfg));
    auto botClient = std::make_shared<runtime::BotClient>(botSession);
    auto managementLog = std::make_shared<logging::EventLog>();
    botClient->setSukiCommandEnabled(opt.sukiCommand);
    if (!opt.configuredEndpoints) opt.endpoints.push_back({"default", "http_ws", opt.ob11});
    std::vector<std::shared_ptr<onebot11::OneBot11Server>> ob11Servers;
    for (const auto& endpoint : opt.endpoints)
        ob11Servers.push_back(std::make_shared<onebot11::OneBot11Server>(loop, botClient, endpoint.server));

    // A separate HTTP-only listener is enabled only with an independent management token.
    std::shared_ptr<onebot11::OneBot11Server> managementServer;
    if (const char* token = std::getenv("DEEPSUKI_QQNT_MANAGEMENT_TOKEN"); token && *token) {
        const std::string managementToken(token);
        if (managementToken.size() < 16 || managementToken.size() > 512 ||
            std::any_of(managementToken.begin(), managementToken.end(), [](unsigned char c) { return c < 0x21 || c > 0x7e; })) {
            std::cerr << "[management] Invalid management token\n";
            return 2;
        }
        onebot11::OneBot11Config cfg;
        cfg.managementOnly = true;
        cfg.accessToken = managementToken;
        cfg.enableHttp = true;
        cfg.enableWs = false;
        cfg.enableHeartbeats = false;
        cfg.httpPort = 6098;
        if (const char* host = std::getenv("DEEPSUKI_QQNT_MANAGEMENT_HOST"); host && *host) cfg.host = host;
        if (const char* port = std::getenv("DEEPSUKI_QQNT_MANAGEMENT_PORT"); port && *port) {
            try {
                const auto parsed = std::stoul(port);
                if (parsed == 0 || parsed > 65535) throw std::out_of_range("port");
                cfg.httpPort = static_cast<std::uint16_t>(parsed);
            } catch (...) {
                std::cerr << "[management] Invalid management port\n";
                return 2;
            }
        }
        cfg.managementHandler = [botSession, botClient, managementLog, configPath = opt.configPath, qrFile = opt.qrFile,
                                 sukiForcedOff = opt.sukiCommandForcedOff,
                                 signUrl = opt.signUrl, signUrlFromCli = opt.signUrlFromCli,
                                 keystorePath = opt.keystorePath](
            const std::string& action, const nlohmann::json& params) -> std::expected<nlohmann::json, std::string> {
            using Json = nlohmann::json;
            using session::QrLoginState;
            const auto state = botSession->state();
            if (action == "management/capabilities")
                return Json{{"api_version", "1"}, {"app_version", std::string(kFrameworkVersion)},
                            {"capabilities", {"status", "config", "login", "qr", "logs", "logout"}}};
            if (action == "management/status") {
                const char* label = "unknown";
                switch (state) {
                    case QrLoginState::Idle: label = "idle"; break;
                    case QrLoginState::WaitingForScan: label = "waiting_for_scan"; break;
                    case QrLoginState::WaitingForConfirmation: label = "waiting_for_confirmation"; break;
                    case QrLoginState::Confirmed: label = "confirmed"; break;
                    case QrLoginState::Authenticated: label = "authenticated"; break;
                    case QrLoginState::Online: label = "online"; break;
                    case QrLoginState::Expired: label = "expired"; break;
                    case QrLoginState::Cancelled: label = "cancelled"; break;
                    case QrLoginState::Failed: label = "failed"; break;
                }
                const auto [safeSignUrl, hidden] = management::redactSignUrlForDisplay(signUrl);
                return Json{{"state", label}, {"online", botSession->isOnline()},
                            {"reconnecting", botSession->isReconnecting()},
                            {"sign_url", safeSignUrl}, {"sign_url_hidden", hidden},
                            {"sign_url_from_cli", signUrlFromCli}};
            }
            if (action == "management/config") return management::readConfig(configPath);
            if (action == "management/suki") {
                auto result = management::readSukiSetting(configPath);
                if (!result) return std::unexpected(result.error());
                (*result)["active"] = botClient->sukiCommandEnabled();
                (*result)["forced_off"] = sukiForcedOff;
                return result;
            }
            if (action == "management/suki/save") {
                if (sukiForcedOff && params.is_object() && params.contains("enabled") &&
                    params["enabled"].is_boolean() && params["enabled"].get<bool>())
                    return std::unexpected("suki command disabled by startup option");
                auto result = management::saveSukiSetting(configPath, params);
                if (!result) return std::unexpected(result.error());
                botClient->setSukiCommandEnabled((*result)["enabled"].get<bool>());
                (*result)["active"] = botClient->sukiCommandEnabled();
                (*result)["forced_off"] = sukiForcedOff;
                return result;
            }
            if (action == "management/logs") {
                return managementLog->snapshot();
            }
            if (action == "management/validate") return management::updateEndpoints(configPath, params, false);
            if (action == "management/save") return management::updateEndpoints(configPath, params, true);
            if (action == "management/login/start") {
                if (state == QrLoginState::Idle || state == QrLoginState::Expired ||
                    state == QrLoginState::Cancelled || state == QrLoginState::Failed) {
                    botSession->startQrLogin();
                    return Json{{"started", true}};
                }
                return std::unexpected("login is already active or account is online");
            }
            if (action == "management/qr") {
                if (state != QrLoginState::WaitingForScan && state != QrLoginState::WaitingForConfirmation)
                    return std::unexpected("QR code is not available");
                std::ifstream in(qrFile, std::ios::binary);
                if (!in) return std::unexpected("QR code is not available");
                std::vector<uint8_t> image((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                if (image.empty() || image.size() > 2 * 1024 * 1024)
                    return std::unexpected("QR code is invalid");
                return Json{{"png_base64", net::base64Encode(image)}};
            }
            if (action == "management/logout") {
                if (params.contains("start_login") && !params["start_login"].is_boolean())
                    return std::unexpected("start_login must be a boolean");
                std::error_code ignored;
                if (!keystorePath.empty()) std::filesystem::remove(keystorePath, ignored);
                managementLog->append("info", "已退出登录");
                if (params.value("start_login", true)) botSession->logout([botSession] { botSession->startQrLogin(); });
                else botSession->logout();
                return Json{{"ok", true}};
            }
            return std::unexpected("unknown management action");
        };
        managementServer = std::make_shared<onebot11::OneBot11Server>(loop, botClient, std::move(cfg));
    }

    std::atomic<int> refreshCount{0};
    std::mutex printMutex;

    runtime::BotClientCallbacks cbs;
    cbs.onQrCode = [&opt, qrStyle, &printMutex](std::vector<std::uint8_t> pngImage, std::string qrUrl) {
        if (gStopRequested.load()) {
            return;
        }
        // Security: never print or log qrUrl or QR signature strings.
        auto qr = util::QrCode::encodeText(qrUrl);
        std::lock_guard lock(printMutex);
        std::cout << "\n";
        if (qr.has_value()) {
            std::cout << qr->renderTerminal(qrStyle, 2);
        } else {
            std::cout << "[qr] warning: could not render terminal matrix (" << qr.error() << ")\n";
        }
        writeQrImageFile(opt.qrFile, pngImage, qr ? std::optional<util::QrCode>(*qr) : std::nullopt);
        std::cout << "[qr] Scan the QR code above with QQ Mobile."
                  << (opt.keepQr ? "" : " (Image file is removed after login.)") << "\n";
        std::cout.flush();
    };

    cbs.onStateChanged = [&opt, &printMutex, managementLog](session::QrLoginState state) {
        if (gStopRequested.load()) {
            return;
        }
        switch (state) {
            case session::QrLoginState::WaitingForScan: managementLog->append("info", "等待扫码"); break;
            case session::QrLoginState::WaitingForConfirmation: managementLog->append("info", "等待手机确认"); break;
            case session::QrLoginState::Authenticated: managementLog->append("info", "登录凭据已验证，正在注册"); break;
            case session::QrLoginState::Expired: managementLog->append("warn", "二维码已过期"); break;
            case session::QrLoginState::Failed: managementLog->append("error", "登录失败"); break;
            default: break;
        }
        std::lock_guard lock(printMutex);
        switch (state) {
            case session::QrLoginState::WaitingForScan:
                std::cout << "[qr] Waiting for scan...\n";
                break;
            case session::QrLoginState::WaitingForConfirmation:
                std::cout << "[qr] QR scanned! Please confirm login in QQ Mobile...\n";
                break;
            case session::QrLoginState::Confirmed:
                std::cout << "[qr] Confirmed, exchanging login tickets...\n";
                break;
            case session::QrLoginState::Authenticated:
                std::cout << "[session] Tickets verified, registering online status...\n";
                break;
            case session::QrLoginState::Expired:
                removeQrFileIfNeeded(opt.qrFile, opt.keepQr);
                std::cout << "[qr] QR code expired.\n";
                break;
            case session::QrLoginState::Cancelled:
            case session::QrLoginState::Failed:
                removeQrFileIfNeeded(opt.qrFile, opt.keepQr);
                break;
            default:
                break;
        }
        std::cout.flush();
    };

    cbs.onLoginResult = [&opt, &botSession, &refreshCount, &printMutex, &fastLogin, managementLog, managed = bool(managementServer)](
                            bool success, int retcode, std::string message) {
        if (success) {
            return;
        }
        managementLog->append("error", "登录尝试失败，错误码：" + std::to_string(retcode));
        if (botSession->isReconnecting()) {
            std::lock_guard lock(printMutex);
            std::cerr << "[session] reconnect attempt failed ("
                      << sanitizeForLog(message, 160) << "). Retrying.\n";
            return;
        }
        if (fastLogin.exchange(false)) {
            {
                std::lock_guard lock(printMutex);
                std::cerr << "[session] fast login failed (" << sanitizeForLog(message, 160)
                          << "). Showing a QR code.\n";
            }
            // A rejected registration can leave the session Authenticated.
            // Clear it before starting QR login, and never hold printMutex
            // across callbacks which may synchronously report state changes.
            botSession->logout([botSession] { botSession->startQrLogin(); });
            return;
        }
        removeQrFileIfNeeded(opt.qrFile, opt.keepQr);
        {
            std::lock_guard lock(printMutex);
            std::cerr << "[login] Failed (code=" << retcode << "): " << message << "\n";
        }
        if (gStopRequested.load()) {
            return;
        }
        const bool isExpired = (botSession->state() == session::QrLoginState::Expired ||
                                message == "QR code expired");
        if (isExpired && opt.autoRefresh && refreshCount.load() < opt.maxRefresh) {
            const int attemptNum = refreshCount.fetch_add(1) + 1;
            {
                std::lock_guard lock(printMutex);
                std::cout << "[qr] Refreshing QR code (attempt " << attemptNum
                          << "/" << opt.maxRefresh << ")...\n";
            }
            botSession->startQrLogin();
            return;
        }
        if (!managed) requestStop(1);
    };

    cbs.onOnline = [&opt, &botSession, &botClient, &refreshCount, &printMutex, &fastLogin, managementLog]() {
        if (gStopRequested.load()) {
            return;
        }
        fastLogin.store(false);
        managementLog->append("info", "QQ 会话已上线");
        removeQrFileIfNeeded(opt.qrFile, opt.keepQr);
        refreshCount.store(0);
        const std::uint64_t uin = botSession->uin();
        const auto profile = botSession->accountProfile();
        {
            std::lock_guard lock(printMutex);
            std::cout << "\n[session] Online! UIN=" << uin
                      << " Nickname="
                      << (profile && !profile->nickname.empty() ? sanitizeForLog(profile->nickname, 64) : "-")
                      << "\n[onebot] Active endpoints: " << opt.endpoints.size() << "\n";
            std::cout.flush();
        }

        botSession->saveKeystore(opt.keystorePath, [&printMutex, path = opt.keystorePath](auto saved) {
            std::lock_guard lock(printMutex);
            if (saved.has_value()) {
                std::cout << "[session] login tickets saved to " << path << "\n";
            } else {
                std::cout << "[session] could not save login tickets: " << saved.error() << "\n";
            }
        });

        botClient->fetchFriends(false, [&printMutex](auto res) {
            std::lock_guard lock(printMutex);
            if (res.has_value()) {
                std::cout << "[sync] Loaded " << res->size() << " friends.\n";
            } else {
                std::cout << "[sync] Friend list preload failed: " << res.error() << "\n";
            }
        });
        botClient->fetchGroups(false, [&printMutex](auto res) {
            std::lock_guard lock(printMutex);
            if (res.has_value()) {
                std::cout << "[sync] Loaded " << res->size() << " groups.\n";
            } else {
                std::cout << "[sync] Group list preload failed: " << res.error() << "\n";
            }
        });
    };

    cbs.onOffline = [&opt, &printMutex, managementLog, managed = bool(managementServer)](std::string reason, std::string title, std::string message) {
        const char* offlineSummary = reason == "kicked" ? "QQ 会话被服务器踢下线" :
                                     reason == "disconnected" ? "QQ 连接已断开" :
                                     reason == "logout" ? "QQ 已退出登录" : "QQ 会话已离线";
        if (reason == "disconnected" && message.find("heartbeat timeout") != std::string::npos)
            offlineSummary = "QQ 连接已断开：网络心跳超时";
        else if (reason == "disconnected" && message.find("heartbeat rejected") != std::string::npos)
            offlineSummary = "QQ 连接已断开：网络心跳被拒绝";
        const bool kicked = reason == "kicked";
        const std::string detail = kicked
            ? sanitizeKickText(std::move(title), 96) + " - " + sanitizeKickText(std::move(message), 512)
            : sanitizeForLog(title, 64) + " - " + sanitizeForLog(message, 128);
        managementLog->append("warn", kicked ? std::string(offlineSummary) + "：" + detail : offlineSummary);
        removeQrFileIfNeeded(opt.qrFile, opt.keepQr);
        {
            std::lock_guard lock(printMutex);
            std::cout << "[session] Offline (" << reason << "): " << detail << "\n";
        }
        if (kicked && !managed) {
            requestStop(1);
        }
    };

    cbs.onReconnect = [&printMutex, managementLog](unsigned attempt, std::chrono::milliseconds delay, std::string reason) {
        const auto seconds = std::max<long long>(1, (delay.count() + 999) / 1000);
        managementLog->append("info", "准备重新连接，第 " + std::to_string(attempt) + " 次，等待 " + std::to_string(seconds) + " 秒");
        std::lock_guard lock(printMutex);
        std::cout << "[session] reconnecting in " << seconds << "s (attempt " << attempt
                  << "): " << sanitizeForLog(reason, 128) << "\n";
        std::cout.flush();
    };

    cbs.onDiagnostic = [managementLog](std::string level, std::string message) {
        managementLog->append(level, message, "security");
    };

    cbs.onMessage = [&printMutex](const protocol::BotMessage& msg, int64_t messageId) {
        const std::string text = sanitizeForLog(onebot11::segmentsToCqString(msg.segments), 100);
        const std::string name = sanitizeForLog(
            !msg.senderName.empty() ? msg.senderName : msg.senderCard, 32);
        std::lock_guard lock(printMutex);
        if (msg.chatType == protocol::ChatType::Group) {
            std::cout << "[msg#" << messageId << "] [group:" << msg.peerUin << "] "
                      << msg.senderUin << "(" << name << "): " << text << "\n";
        } else {
            std::cout << "[msg#" << messageId << "] [private:" << msg.senderUin << "] "
                      << "(" << name << "): " << text << "\n";
        }
    };

    cbs.onNotice = [&printMutex](const protocol::PushEvent& notice) {
        std::lock_guard lock(printMutex);
        if (const auto* gr = std::get_if<protocol::GroupRecallNotice>(&notice)) {
            std::cout << "[notice] group_recall group=" << gr->groupUin
                      << " author=" << gr->authorUin << " seq=" << gr->sequence << "\n";
        } else if (const auto* fr = std::get_if<protocol::FriendRecallNotice>(&notice)) {
            std::cout << "[notice] friend_recall user=" << fr->fromUin
                      << " seq=" << fr->sequence << "\n";
        } else if (const auto* nudge = std::get_if<protocol::GroupNudgeNotice>(&notice)) {
            std::cout << "[notice] group_poke group=" << nudge->groupUin
                      << " operator=" << nudge->operatorUin
                      << " target=" << nudge->targetUin << "\n";
        } else if (const auto* mc = std::get_if<protocol::GroupMemberChangeNotice>(&notice)) {
            std::cout << "[notice] group_member_" << (mc->isIncrease ? "increase" : "decrease")
                      << " group=" << mc->groupUin << " user=" << mc->memberUin << "\n";
        }
    };

    cbs.onRequest = [&printMutex](const protocol::PushEvent& req) {
        std::lock_guard lock(printMutex);
        if (const auto* fr = std::get_if<protocol::FriendRequestNotice>(&req)) {
            std::cout << "[request] friend user=" << fr->sourceUin
                      << " comment=\"" << sanitizeForLog(fr->message, 64) << "\"\n";
        } else if (const auto* jr = std::get_if<protocol::GroupJoinRequestNotice>(&req)) {
            std::cout << "[request] group_add group=" << jr->groupUin
                      << " user=" << jr->targetUin
                      << " comment=\"" << sanitizeForLog(jr->comment, 64) << "\"\n";
        } else if (const auto* inv = std::get_if<protocol::GroupInviteNotice>(&req)) {
            std::cout << "[request] group_invite group=" << inv->groupUin
                      << " user=" << inv->targetUin << "\n";
        }
    };

    const uint64_t mainListenerId = botClient->addListener(std::move(cbs));

    // Start OneBot 11 server on the EventLoop thread so ports are bound cleanly before login.
    {
        std::promise<void> started;
        auto done = started.get_future();
        loop->runInLoop([&ob11Servers, &managementServer, &started]() {
            for (auto& server : ob11Servers) server->start();
            if (managementServer) managementServer->start();
            started.set_value();
        });
        done.wait();
    }

    {
        std::lock_guard lock(printMutex);
        std::cout << "[onebot] Endpoints configured (pre-login):\n";
        for (std::size_t i = 0; i < opt.endpoints.size(); ++i) {
            const auto& endpoint = opt.endpoints[i];
            std::cout << "  " << endpoint.name << " (" << endpoint.type << ")";
            if (endpoint.server.enableHttp) std::cout << " HTTP=" << endpoint.server.host << ":" << ob11Servers[i]->httpPort();
            if (endpoint.server.enableWs) std::cout << " WS=" << endpoint.server.host << ":" << ob11Servers[i]->wsPort();
            std::cout << "\n";
        }
        std::cout << "Press Ctrl+C to stop.\n";
        std::cout.flush();
    }

    if (restored.has_value() && restored->canFastLogin()) {
        fastLogin.store(true);
        botSession->startWithCredentials(
            restored->uin, restored->uid, restored->a2, restored->d2, restored->d2Key);
        restored.reset();
    } else if (!opt.deferLogin) {
        botSession->startQrLogin();
    }

    {
        std::unique_lock lock(gStopMutex);
        gStopCv.wait(lock, [] { return gStopRequested.load(); });
    }

    {
        std::lock_guard lock(printMutex);
        std::cout << "\n[shutdown] Stopping OneBot 11 server and logging out...\n";
    }

    removeQrFileIfNeeded(opt.qrFile, opt.keepQr);
    botClient->removeListener(mainListenerId);

    // Stop OneBot 11 server cleanly on the EventLoop thread.
    {
        std::promise<void> stopped;
        auto done = stopped.get_future();
        loop->runInLoop([&ob11Servers, &managementServer, &stopped]() {
            for (auto& server : ob11Servers) server->stop();
            if (managementServer) managementServer->stop();
            stopped.set_value();
        });
        done.wait();
    }

    // Attempt clean UnRegister if Online before destroying BotSession.
    if (botSession->isOnline()) {
        auto offlineDone = std::make_shared<std::promise<void>>();
        auto offlineFut = offlineDone->get_future();
        auto flag = std::make_shared<std::atomic<bool>>(false);

        runtime::BotClientCallbacks exitCbs;
        exitCbs.onOffline = [offlineDone, flag](std::string, std::string, std::string) {
            if (!flag->exchange(true)) {
                offlineDone->set_value();
            }
        };
        const auto lid = botClient->addListener(std::move(exitCbs));
        botSession->logout();
        (void)offlineFut.wait_for(std::chrono::seconds{2});
        botClient->removeListener(lid);
    } else {
        botSession->cancel();
    }

    // Destroy EventLoop-dependent objects before EventLoopThread shuts down.
    ob11Servers.clear();
    managementServer.reset();
    botClient.reset();
    botSession.reset();

    return gExitCode.load();
}
