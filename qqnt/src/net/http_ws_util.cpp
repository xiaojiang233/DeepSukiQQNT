#include "deepsuki/qqnt/net/http_ws_util.hpp"

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>

namespace deepsuki::qqnt::net {
namespace {

constexpr std::string_view kWsMagicGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
constexpr size_t kMaxHttpBodyBytes = 8 * 1024 * 1024;
constexpr size_t kMaxWsFrameBytes = 8 * 1024 * 1024;

}  // namespace

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string trimAscii(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    return std::string(sv);
}

std::string urlDecode(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            out.push_back(' ');
        } else if (in[i] == '%' && i + 2 < in.size()) {
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int hi = hexVal(in[i + 1]);
            const int lo = hexVal(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
            out.push_back(in[i]);
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

std::string base64Encode(std::span<const uint8_t> data) {
    if (data.empty()) {
        return {};
    }
    std::string out(((data.size() + 2) / 3) * 4, '\0');
    const int written = EVP_EncodeBlock(
        reinterpret_cast<unsigned char*>(out.data()),
        data.data(),
        static_cast<int>(data.size()));
    if (written < 0) {
        return {};
    }
    out.resize(static_cast<size_t>(written));
    return out;
}

std::string computeWsAcceptKey(std::string_view clientKey) {
    std::string concat;
    concat.reserve(clientKey.size() + kWsMagicGuid.size());
    concat.append(clientKey);
    concat.append(kWsMagicGuid);

    std::array<uint8_t, SHA_DIGEST_LENGTH> digest{};
    SHA1(reinterpret_cast<const unsigned char*>(concat.data()), concat.size(), digest.data());
    return base64Encode(digest);
}

std::optional<ParsedEndpointUrl> parseSimpleUrl(std::string_view url) {
    const size_t schemePos = url.find("://");
    if (schemePos == std::string_view::npos) {
        return std::nullopt;
    }
    ParsedEndpointUrl out;
    out.scheme = toLowerAscii(url.substr(0, schemePos));
    const std::string_view rest = url.substr(schemePos + 3);
    const size_t suffixPos = rest.find_first_of("/?#");
    const std::string_view hostPort = rest.substr(0, suffixPos);
    if (hostPort.find('@') != std::string_view::npos || url.find_first_of("\r\n \t#") != std::string_view::npos)
        return std::nullopt;
    if (suffixPos != std::string_view::npos)
        out.path = rest[suffixPos] == '?' ? "/" + std::string(rest.substr(suffixPos)) : std::string(rest.substr(suffixPos));

    std::string_view portSv;
    if (!hostPort.empty() && hostPort.front() == '[') {
        const auto end = hostPort.find(']');
        if (end == std::string_view::npos || end == 1) return std::nullopt;
        out.host = std::string(hostPort.substr(1, end - 1));
        if (end + 1 < hostPort.size()) {
            if (hostPort[end + 1] != ':') return std::nullopt;
            portSv = hostPort.substr(end + 2);
            if (portSv.empty()) return std::nullopt;
        }
    } else {
        const auto colon = hostPort.find(':');
        if (colon != std::string_view::npos) {
            if (hostPort.find(':', colon + 1) != std::string_view::npos) return std::nullopt;
            out.host = std::string(hostPort.substr(0, colon));
            portSv = hostPort.substr(colon + 1);
            if (portSv.empty()) return std::nullopt;
        } else out.host = std::string(hostPort);
    }
    if (!portSv.empty()) {
        uint16_t p = 0;
        auto [ptr, ec] = std::from_chars(portSv.data(), portSv.data() + portSv.size(), p);
        if (ec != std::errc{} || ptr != portSv.data() + portSv.size() || p == 0) {
            return std::nullopt;
        }
        out.port = p;
    } else {
        out.port = (out.scheme == "https" || out.scheme == "wss") ? 443 : 80;
    }
    if (out.host.empty()) {
        return std::nullopt;
    }
    return out;
}

std::unordered_map<std::string, std::string> parseFormOrQuery(std::string_view raw) {
    std::unordered_map<std::string, std::string> out;
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t amp = raw.find('&', pos);
        const std::string_view pair =
            (amp == std::string_view::npos) ? raw.substr(pos) : raw.substr(pos, amp - pos);
        if (!pair.empty()) {
            const size_t eq = pair.find('=');
            if (eq == std::string_view::npos) {
                out[urlDecode(pair)] = "";
            } else {
                out[urlDecode(pair.substr(0, eq))] = urlDecode(pair.substr(eq + 1));
            }
        }
        if (amp == std::string_view::npos) {
            break;
        }
        pos = amp + 1;
    }
    return out;
}

std::optional<HttpRequest> tryConsumeHttpRequest(std::string& buf, bool& malformed) {
    malformed = false;
    const size_t headerEnd = buf.find("\r\n\r\n");
    if (headerEnd == std::string::npos) {
        if (buf.size() > 65536) {
            malformed = true;
        }
        return std::nullopt;
    }

    const std::string_view headView(buf.data(), headerEnd);
    const size_t firstLineEnd = headView.find("\r\n");
    const std::string_view reqLine =
        (firstLineEnd == std::string_view::npos) ? headView : headView.substr(0, firstLineEnd);

    const size_t sp1 = reqLine.find(' ');
    const size_t sp2 = (sp1 == std::string_view::npos) ? std::string_view::npos : reqLine.find(' ', sp1 + 1);
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos) {
        malformed = true;
        return std::nullopt;
    }

    HttpRequest req;
    req.method = toLowerAscii(reqLine.substr(0, sp1));
    const std::string_view target = reqLine.substr(sp1 + 1, sp2 - sp1 - 1);
    const size_t qPos = target.find('?');
    if (qPos == std::string_view::npos) {
        req.path = std::string(target);
    } else {
        req.path = std::string(target.substr(0, qPos));
        req.query = parseFormOrQuery(target.substr(qPos + 1));
    }

    size_t linePos = (firstLineEnd == std::string_view::npos) ? headView.size() : firstLineEnd + 2;
    while (linePos < headView.size()) {
        const size_t nextEnd = headView.find("\r\n", linePos);
        const std::string_view line =
            (nextEnd == std::string_view::npos)
                ? headView.substr(linePos)
                : headView.substr(linePos, nextEnd - linePos);
        const size_t colon = line.find(':');
        if (colon != std::string_view::npos) {
            req.headers[toLowerAscii(trimAscii(line.substr(0, colon)))] =
                trimAscii(line.substr(colon + 1));
        }
        if (nextEnd == std::string_view::npos) {
            break;
        }
        linePos = nextEnd + 2;
    }

    size_t contentLength = 0;
    if (auto it = req.headers.find("content-length"); it != req.headers.end()) {
        size_t cl = 0;
        const auto& val = it->second;
        auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), cl);
        if (ec != std::errc{} || ptr != val.data() + val.size() || cl > kMaxHttpBodyBytes) {
            malformed = true;
            return std::nullopt;
        }
        contentLength = cl;
    }

    const size_t totalNeeded = headerEnd + 4 + contentLength;
    if (buf.size() < totalNeeded) {
        return std::nullopt;
    }

    req.body = buf.substr(headerEnd + 4, contentLength);
    buf.erase(0, totalNeeded);
    return req;
}

