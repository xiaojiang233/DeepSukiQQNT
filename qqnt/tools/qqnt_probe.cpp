// Offline-first protocol probe.
//
// Safety: uses only a placeholder uin, random ephemeral ECDH keys and the
// local qsign harness. No account credentials, no password login.

#include "deepsuki/qqnt/codec/service_frame.hpp"
#include "deepsuki/qqnt/codec/sso.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/crypto/secp192k1.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"
#include "deepsuki/qqnt/msf/msf_client.hpp"
#include "deepsuki/qqnt/platform/profile.hpp"
#include "deepsuki/qqnt/session/qr_login_flow.hpp"
#include "deepsuki/qqnt/sign/qsign_client.hpp"
#include "deepsuki/qqnt/wtlogin/trans_emp.hpp"

#include <trantor/net/EventLoop.h>
#include <trantor/net/EventLoopThread.h>

#include <openssl/rand.h>
#include <openssl/crypto.h>

#include <array>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace deepsuki::qqnt;

int hexNibble(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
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

std::optional<std::vector<std::uint8_t>> fromHex(std::string_view hex) {
    if (hex.size() % 2 != 0) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = hexNibble(hex[i]);
        const int lo = hexNibble(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    }
    return out;
}

struct Args {
    std::string host{std::string(platform::kMsfHost)};
    std::uint16_t port{platform::kMsfPort};
    std::string proxyHost{"127.0.0.1"};
    std::uint16_t proxyPort{17897};
    bool direct{false};
    std::string uin{"0"};
    std::int32_t seq{0};
    std::string qrCommand{"wtlogin.trans_emp"};
    std::string signUrl{std::string(platform::kDefaultQSignUrl)};
    bool heartbeat{true};
    bool qr{true};
    bool observePoll{false};
    int pollCount{1};
    int pollIntervalSeconds{2};
    bool dryRun{false};
    int waitSeconds{8};
    int signWaitSeconds{120};
};

void printUsage() {
    std::cout
        << "usage: qqnt_probe [options]\n"
        << "  --host H             MSF host (default msfwifi.3g.qq.com)\n"
        << "  --port P             MSF port (default 8080)\n"
        << "  --proxy HOST:PORT    HTTP CONNECT proxy (default 127.0.0.1:17897)\n"
        << "  --direct             connect without a proxy\n"
        << "  --uin U              placeholder uin (default 0)\n"
        << "  --seq N              int32 sequence seed\n"
        << "  --qr-cmd CMD         QR command (default wtlogin.trans_emp)\n"
        << "  --sign-url URL       qsign endpoint (default http://127.0.0.1:18080/sign)\n"
        << "  --heartbeat-only     skip the QR login request\n"
        << "  --qr-only            skip heartbeat\n"
        << "  --observe-poll       run experimental QR status polling\n"
        << "  --poll-count N       number of status polls (default 1, maximum 20)\n"
        << "  --poll-interval N    seconds between polls (default 2)\n"
        << "  --dry-run            build and self-inspect frames, no network\n"
        << "  --wait N             response wait seconds (default 8)\n"
        << "  --sign-wait N        qsign wait seconds (default 120)\n";
}

bool parseArgs(int argc, char** argv, Args& args) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto next = [&](std::string& out) -> bool {
            if (i + 1 >= argc) {
                std::cerr << "missing value for " << arg << "\n";
                return false;
            }
            out = argv[++i];
            return true;
        };
        if (arg == "--host") {
            if (!next(args.host)) return false;
        } else if (arg == "--port") {
            std::string v;
            if (!next(v)) return false;
            args.port = static_cast<std::uint16_t>(std::stoi(v));
        } else if (arg == "--proxy") {
            std::string v;
            if (!next(v)) return false;
            const auto colon = v.rfind(':');
            if (colon == std::string::npos) {
                std::cerr << "proxy must be HOST:PORT\n";
                return false;
            }
            args.proxyHost = v.substr(0, colon);
            args.proxyPort = static_cast<std::uint16_t>(std::stoi(v.substr(colon + 1)));
        } else if (arg == "--direct") {
            args.direct = true;
        } else if (arg == "--uin") {
            if (!next(args.uin)) return false;
        } else if (arg == "--seq") {
            std::string v;
            if (!next(v)) return false;
            args.seq = std::stoi(v);
        } else if (arg == "--qr-cmd") {
            if (!next(args.qrCommand)) return false;
        } else if (arg == "--sign-url") {
            if (!next(args.signUrl)) return false;
        } else if (arg == "--heartbeat-only") {
            args.qr = false;
        } else if (arg == "--qr-only") {
            args.heartbeat = false;
        } else if (arg == "--observe-poll") {
            args.observePoll = true;
        } else if (arg == "--poll-count") {
            std::string v;
            if (!next(v)) return false;
            args.pollCount = std::stoi(v);
        } else if (arg == "--poll-interval") {
            std::string v;
            if (!next(v)) return false;
            args.pollIntervalSeconds = std::stoi(v);
        } else if (arg == "--dry-run") {
            args.dryRun = true;
        } else if (arg == "--wait") {
            std::string v;
            if (!next(v)) return false;
            args.waitSeconds = std::stoi(v);
        } else if (arg == "--sign-wait") {
            std::string v;
            if (!next(v)) return false;
            args.signWaitSeconds = std::stoi(v);
        } else if (arg == "--help" || arg == "-h") {
            printUsage();
            std::exit(0);
        } else {
            std::cerr << "unknown argument: " << arg << "\n";
            return false;
        }
    }
    if (args.observePoll && !args.qr) {
        std::cerr << "--observe-poll requires a QR request\n";
        return false;
    }
    if (args.pollCount < 1 || args.pollCount > 20 || args.pollIntervalSeconds < 1 ||
        args.pollIntervalSeconds > 60 || args.waitSeconds < 1 || args.waitSeconds > 120 ||
        args.signWaitSeconds < 1 || args.signWaitSeconds > 300) {
        std::cerr << "invalid poll count, interval, or timeout\n";
        return false;
    }
    return true;
}

