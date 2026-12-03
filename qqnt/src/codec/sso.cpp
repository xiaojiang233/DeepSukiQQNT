#include "deepsuki/qqnt/codec/sso.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"

#include <openssl/rand.h>
#include <zlib.h>

#include <array>
#include <limits>

namespace deepsuki::qqnt::codec {
namespace {

constexpr std::size_t kMaxInflatedSize = 16 * 1024 * 1024;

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

std::span<const std::uint8_t> asBytes(std::string_view s) {
    return std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(s.data()),
                                         s.size());
}

std::vector<std::uint8_t> buildReserved(const Sso12Options& options, bool protocol13) {
    ProtoWriter pb;
    if (protocol13) {
        pb.varintField(9, 0);
        pb.varintField(11, options.localeId);
    }
    // Protocol 12 uses the same profile identifier in its header and field 12.
    pb.stringField(12, protocol13 ? options.qimei : options.guidHex);
    pb.stringField(15, options.traceParent);
    pb.stringField(16, options.uid);
    if (protocol13) {
        pb.varintField(19, 0);
        pb.varintField(20, options.ipStackType <= 4 ? options.ipStackType : 0);
        pb.varintField(21, options.traceParent.empty() ? 0 : 2);
    }
    const auto secInfo = buildSecInfoBytes(options.secInfo);
    if (!secInfo.empty()) {
        pb.bytesField(24, secInfo);
    }
    return pb.take();
}

} // namespace

std::string makeTraceParent() {
    std::array<std::uint8_t, 24> random{};
    RAND_bytes(random.data(), static_cast<int>(random.size()));
    std::string out = "01-";
    out += toHex(std::span<const std::uint8_t>(random.data(), 16));
    out += '-';
    out += toHex(std::span<const std::uint8_t>(random.data() + 16, 8));
    out += "-01";
    return out;
}

std::vector<std::uint8_t> buildSecInfoBytes(const SecInfo& secInfo) {
    ProtoWriter pb;
    pb.bytesField(1, secInfo.sign);
    pb.bytesField(2, secInfo.token);
    pb.bytesField(3, secInfo.extra);
    return pb.take();
}

std::vector<std::uint8_t> buildSso12Head(const Sso12Options& options) {
    Writer w;
    w.i32(options.sequence);
    w.i32(options.subAppId);
    w.i32(2052);
    for (int i = 0; i < 10; ++i) {
        w.u8(0);
    }
    w.u8(0x02);
    w.u8(0);
    w.pref32Incl(options.tgt);                       // TGT (A2)
    w.pref32Incl(asBytes(options.command));          // command
    w.pref32Incl({});                                // message cookies
    w.pref32Incl(asBytes(options.guidHex));          // guid (hex string)
    w.pref32Incl({});
    // QQNT writes a 16-bit length prefix inclusive of the 2-byte prefix itself.
    w.u16(static_cast<std::uint16_t>(2 + options.version.size()));
    w.raw(asBytes(options.version));
    w.pref32Incl(buildReserved(options, false));
    return w.take();
}

std::vector<std::uint8_t> buildSso13Head(std::string_view command,
                                         std::string_view traceParent,
                                         const SecInfo& secInfo,
                                         std::string_view deviceIdentifier,
                                         std::string_view uid) {
    Sso12Options scratch;
    scratch.command = std::string(command);
    scratch.traceParent = traceParent.empty() ? makeTraceParent() : std::string(traceParent);
    scratch.secInfo = secInfo;
    scratch.qimei = deviceIdentifier;
    scratch.uid = uid;

    Writer w;
    w.pref32Incl(asBytes(scratch.command));
    w.pref32Incl({});                                // message cookies
    w.pref32Incl(buildReserved(scratch, true));
    return w.take();
}

std::vector<std::uint8_t> buildSsoFrame(std::span<const std::uint8_t> head,
                                        std::span<const std::uint8_t> body) {
    Writer w;
    w.pref32Incl(head);
    w.pref32Incl(body);
    return w.take();
}

std::expected<SsoResponse, std::string> parseSsoResponse(std::span<const std::uint8_t> plain) {
    Reader outer(plain);
    std::span<const std::uint8_t> headView;
    std::span<const std::uint8_t> bodyView;
    if (!outer.pref32Incl(headView)) {
        return std::unexpected("SSO reply: bad head length prefix");
    }
    if (!outer.pref32Incl(bodyView)) {
        return std::unexpected("SSO reply: bad body length prefix");
    }

    Reader hr(headView);
    SsoResponse resp;
    std::span<const std::uint8_t> cookies;
    if (!hr.i32(resp.sequence) || !hr.i32(resp.retcode) ||
        !hr.pref32Incl(resp.extra) || !hr.pref32Incl(resp.command) ||
        !hr.pref32Incl(cookies) || !hr.i32(resp.dataFlag) ||
        !hr.pref32Incl(resp.reserve)) {
        return std::unexpected("SSO reply: truncated head");
    }

    if (resp.dataFlag == 1) {
        auto inflated = zlibInflate(bodyView);
        if (!inflated) {
            return std::unexpected("SSO reply: zlib inflate failed");
        }
        resp.payload = std::move(*inflated);
    } else if (resp.dataFlag == 0 || resp.dataFlag == 4) {
        resp.payload.assign(bodyView.begin(), bodyView.end());
    } else {
        return std::unexpected("SSO reply: unsupported data flag");
    }
    return resp;
}

std::expected<std::vector<std::uint8_t>, std::string>
zlibInflate(std::span<const std::uint8_t> data) {
    if (data.size() > std::numeric_limits<uInt>::max()) {
        return std::unexpected("inflate input too large");
    }
    z_stream strm{};
    if (inflateInit(&strm) != Z_OK) {
        return std::unexpected("inflateInit failed");
    }
    std::vector<std::uint8_t> out;
    std::array<std::uint8_t, 65536> chunk{};
    strm.next_in = const_cast<Bytef*>(data.data());
    strm.avail_in = static_cast<uInt>(data.size());
    int ret = Z_OK;
    do {
        strm.next_out = chunk.data();
        strm.avail_out = static_cast<uInt>(chunk.size());
        ret = inflate(&strm, Z_NO_FLUSH);
        if (ret != Z_OK && ret != Z_STREAM_END) {
            inflateEnd(&strm);
            return std::unexpected("inflate failed with code " + std::to_string(ret));
        }
        const auto produced = chunk.size() - strm.avail_out;
        if (produced > kMaxInflatedSize - out.size()) {
            inflateEnd(&strm);
            return std::unexpected("inflate output too large");
        }
        out.insert(out.end(), chunk.begin(),
                   chunk.begin() + static_cast<std::ptrdiff_t>(produced));
    } while (ret != Z_STREAM_END);
    inflateEnd(&strm);
    return out;
}

std::vector<std::uint8_t> zlibDeflate(std::span<const std::uint8_t> data) {
    uLongf bound = compressBound(static_cast<uLong>(data.size()));
    std::vector<std::uint8_t> out(bound);
    if (compress2(out.data(), &bound, data.data(), static_cast<uLong>(data.size()),
                  Z_DEFAULT_COMPRESSION) != Z_OK) {
        return {};
    }
    out.resize(bound);
    return out;
}

} // namespace deepsuki::qqnt::codec