void sendHttpJsonResponse(
    const trantor::TcpConnectionPtr& conn,
    int statusCode,
    std::string_view reason,
    std::string_view jsonBody,
    bool closeConnection) {
    if (!conn || !conn->connected()) {
        return;
    }
    std::string resp =
        "HTTP/1.1 " + std::to_string(statusCode) + " " + std::string(reason) + "\r\n"
        "Content-Type: application/json; charset=utf-8\r\n"
        "Content-Length: " + std::to_string(jsonBody.size()) + "\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: " + std::string(closeConnection ? "close" : "keep-alive") + "\r\n\r\n";
    resp.append(jsonBody);
    conn->send(resp);
    if (closeConnection) {
        conn->shutdown();
    }
}

std::vector<uint8_t> encodeWsFrame(uint8_t opcode, std::span<const uint8_t> payload, bool mask) {
    std::vector<uint8_t> out;
    out.reserve(payload.size() + 14);
    out.push_back(static_cast<uint8_t>(0x80U | (opcode & 0x0FU)));

    const uint8_t maskBit = mask ? 0x80U : 0x00U;
    if (payload.size() < 126) {
        out.push_back(static_cast<uint8_t>(maskBit | payload.size()));
    } else if (payload.size() <= 0xFFFFU) {
        out.push_back(static_cast<uint8_t>(maskBit | 126U));
        out.push_back(static_cast<uint8_t>((payload.size() >> 8) & 0xFFU));
        out.push_back(static_cast<uint8_t>(payload.size() & 0xFFU));
    } else {
        out.push_back(static_cast<uint8_t>(maskBit | 127U));
        const uint64_t len64 = payload.size();
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<uint8_t>((len64 >> shift) & 0xFFU));
        }
    }

    if (mask) {
        std::array<uint8_t, 4> maskKey{};
        if (RAND_bytes(maskKey.data(), static_cast<int>(maskKey.size())) != 1) {
            maskKey = {0x12, 0x34, 0x56, 0x78};
        }
        out.insert(out.end(), maskKey.begin(), maskKey.end());
        for (size_t i = 0; i < payload.size(); ++i) {
            out.push_back(payload[i] ^ maskKey[i & 3U]);
        }
    } else {
        out.insert(out.end(), payload.begin(), payload.end());
    }
    return out;
}

void sendWsText(const trantor::TcpConnectionPtr& conn, std::string_view text, bool mask) {
    if (!conn || !conn->connected()) {
        return;
    }
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(text.data()), text.size());
    auto frame = encodeWsFrame(0x01U, bytes, mask);
    conn->send(reinterpret_cast<const char*>(frame.data()), frame.size());
}

void sendWsPong(
    const trantor::TcpConnectionPtr& conn,
    std::span<const uint8_t> payload,
    bool mask) {
    if (!conn || !conn->connected()) {
        return;
    }
    auto frame = encodeWsFrame(0x0AU, payload, mask);
    conn->send(reinterpret_cast<const char*>(frame.data()), frame.size());
}