struct Session {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::vector<std::uint8_t>> frames;
    std::size_t queuedBytes{0};
    bool ready{false};
    std::string readyError;
    bool failed{false};
    std::string failure;
    bool signDone{false};
    std::optional<sign::QSignResult> signedResult;
    std::string signError;
};

// Clients and their callbacks must be destroyed while the loop is still
// processing work. Declaring this before the clients also covers early returns.
struct LoopRuntime {
    trantor::EventLoopThread thread{"qqnt-probe"};
    trantor::EventLoop* loop;

    LoopRuntime() {
        thread.run();
        loop = thread.getLoop();
    }
    ~LoopRuntime() {
        loop->quit();
        thread.wait();
    }
};

struct ParsedReply {
    codec::ServiceFrame service;
    codec::SsoResponse sso;
    std::string keyName;
};

std::string_view pollStateName(wtlogin::QrPollState state) {
    switch (state) {
        case wtlogin::QrPollState::Confirmed: return "confirmed";
        case wtlogin::QrPollState::Expired: return "expired";
        case wtlogin::QrPollState::WaitingForScan: return "waiting_for_scan";
        case wtlogin::QrPollState::WaitingForConfirmation: return "waiting_for_confirmation";
        case wtlogin::QrPollState::Cancelled: return "cancelled";
        case wtlogin::QrPollState::Invalid: return "invalid";
    }
    return "invalid";
}

std::optional<ParsedReply> decodeReply(
    std::span<const std::uint8_t> frame,
    const std::vector<std::pair<std::string, std::array<std::uint8_t, 16>>>& keys) {
    auto svc = codec::parseServiceFrame(frame);
    if (!svc) {
        return std::nullopt;
    }
    for (const auto& [name, key] : keys) {
        std::vector<std::uint8_t> plain;
        if (svc->encrypt == codec::EncryptType::None) {
            plain = svc->cipher;
        } else {
            plain = crypto::teaDecrypt(svc->cipher, key);
        }
        if (plain.empty()) {
            continue;
        }
        auto sso = codec::parseSsoResponse(plain);
        if (!sso) {
            continue;
        }
        ParsedReply out;
        out.service = *svc;
        out.sso = std::move(*sso);
        out.keyName = svc->encrypt == codec::EncryptType::None ? "none" : name;
        return out;
    }
    return std::nullopt;
}

