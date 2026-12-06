#include "deepsuki/qqnt/protocol/system_services.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"

#include <openssl/rand.h>

namespace deepsuki::qqnt::protocol {
namespace {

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

std::uint32_t randomU32() {
    std::uint32_t v = 0;
    if (RAND_bytes(reinterpret_cast<std::uint8_t*>(&v), sizeof(v)) != 1) {
        return 0x5A5A5A5Au;
    }
    return v == 0 ? 1u : v;
}

} // namespace

std::vector<std::uint8_t> encodeOidb(std::uint32_t command, std::uint32_t service,
                                     std::span<const std::uint8_t> body,
                                     std::uint32_t reserved) {
    codec::ProtoWriter w;
    w.varintField(1, command);
    w.varintField(2, service);
    w.messageField(4, body);
    if (reserved != 0) {
        w.varintField(12, reserved);
    }
    return w.take();
}

std::vector<std::uint8_t> buildInputStatusOidb(std::string_view uid, std::uint32_t eventType) {
    codec::ProtoWriter body;
    body.nestedField(1, [&](codec::ProtoWriter& request) {
        request.stringField(1, uid);
        request.varintField(2, 0);
        request.varintField(3, eventType);
    }, true);
    return encodeOidb(0xcd4, 1, body.data());
}

std::expected<OidbEnvelope, std::string> decodeOidb(std::span<const std::uint8_t> payload) {
    codec::ProtoReader r(payload);
    OidbEnvelope env;
    std::uint32_t field = 0;
    std::uint32_t wt = 0;
    while (r.nextField(field, wt)) {
        switch (field) {
            case 1:
                if (wt != 0 || !r.readU32(env.command)) return std::unexpected("oidb: bad command");
                break;
            case 2:
                if (wt != 0 || !r.readU32(env.service)) return std::unexpected("oidb: bad service");
                break;
            case 3:
                if (wt != 0 || !r.readU32(env.result)) return std::unexpected("oidb: bad result");
                break;
            case 4:
                if (wt != 2 || !r.readBytesVec(env.body)) return std::unexpected("oidb: bad body");
                break;
            case 5:
                if (wt != 2 || !r.readString(env.message)) return std::unexpected("oidb: bad message");
                break;
            case 12:
                if (wt != 0 || !r.readU32(env.reserved)) return std::unexpected("oidb: bad reserved");
                break;
            default:
                if (!r.skipField(wt)) return std::unexpected("oidb: malformed field");
                break;
        }
    }
    if (!r.done()) return std::unexpected("oidb: truncated message");
    return env;
}

std::vector<std::uint8_t> buildSsoInfoSyncRequest(
    const platform::ClientProfile& profile,
    const session::DeviceIdentity& device,
    std::uint32_t reqRandom,
    bool userTriggered) {
    const std::uint32_t rnd = reqRandom != 0 ? reqRandom : randomU32();
    const std::string guidHex = toHex(device.guid);

    codec::ProtoWriter w;
    w.varintField(1, profile.usesRegisterProxyOnlineFields ? 1759 : 735); // SyncFlag
    w.varintField(2, rnd); // ReqRandom
    w.varintField(4, 2);   // CurActiveStatus
    w.varintField(5, 0);   // GroupLastMsgTime

    w.nestedField(6, [](codec::ProtoWriter& c2c) { // C2CSyncInfo
        c2c.nestedField(1, [](codec::ProtoWriter& cookie) {
            cookie.varintField(1, 0);
        }, true);
        c2c.varintField(2, 0);
        c2c.nestedField(3, [](codec::ProtoWriter& cookie) {
            cookie.varintField(1, 0);
        }, true);
    }, true);

    w.nestedField(8, [](codec::ProtoWriter&) {}, true); // NormalConfig

    const bool registerTriggeredByUser = profile.usesRegisterProxyOnlineFields && userTriggered;
    w.nestedField(9, [&](codec::ProtoWriter& reg) { // RegisterInfo
        reg.stringFieldAlways(1, guidHex);
        reg.varintField(2, 0); // KickPC
        reg.stringFieldAlways(3, profile.version);
        reg.varintField(4, !registerTriggeredByUser); // IsFirstRegisterProxyOnline is the inverse of RegType.
        reg.varintField(5, 2052); // LocaleId
        reg.nestedField(6, [&](codec::ProtoWriter& dev) {
            dev.stringFieldAlways(1, device.deviceName);
            dev.stringFieldAlways(2, profile.kernel);
            dev.stringFieldAlways(3, "");
            dev.stringFieldAlways(4, "");
            dev.stringFieldAlways(5, profile.vendorOs);
        }, true);
        reg.varintField(7, 0); // SetMute
        reg.varintField(8, 6); // RegisterVendorType
        reg.varintField(9, registerTriggeredByUser); // RegType
        reg.nestedField(10, [](codec::ProtoWriter& busi) {
            busi.varintField(1, 1);
            busi.varintField(2, 1);
        }, true);
        reg.varintField(11, 0); // BatteryStatus
        reg.varintField(12, 1); // Field12
        if (profile.usesRegisterProxyOnlineFields) {
            reg.nestedField(14, [](codec::ProtoWriter& silence) {
                silence.varintField(1, 0); // SilenceStatus
                silence.varintField(2, 0); // SilentVersion
            }, true);
            reg.varintField(16, 0); // Scene
            reg.varintField(17, 0); // InBackgroundTime
            reg.varintField(18, 0); // IsChatOnFocus
        }
    }, true);

    w.nestedField(10, [](codec::ProtoWriter& mapEntry) { // Unknown map {0: 2}
        mapEntry.varintField(1, 0);
        mapEntry.varintField(2, 2);
    }, true);

    w.nestedField(11, [](codec::ProtoWriter& appState) {
        appState.varintField(1, 0);
        appState.varintField(2, 0);
        appState.varintField(3, 0);
    }, true);

    return w.take();
}

std::expected<SsoInfoSyncResult, std::string> parseSsoInfoSyncResponse(
    std::span<const std::uint8_t> payload) {
    codec::ProtoReader root(payload);
    SsoInfoSyncResult result;
    std::uint32_t f = 0;
    std::uint32_t wt = 0;
    while (root.nextField(f, wt)) {
        if (f == 7 && wt == 2) {
            std::span<const std::uint8_t> regBytes;
            if (!root.readBytes(regBytes)) {
                return std::unexpected("infosync: malformed RegisterResponse");
            }
            codec::ProtoReader rr(regBytes);
            std::uint32_t rf = 0;
            std::uint32_t rwt = 0;
            while (rr.nextField(rf, rwt)) {
                if (rf == 2 && rwt == 2) {
                    if (!rr.readString(result.message)) {
                        return std::unexpected("infosync: malformed RegisterResponse.Msg");
                    }
                } else if (!rr.skipField(rwt)) {
                    return std::unexpected("infosync: invalid RegisterResponse field");
                }
            }
        } else if (!root.skipField(wt)) {
            return std::unexpected("infosync: malformed response");
        }
    }
    if (!root.done()) {
        return std::unexpected("infosync: truncated response");
    }
    result.registered = (result.message == "register success");
    return result;
}

std::vector<std::uint8_t> buildSsoHeartBeatRequest() {
    codec::ProtoWriter w;
    w.varintField(1, 1); // Type = 1
    return w.take();
}

std::expected<std::uint64_t, std::string> parseSsoHeartBeatResponse(
    std::span<const std::uint8_t> payload) {
    codec::ProtoReader r(payload);
    std::uint64_t interval = 0;
    std::uint32_t f = 0;
    std::uint32_t wt = 0;
    while (r.nextField(f, wt)) {
        if (f == 3 && wt == 0) {
            if (!r.readU64(interval)) return std::unexpected("ssoheartbeat: bad interval");
        } else if (!r.skipField(wt)) {
            return std::unexpected("ssoheartbeat: malformed response");
        }
    }
    if (!r.done()) return std::unexpected("ssoheartbeat: truncated response");
    return interval;
}

std::vector<std::uint8_t> buildSsoUnregisterRequest() {
    codec::ProtoWriter w;
    w.varintField(1, 1); // RegType = 1
    w.nestedField(2, [](codec::ProtoWriter&) {}, true); // empty DeviceInfo
    w.varintField(3, 1); // UserTrigger = 1
    return w.take();
}

std::expected<std::string, std::string> parseSsoUnregisterResponse(
    std::span<const std::uint8_t> payload) {
    codec::ProtoReader r(payload);
    std::string msg;
    std::uint32_t f = 0;
    std::uint32_t wt = 0;
    while (r.nextField(f, wt)) {
        if (f == 2 && wt == 2) {
            if (!r.readString(msg)) return std::unexpected("unregister: bad msg");
        } else if (!r.skipField(wt)) {
            return std::unexpected("unregister: malformed response");
        }
    }
    if (!r.done()) return std::unexpected("unregister: truncated response");
    return msg;
}

std::expected<KickNtNotice, std::string> parseKickNtNotice(
    std::span<const std::uint8_t> payload) {
    codec::ProtoReader r(payload);
    KickNtNotice notice;
    std::uint32_t f = 0;
    std::uint32_t wt = 0;
    while (r.nextField(f, wt)) {
        switch (f) {
            case 1:
                if (wt != 0 || !r.readI64(notice.uin)) return std::unexpected("kicknt: bad uin");
                break;
            case 2:
                if (wt != 0 || !r.readBool(notice.isSameDevice)) return std::unexpected("kicknt: bad flag");
                break;
            case 3:
                if (wt != 2 || !r.readString(notice.tipsInfo)) return std::unexpected("kicknt: bad info");
                break;
            case 4:
                if (wt != 2 || !r.readString(notice.tipsTitle)) return std::unexpected("kicknt: bad title");
                break;
            default:
                if (!r.skipField(wt)) return std::unexpected("kicknt: malformed field");
                break;
        }
    }
    if (!r.done()) return std::unexpected("kicknt: truncated message");
    return notice;
}

std::vector<std::uint8_t> buildSetStatusRequest(const SetStatusRequest& req) {
    codec::ProtoWriter w;
    w.signedVarintField(1, req.status);
    w.signedVarintField(2, req.extStatus);
    w.signedVarintField(3, req.batteryStatus);
    if (req.hasCustomExt) {
        w.nestedField(4, [&](codec::ProtoWriter& ext) {
            ext.varintField(1, req.customFaceId);
            ext.stringFieldAlways(2, req.customWording);
            ext.varintField(3, req.customFaceType);
        }, true);
    }
    return w.take();
}

std::expected<SetStatusResult, std::string> parseSetStatusResponse(
    std::span<const std::uint8_t> payload) {
    SetStatusResult res;
    if (payload.empty()) return res;
    codec::ProtoReader r(payload);
    std::uint32_t f = 0;
    std::uint32_t wt = 0;
    while (r.nextField(f, wt)) {
        if (f == 1 && wt == 0) {
            if (!r.readI32(res.errCode)) return std::unexpected("setstatus: bad errcode");
        } else if (f == 2 && wt == 2) {
            if (!r.readString(res.errMsg)) return std::unexpected("setstatus: bad errmsg");
        } else if (!r.skipField(wt)) {
            return std::unexpected("setstatus: malformed response");
        }
    }
    if (!r.done()) return std::unexpected("setstatus: truncated response");
    return res;
}

std::vector<std::uint8_t> buildFetchCookiesOidb(const std::vector<std::string>& domains) {
    codec::ProtoWriter body;
    for (const auto& d : domains) {
        body.stringFieldAlways(1, d);
    }
    return encodeOidb(0x102A, 0, body.data());
}

std::expected<std::map<std::string, std::string>, std::string> parseFetchCookiesOidb(
    std::span<const std::uint8_t> payload) {
    auto env = decodeOidb(payload);
    if (!env) return std::unexpected(env.error());
    if (env->result != 0) {
        return std::unexpected("oidb 0x102a_0 error " + std::to_string(env->result) + ": " + env->message);
    }
    std::map<std::string, std::string> pskeys;
    codec::ProtoReader r(env->body);
    std::uint32_t f = 0;
    std::uint32_t wt = 0;
    while (r.nextField(f, wt)) {
        if (f == 1 && wt == 2) {
            std::span<const std::uint8_t> entryBytes;
            if (!r.readBytes(entryBytes)) return std::unexpected("cookies: bad map entry");
            codec::ProtoReader er(entryBytes);
            std::string k;
            std::string v;
            std::uint32_t ef = 0;
            std::uint32_t ewt = 0;
            while (er.nextField(ef, ewt)) {
                if (ef == 1 && ewt == 2) (void)er.readString(k);
                else if (ef == 2 && ewt == 2) (void)er.readString(v);
                else if (!er.skipField(ewt)) break;
            }
            if (!k.empty()) pskeys[std::move(k)] = std::move(v);
        } else if (!r.skipField(wt)) {
            return std::unexpected("cookies: malformed body");
        }
    }
    return pskeys;
}

std::vector<std::uint8_t> buildFetchClientKeyOidb() {
    return encodeOidb(0x102A, 1, {});
}

std::expected<ClientKeyResult, std::string> parseFetchClientKeyOidb(
    std::span<const std::uint8_t> payload) {
    auto env = decodeOidb(payload);
    if (!env) return std::unexpected(env.error());
    if (env->result != 0) {
        return std::unexpected("oidb 0x102a_1 error " + std::to_string(env->result) + ": " + env->message);
    }
    ClientKeyResult out;
    codec::ProtoReader r(env->body);
    std::uint32_t f = 0;
    std::uint32_t wt = 0;
    while (r.nextField(f, wt)) {
        if (f == 3 && wt == 2) {
            if (!r.readString(out.key)) return std::unexpected("clientkey: bad key");
        } else if (f == 4 && wt == 0) {
            if (!r.readU32(out.expiration)) return std::unexpected("clientkey: bad expiration");
        } else if (!r.skipField(wt)) {
            return std::unexpected("clientkey: malformed body");
        }
    }
    return out;
}

} // namespace deepsuki::qqnt::protocol