void sendWsClose(const trantor::TcpConnectionPtr& conn, bool mask) {
    if (!conn || !conn->connected()) {
        return;
    }
    auto frame = encodeWsFrame(0x08U, {}, mask);
    conn->send(reinterpret_cast<const char*>(frame.data()), frame.size());
}

void drainWsFrames(
    const trantor::TcpConnectionPtr& conn,
    std::string& buf,
    WsReaderState& state,
    bool maskOutgoing,
    const std::function<void(std::string_view)>& onTextFrame) {
    while (buf.size() >= 2) {
        const uint8_t b0 = static_cast<uint8_t>(buf[0]);
        const uint8_t b1 = static_cast<uint8_t>(buf[1]);
        const bool fin = (b0 & 0x80U) != 0;
        const uint8_t opcode = b0 & 0x0FU;
        const bool masked = (b1 & 0x80U) != 0;
        uint64_t payloadLen = b1 & 0x7FU;

        size_t headerSize = 2;
        if (payloadLen == 126) {
            if (buf.size() < 4) return;
            payloadLen = (static_cast<uint64_t>(static_cast<uint8_t>(buf[2])) << 8) |
                         static_cast<uint8_t>(buf[3]);
            headerSize = 4;
        } else if (payloadLen == 127) {
            if (buf.size() < 10) return;
            payloadLen = 0;
            for (size_t i = 0; i < 8; ++i) {
                payloadLen = (payloadLen << 8) | static_cast<uint8_t>(buf[2 + i]);
            }
            headerSize = 10;
        }

        if (payloadLen > kMaxWsFrameBytes) {
            sendWsClose(conn, maskOutgoing);
            conn->shutdown();
            buf.clear();
            return;
        }

        if (masked) {
            headerSize += 4;
        }
        if (buf.size() < headerSize + payloadLen) {
            return;
        }

        std::array<uint8_t, 4> maskKey{};
        if (masked) {
            for (size_t i = 0; i < 4; ++i) {
                maskKey[i] = static_cast<uint8_t>(buf[headerSize - 4 + i]);
            }
        }

        std::vector<uint8_t> framePayload(static_cast<size_t>(payloadLen));
        for (size_t i = 0; i < payloadLen; ++i) {
            const uint8_t raw = static_cast<uint8_t>(buf[headerSize + i]);
            framePayload[i] = masked ? static_cast<uint8_t>(raw ^ maskKey[i & 3U]) : raw;
        }
        buf.erase(0, headerSize + static_cast<size_t>(payloadLen));

        if (opcode == 0x08U) {
            sendWsClose(conn, maskOutgoing);
            conn->shutdown();
            return;
        }
        if (opcode == 0x09U) {
            sendWsPong(conn, framePayload, maskOutgoing);
            continue;
        }
        if (opcode == 0x0AU) {
            continue;
        }

        if (opcode == 0x01U || opcode == 0x02U) {
            if (fin) {
                if (opcode == 0x01U && onTextFrame) {
                    onTextFrame(std::string_view(
                        reinterpret_cast<const char*>(framePayload.data()),
                        framePayload.size()));
                }
            } else {
                state.hasPartial = true;
                state.partialOpcode = opcode;
                state.fragmentBuf = std::move(framePayload);
            }
        } else if (opcode == 0x00U && state.hasPartial) {
            if (state.fragmentBuf.size() + framePayload.size() > kMaxWsFrameBytes) {
                sendWsClose(conn, maskOutgoing);
                conn->shutdown();
                return;
            }
            state.fragmentBuf.insert(state.fragmentBuf.end(), framePayload.begin(), framePayload.end());
            if (fin) {
                auto complete = std::move(state.fragmentBuf);
                state.fragmentBuf.clear();
                state.hasPartial = false;
                if (state.partialOpcode == 0x01U && onTextFrame) {
                    onTextFrame(std::string_view(
                        reinterpret_cast<const char*>(complete.data()),
                        complete.size()));
                }
            }
        }
    }
}

bool checkBearerOrQueryToken(
    const HttpRequest& req,
    std::string_view expectedToken,
    int& outHttpStatus) {
    if (expectedToken.empty()) {
        return true;
    }
    std::string provided;
    if (auto authIt = req.headers.find("authorization"); authIt != req.headers.end()) {
        const std::string lower = toLowerAscii(authIt->second);
        if (lower.rfind("bearer ", 0) == 0) {
            provided = authIt->second.substr(7);
        } else if (lower.rfind("token ", 0) == 0) {
            provided = authIt->second.substr(6);
        } else {
            provided = authIt->second;
        }
    } else if (auto qIt = req.query.find("access_token"); qIt != req.query.end()) {
        provided = qIt->second;
    }

    if (provided.empty()) {
        outHttpStatus = 401;
        return false;
    }
    if (provided != expectedToken) {
        outHttpStatus = 403;
        return false;
    }
    return true;
}

}  // namespace deepsuki::qqnt::net