int runDryRun(const Args& args) {
    platform::ClientProfile profile;
    std::array<std::uint8_t, 16> guid{};
    if (RAND_bytes(guid.data(), static_cast<int>(guid.size())) != 1) {
        std::cerr << "[dry] could not generate temporary device identifier\n";
        return 1;
    }

    // Heartbeat frame
    const std::string heartbeatCmd = "Heartbeat.Alive";
    const std::array<std::uint8_t, 4> heartbeatBody{0x00, 0x00, 0x00, 0x04};
    const auto heartbeatInner = codec::buildSsoFrame(
        codec::buildSso13Head(heartbeatCmd), heartbeatBody);
    const auto heartbeatFrame = codec::buildServiceFrame(
        codec::ServiceProtocol::Protocol13, codec::EncryptType::None, args.uin,
        args.seq, heartbeatInner);
    std::cout << "[dry] heartbeat frame " << heartbeatFrame.size() << "B\n";

    auto parsedHeartbeat = codec::parseServiceFrame(heartbeatFrame);
    if (!parsedHeartbeat) {
        std::cerr << "[dry] heartbeat self-parse FAILED\n";
        return 1;
    }
    std::cout << "[dry] heartbeat self-parse ok: proto="
              << static_cast<int>(parsedHeartbeat->protocol)
              << " layout=" << parsedHeartbeat->layout
              << " enc=" << static_cast<int>(parsedHeartbeat->encrypt) << "\n";
    {
        codec::Reader sso(parsedHeartbeat->cipher);
        std::span<const std::uint8_t> head;
        std::span<const std::uint8_t> body;
        if (!sso.pref32Incl(head)) {
            std::cerr << "[dry] heartbeat SSO head prefix FAILED\n";
            return 1;
        }
        codec::Reader headReader(head);
        std::string cmd;
        std::string cookies;
        std::string reserved;
        if (!headReader.pref32Incl(cmd) || !headReader.pref32Incl(cookies) ||
            !headReader.pref32Incl(reserved) || cmd != heartbeatCmd ||
            headReader.remaining() != 0) {
            std::cerr << "[dry] heartbeat SSO head FAILED\n";
            return 1;
        }
        if (!sso.pref32Incl(body) ||
            !std::equal(body.begin(), body.end(), heartbeatBody.begin(), heartbeatBody.end())) {
            std::cerr << "[dry] heartbeat SSO body FAILED\n";
            return 1;
        }
        std::cout << "[dry] heartbeat sso: cmd=" << cmd << " reserved=" << reserved.size()
                  << "B body=" << body.size() << "B\n";
    }

    // trans_emp 0x31 packet
    auto qrRequest = wtlogin::buildTransEmp31(profile, guid);
    if (!qrRequest) {
        std::cerr << "[dry] trans_emp build FAILED: " << qrRequest.error() << "\n";
        return 1;
    }
    std::cout << "[dry] trans_emp packet " << qrRequest->packet.size() << "B\n";

    codec::Sso12Options ssoOptions;
    ssoOptions.sequence = args.seq + 2;
    ssoOptions.subAppId = profile.subAppId;
    ssoOptions.command = args.qrCommand;
    ssoOptions.guidHex = toHex(guid);
    ssoOptions.version = profile.version;
    ssoOptions.secInfo.extra = std::vector<std::uint8_t>(48, 0x5a);
    const auto qrInner =
        codec::buildSsoFrame(codec::buildSso12Head(ssoOptions), qrRequest->packet);
    const auto qrFrame = codec::buildServiceFrame(codec::ServiceProtocol::Protocol12,
                                                  codec::EncryptType::Empty, args.uin,
                                                  0, qrInner);
    std::cout << "[dry] trans_emp service frame " << qrFrame.size() << "B\n";
    auto parsedQr = codec::parseServiceFrame(qrFrame);
    if (!parsedQr) {
        std::cerr << "[dry] trans_emp service self-parse FAILED\n";
        return 1;
    }
    auto qrPlain = codec::decryptServicePayload(*parsedQr, crypto::kZeroTeaKey);
    if (!qrPlain) {
        std::cerr << "[dry] trans_emp zero-key decrypt FAILED\n";
        return 1;
    }
    {
        codec::Reader outer(*qrPlain);
        std::span<const std::uint8_t> head;
        std::span<const std::uint8_t> body;
        if (!outer.pref32Incl(head) || !outer.pref32Incl(body)) {
            std::cerr << "[dry] trans_emp SSO prefixes FAILED\n";
            return 1;
        }
        codec::Reader hr(head);
        std::int32_t seq = 0;
        std::int32_t subAppId = 0;
        std::int32_t marker = 0;
        std::uint8_t markerByte = 0;
        std::span<const std::uint8_t> flags;
        std::string tgt;
        std::string cmd;
        std::string cookies;
        std::string guidHex;
        std::string empty;
        std::uint16_t versionLen = 0;
        std::span<const std::uint8_t> version;
        std::string reserved;
        const bool headOk =
            hr.i32(seq) && hr.i32(subAppId) && hr.i32(marker) &&
            hr.raw(10, flags) && hr.u8(markerByte) &&
            std::all_of(flags.begin(), flags.end(), [](std::uint8_t b) { return b == 0; }) &&
            hr.raw(1, flags) && flags[0] == 0 &&
            hr.pref32Incl(tgt) && hr.pref32Incl(cmd) && hr.pref32Incl(cookies) &&
            hr.pref32Incl(guidHex) && hr.pref32Incl(empty) && hr.u16(versionLen) &&
            hr.raw(profile.version.size(), version) && hr.pref32Incl(reserved);
        const auto versionBytes = std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(profile.version.data()),
            profile.version.size());
        if (!headOk || seq != args.seq + 2 || subAppId != profile.subAppId || marker != 2052 ||
            markerByte != 0x02 || cmd != args.qrCommand || !tgt.empty() ||
            guidHex != toHex(guid) || versionLen != 2 + profile.version.size() ||
            !std::equal(version.begin(), version.end(), versionBytes.begin()) ||
            reserved.empty() || hr.remaining() != 0) {
            std::cerr << "[dry] trans_emp SSO head FAILED\n";
            return 1;
        }
        if (body.size() != qrRequest->packet.size() ||
            !std::equal(body.begin(), body.end(), qrRequest->packet.begin())) {
            std::cerr << "[dry] trans_emp SSO body FAILED\n";
            return 1;
        }
        std::cout << "[dry] trans_emp sso: cmd=" << cmd << " payload=" << body.size()
                  << "B reserved=" << reserved.size() << "B\n";
    }
    std::cout << "[dry] all self-checks passed\n";
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::cout << std::unitbuf;
    Args args;
    if (!parseArgs(argc, argv, args)) {
        printUsage();
        return 2;
    }
    if (args.seq == 0) {
        std::random_device rd;
        args.seq = static_cast<std::int32_t>(rd() %
            (static_cast<unsigned int>(std::numeric_limits<std::int32_t>::max()) -
             static_cast<unsigned int>(2 + args.pollCount))) + 1;
    }
    if (args.seq > std::numeric_limits<std::int32_t>::max() - 2 - args.pollCount) {
        std::cerr << "sequence seed is too large\n";
        return 2;
    }
    platform::ClientProfile profile;

    std::cout << "[probe] uin=" << args.uin << " seq=" << args.seq
              << " appId=" << profile.appId << " version=" << profile.version << "\n";

    if (args.dryRun) {
        return runDryRun(args);
    }

    LoopRuntime runtime;
    trantor::EventLoop* loop = runtime.loop;

    Session session;
    msf::MsfClient msf(loop);
    sign::QSignClient qsign(loop);

    msf.setFrameCallback([&session](std::vector<std::uint8_t> frame) {
        std::lock_guard lock(session.mutex);
        constexpr std::size_t kMaxQueuedBytes = 16 * 1024 * 1024;
        if (session.frames.size() >= 32 || frame.size() > kMaxQueuedBytes - session.queuedBytes) {
            session.failed = true;
            session.failure = "msf: receive queue limit exceeded";
            session.cv.notify_all();
            return;
        }
        session.queuedBytes += frame.size();
        session.frames.push_back(std::move(frame));
        session.cv.notify_all();
    });
    msf.setErrorCallback([&session](std::string error) {
        std::lock_guard lock(session.mutex);
        session.failed = true;
        session.failure = std::move(error);
        session.cv.notify_all();
    });

    auto waitReady = [&]() -> bool {
        std::unique_lock lock(session.mutex);
        if (!session.cv.wait_for(lock, std::chrono::seconds(10),
                                 [&] { return session.ready || session.failed; })) {
            std::cout << "[probe] connect timeout\n";
            return false;
        }
        if (session.failed && !session.ready) {
            std::cout << "[probe] connect failed: " << session.failure << "\n";
            return false;
        }
        if (!session.readyError.empty()) {
            std::cout << "[probe] connect failed: " << session.readyError << "\n";
            return false;
        }
        return session.ready;
    };

    auto nextFrame = [&](std::chrono::steady_clock::time_point deadline)
        -> std::optional<std::vector<std::uint8_t>> {
        std::unique_lock lock(session.mutex);
        if (!session.cv.wait_until(lock, deadline, [&] {
                return !session.frames.empty() || session.failed;
            })) {
            return std::nullopt;
        }
        if (session.frames.empty()) {
            return std::nullopt;
        }
        auto frame = std::move(session.frames.front());
        session.frames.pop_front();
        session.queuedBytes -= frame.size();
        return frame;
    };

    std::cout << "[probe] connecting to " << args.host << ":" << args.port;
    if (args.direct) {
        std::cout << " (direct)\n";
    } else {
        std::cout << " via proxy " << args.proxyHost << ":" << args.proxyPort << "\n";
    }

    msf::MsfOptions options;
    options.host = args.host;
    options.port = args.port;
    if (!args.direct) {
        options.proxyHost = args.proxyHost;
        options.proxyPort = args.proxyPort;
    }
    msf.start(options, [&session](std::string error) {
        std::lock_guard lock(session.mutex);
        session.ready = true;
        session.readyError = std::move(error);
        session.cv.notify_all();
    });
    if (!waitReady()) {
        return 1;
    }
    std::cout << "[probe] msf link ready\n";

    auto signPacket = [&](std::int32_t sequence, std::span<const std::uint8_t> packet)
        -> std::optional<sign::QSignResult> {
        {
            std::lock_guard lock(session.mutex);
            session.signDone = false;
            session.signedResult.reset();
            session.signError.clear();
        }
        qsign.sign(args.signUrl, args.qrCommand, sequence, packet,
                   [&session](std::expected<sign::QSignResult, std::string> result) {
            std::lock_guard lock(session.mutex);
            session.signDone = true;
            if (result) session.signedResult = std::move(*result);
            else session.signError = result.error();
            session.cv.notify_all();
        });
        std::unique_lock lock(session.mutex);
        if (!session.cv.wait_for(lock, std::chrono::seconds(args.signWaitSeconds),
                                 [&] { return session.signDone; })) {
            std::cerr << "[qr] qsign timeout\n";
            return std::nullopt;
        }
        if (!session.signError.empty() || !session.signedResult) {
            std::cerr << "[qr] qsign failed: " << session.signError << "\n";
            return std::nullopt;
        }
        return std::move(session.signedResult);
    };

    const std::vector<std::pair<std::string, std::array<std::uint8_t, 16>>> zeroOnly = {
        {"zero", crypto::kZeroTeaKey}};

    if (args.heartbeat) {
        const std::string heartbeatCmd = "Heartbeat.Alive";
        const std::array<std::uint8_t, 4> heartbeatBody{0x00, 0x00, 0x00, 0x04};
        const auto inner = codec::buildSsoFrame(
            codec::buildSso13Head(heartbeatCmd), heartbeatBody);
        auto frame = codec::buildServiceFrame(codec::ServiceProtocol::Protocol13,
                                              codec::EncryptType::None, args.uin,
                                              args.seq, inner);
        std::cout << "[probe] -> Heartbeat.Alive (" << frame.size() << "B)\n";
        msf.send(std::move(frame));

        if (auto reply = nextFrame(std::chrono::steady_clock::now() +
                                   std::chrono::seconds(args.waitSeconds))) {
            auto parsed = decodeReply(*reply, zeroOnly);
            if (parsed) {
                std::cout << "[probe] <- heartbeat reply: cmd="
                          << (parsed->sso.command == heartbeatCmd ? "Heartbeat.Alive" : "<unexpected>")
                          << " seq=" << parsed->sso.sequence
                          << " ret=" << parsed->sso.retcode
                          << " dataFlag=" << parsed->sso.dataFlag
                          << " payload=" << parsed->sso.payload.size() << "B\n";
            } else {
                std::cout << "[probe] <- frame " << reply->size()
                          << "B (not decodable with zero key)\n";
            }
        } else {
            std::cout << "[probe] no heartbeat reply within " << args.waitSeconds
                      << "s\n";
        }
    }

    if (args.qr) {
        std::array<std::uint8_t, 16> guid{};
        if (RAND_bytes(guid.data(), static_cast<int>(guid.size())) != 1) {
            std::cerr << "[qr] could not generate temporary device identifier\n";
            return 1;
        }
        auto request = wtlogin::buildTransEmp31(profile, guid);
        if (!request) {
            std::cerr << "[qr] build failed: " << request.error() << "\n";
            return 1;
        }
        std::cout << "[qr] trans_emp packet " << request->packet.size() << "B\n";

        const std::int32_t signSeq = args.seq + 2;
        std::cout << "[qr] signing request (cmd=" << args.qrCommand
                  << " seq=" << signSeq << ")\n";
        auto signedResult = signPacket(signSeq, request->packet);
        if (!signedResult) return 1;
        std::cout << "[qr] signature sign=" << signedResult->sign.size()
                  << "B token=" << signedResult->token.size()
                  << "B extra=" << signedResult->extra.size() << "B\n";

        codec::Sso12Options ssoOptions;
        ssoOptions.sequence = signSeq;
        ssoOptions.subAppId = profile.subAppId;
        ssoOptions.command = args.qrCommand;
        ssoOptions.guidHex = toHex(guid);
        ssoOptions.version = profile.version;
        ssoOptions.secInfo.sign = signedResult->sign;
        ssoOptions.secInfo.token = signedResult->token;
        ssoOptions.secInfo.extra = signedResult->extra;

        const auto inner =
            codec::buildSsoFrame(codec::buildSso12Head(ssoOptions), request->packet);
        auto frame = codec::buildServiceFrame(codec::ServiceProtocol::Protocol12,
                                              codec::EncryptType::Empty, args.uin, 0,
                                              inner);
        std::cout << "[qr] -> " << args.qrCommand << " (" << frame.size() << "B)\n";
        msf.send(std::move(frame));

        const std::vector<std::pair<std::string, std::array<std::uint8_t, 16>>> keys = {
            {"zero", crypto::kZeroTeaKey},
            {"wt-ecdh", request->shareKey},
            {"random", request->randomKey},
        };

        bool gotQr = false;
        std::vector<std::uint8_t> qrSessionSig;
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::seconds(args.waitSeconds);
        while (!gotQr && std::chrono::steady_clock::now() < deadline) {
            auto reply = nextFrame(deadline);
            if (!reply) {
                break;
            }
            auto parsed = decodeReply(*reply, keys);
            if (!parsed) {
                std::cout << "[qr] <- frame " << reply->size()
                          << "B (not decodable)\n";
                continue;
            }
            std::cout << "[qr] <- reply cmd="
                      << (parsed->sso.command == args.qrCommand ? args.qrCommand : "<unexpected>")
                      << " seq=" << parsed->sso.sequence
                      << " ret=" << parsed->sso.retcode
                      << " dataFlag=" << parsed->sso.dataFlag
                      << " payload=" << parsed->sso.payload.size()
                      << "B key=" << parsed->keyName << "\n";
            if (parsed->sso.command != args.qrCommand || parsed->sso.sequence != signSeq ||
                parsed->sso.retcode != 0) {
                continue;
            }
            auto qr = wtlogin::parseTransEmpReply(parsed->sso.payload,
                                                  request->clientPrivate);
            if (!qr) {
                std::cout << "[qr] wtlogin parse failed: " << qr.error() << "\n";
                continue;
            }
            std::cout << "[qr] code2d cmd=0x" << std::hex << qr->command << std::dec
                      << " appId=" << qr->appId
                      << " ret=" << static_cast<int>(qr->retcode)
                      << " sig=" << qr->sig.size() << "B tlvs=" << qr->tlvs.size()
                      << "\n";
            std::string tags;
            for (const auto& tlv : qr->tlvs) {
                if (!tags.empty()) {
                    tags += ",";
                }
                char buf[8];
                std::snprintf(buf, sizeof(buf), "0x%02X", tlv.tag);
                tags += buf;
            }
            std::cout << "[qr] tlv tags: " << tags << "\n";
            if (qr->command == 0x31 && qr->retcode == 0 &&
                !qr->qrUrl.empty() && !qr->qrSig.empty()) {
                // QR URLs can embed the QR signature (for example in a query
                // parameter), so neither value is safe to put in a log.
                std::cout << "[qr] QR URL and signature received (redacted; "
                          << qr->qrUrl.size() << "B / " << qr->qrSig.size() << "B)\n";
                qrSessionSig = std::move(qr->sig);
                gotQr = true;
            }
        }
        if (!gotQr) {
            std::cout << "[qr] no QR URL received within " << args.waitSeconds
                      << "s\n";
            return 1;
        }
        if (args.observePoll) {
            session::QrLoginFlow flow;
            const auto interval = std::chrono::seconds(args.pollIntervalSeconds);
            const auto budget = std::chrono::seconds(
                args.pollCount * (args.pollIntervalSeconds + args.waitSeconds +
                                  args.signWaitSeconds) + 5);
            if (!flow.start(session::QrLoginFlow::Clock::now(), budget, interval)) {
                std::cerr << "[poll] could not start observation window\n";
                return 1;
            }
            for (int index = 0; index < args.pollCount; ++index) {
                const auto nextPoll = flow.nextPollAt();
                if (!nextPoll) break;
                std::this_thread::sleep_until(*nextPoll); // probe thread, never the I/O loop
                const auto token = flow.beginPoll(session::QrLoginFlow::Clock::now());
                if (!token) {
                    std::cerr << "[poll] observation window expired\n";
                    return 1;
                }
                auto poll = wtlogin::buildTransEmp12(profile, *request, qrSessionSig);
                if (!poll) {
                    std::cerr << "[poll] build failed: " << poll.error() << "\n";
                    return 1;
                }
                const std::int32_t pollSeq = signSeq + 1 + index;
                auto pollSignature = signPacket(pollSeq, *poll);
                if (!pollSignature) return 1;
                ssoOptions.sequence = pollSeq;
                ssoOptions.secInfo.sign = std::move(pollSignature->sign);
                ssoOptions.secInfo.token = std::move(pollSignature->token);
                ssoOptions.secInfo.extra = std::move(pollSignature->extra);
                const auto pollInner = codec::buildSsoFrame(codec::buildSso12Head(ssoOptions), *poll);
                auto pollFrame = codec::buildServiceFrame(codec::ServiceProtocol::Protocol12,
                                                         codec::EncryptType::Empty, args.uin, 0,
                                                         pollInner);
                std::cout << "[poll] -> status request (" << poll->size() << "B)\n";
                msf.send(std::move(pollFrame));
                const auto pollDeadline = std::chrono::steady_clock::now() +
                                          std::chrono::seconds(args.waitSeconds);
                bool observed = false;
                while (auto reply = nextFrame(pollDeadline)) {
                    auto parsed = decodeReply(*reply, keys);
                    if (!parsed || parsed->sso.command != args.qrCommand ||
                        parsed->sso.sequence != pollSeq || parsed->sso.retcode != 0) continue;
                    auto code2d = wtlogin::decryptTransEmpCode2d(parsed->sso.payload,
                                                                 request->clientPrivate);
                    if (!code2d) {
                        std::cerr << "[poll] could not decode code2d response\n";
                        return 1;
                    }
                    auto status = wtlogin::parseTransEmp12Code2d(*code2d, profile.appId);
                    if (!code2d->empty()) OPENSSL_cleanse(code2d->data(), code2d->size());
                    if (!status) {
                        std::cerr << "[poll] invalid status response: " << status.error() << "\n";
                        return 1;
                    }
                    std::cout << "[poll] status=" << pollStateName(status->state) << "\n";
                    const auto updated = flow.completePoll(*token, *status,
                                                           session::QrLoginFlow::Clock::now());
                    observed = updated.has_value() && status->state != wtlogin::QrPollState::Invalid;
                    break;
                }
                if (!observed) {
                    std::cerr << "[poll] no matching status response\n";
                    return 1;
                }
                if (flow.state() == session::QrLoginState::Confirmed) {
                    std::cout << "[poll] confirmation observed; ticket exchange is not implemented\n";
                    break;
                }
                if (flow.state() == session::QrLoginState::Expired ||
                    flow.state() == session::QrLoginState::Cancelled) break;
            }
        }
    }

    msf.stop();
    std::cout << "[probe] done\n";
    return 0;
}
