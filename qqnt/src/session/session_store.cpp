#include "deepsuki/qqnt/session/session_store.hpp"

#include "deepsuki/qqnt/codec/mini_proto.hpp"
#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"

#include <openssl/crypto.h>
#include <openssl/rand.h>

namespace deepsuki::qqnt::session {
namespace {

void cleanseVector(std::vector<std::uint8_t>& v) noexcept {
    if (!v.empty()) {
        OPENSSL_cleanse(v.data(), v.size());
        v.clear();
    }
}

void cleanseString(std::string& s) noexcept {
    if (!s.empty()) {
        OPENSSL_cleanse(s.data(), s.size());
        s.clear();
    }
}

struct SensitiveVector {
    std::vector<std::uint8_t> bytes;
    ~SensitiveVector() { cleanseVector(bytes); }
};

void assignClean(std::vector<std::uint8_t>& dst, std::span<const std::uint8_t> src) {
    cleanseVector(dst);
    dst.assign(src.begin(), src.end());
}

std::string parseThirdPartyUid(std::span<const std::uint8_t> tlv543) {
    // ThirdPartyLoginResponse { 9: RespCommonInfo { 11: RspNT { 1: uid } } }
    codec::ProtoReader root(tlv543);
    std::uint32_t f = 0;
    std::uint32_t wt = 0;
    while (root.nextField(f, wt)) {
        if (f == 9 && wt == 2) {
            std::span<const std::uint8_t> commonBytes;
            if (!root.readBytes(commonBytes)) break;
            codec::ProtoReader common(commonBytes);
            std::uint32_t cf = 0;
            std::uint32_t cwt = 0;
            while (common.nextField(cf, cwt)) {
                if (cf == 11 && cwt == 2) {
                    std::span<const std::uint8_t> rspNtBytes;
                    if (!common.readBytes(rspNtBytes)) break;
                    codec::ProtoReader rspNt(rspNtBytes);
                    std::uint32_t rf = 0;
                    std::uint32_t rwt = 0;
                    while (rspNt.nextField(rf, rwt)) {
                        if (rf == 1 && rwt == 2) {
                            std::string uid;
                            if (rspNt.readString(uid)) return uid;
                        } else if (!rspNt.skipField(rwt)) {
                            break;
                        }
                    }
                } else if (!common.skipField(cwt)) {
                    break;
                }
            }
        } else if (!root.skipField(wt)) {
            break;
        }
    }
    return {};
}

std::optional<AccountProfile> parseTlv11a(std::span<const std::uint8_t> val) {
    codec::Reader r(val);
    AccountProfile prof;
    std::uint8_t nickLen = 0;
    std::span<const std::uint8_t> nickBytes;
    if (!r.u16(prof.faceId) || !r.u8(prof.age) || !r.u8(prof.gender) ||
        !r.u8(nickLen) || !r.raw(nickLen, nickBytes)) {
        return std::nullopt;
    }
    prof.nickname.assign(reinterpret_cast<const char*>(nickBytes.data()), nickBytes.size());
    return prof;
}

void parseTlv512(std::span<const std::uint8_t> val, SessionStore& store) {
    store.clearPsKeys();
    codec::Reader r(val);
    std::uint16_t count = 0;
    if (!r.u16(count) || count > 512) return;
    for (std::uint16_t i = 0; i < count; ++i) {
        std::uint16_t domainLen = 0;
        std::uint16_t keyLen = 0;
        std::uint16_t pt4Len = 0;
        std::span<const std::uint8_t> domainView;
        std::span<const std::uint8_t> keyView;
        std::span<const std::uint8_t> pt4View;
        if (!r.u16(domainLen) || !r.raw(domainLen, domainView) ||
            !r.u16(keyLen) || !r.raw(keyLen, keyView) ||
            !r.u16(pt4Len) || !r.raw(pt4Len, pt4View)) {
            break;
        }
        std::string domain(reinterpret_cast<const char*>(domainView.data()), domainView.size());
        std::string key(reinterpret_cast<const char*>(keyView.data()), keyView.size());
        store.setPsKey(std::move(domain), std::move(key));
    }
}

std::expected<void, TicketImportError> applyTlvs(std::span<const codec::TlvView> tlvs,
                                                 std::uint64_t uin,
                                                 SessionStore& store) {
    std::span<const std::uint8_t> a2;
    std::span<const std::uint8_t> d2;
    std::span<const std::uint8_t> d2Key;
    bool haveA2 = false;
    bool haveD2 = false;
    bool haveKey = false;
    for (const auto& tlv : tlvs) {
        std::span<const std::uint8_t>* value = nullptr;
        bool* present = nullptr;
        if (tlv.tag == 0x10a) { value = &a2; present = &haveA2; }
        else if (tlv.tag == 0x143) { value = &d2; present = &haveD2; }
        else if (tlv.tag == 0x305) { value = &d2Key; present = &haveKey; }
        if (!value) continue;
        if (*present) return std::unexpected(TicketImportError::DuplicateTicket);
        *present = true;
        *value = tlv.value;
    }
    if (!haveA2 || !haveD2 || !haveKey) return std::unexpected(TicketImportError::MissingTicket);
    if (!store.replaceCoreTickets(a2, d2, d2Key)) {
        return std::unexpected(TicketImportError::InvalidTicket);
    }

    std::string uid = store.uid();
    for (const auto& tlv : tlvs) {
        switch (tlv.tag) {
            case 0x103:
            case 0x106:
            case 0x108:
            case 0x10c:
            case 0x10d:
            case 0x10e:
            case 0x114:
            case 0x120:
            case 0x133:
            case 0x134:
            case 0x16a:
            case 0x16d:
                store.setExtraTicket(tlv.tag, tlv.value);
                break;
            case 0x11a:
                if (auto prof = parseTlv11a(tlv.value)) {
                    store.setAccountProfile(std::move(*prof));
                }
                break;
            case 0x512:
                parseTlv512(tlv.value, store);
                break;
            case 0x543:
                if (auto parsedUid = parseThirdPartyUid(tlv.value); !parsedUid.empty()) {
                    uid = std::move(parsedUid);
                }
                break;
            default:
                break;
        }
    }
    store.setIdentity(uin, std::move(uid));
    return {};
}

} // namespace

std::expected<DeviceIdentity, std::string> DeviceIdentity::generateRandom(std::string deviceName) {
    DeviceIdentity dev;
    if (RAND_bytes(dev.guid.data(), static_cast<int>(dev.guid.size())) != 1) {
        return std::unexpected("device: RAND_bytes failed");
    }
    if (!deviceName.empty()) {
        dev.deviceName = std::move(deviceName);
    }
    return dev;
}

SessionStore::~SessionStore() { clear(); }

void SessionStore::clear() noexcept {
    credentials_.clear();
    uin_ = 0;
    uid_.clear();
    accountProfile_.reset();
    cleanseVector(a1_);
    cleanseVector(a1Key_);
    cleanseVector(a2Key_);
    cleanseVector(noPicSig_);
    cleanseVector(tgtgtKey_);
    cleanseVector(st_);
    cleanseVector(stKey_);
    cleanseVector(stWeb_);
    cleanseVector(skey_);
    cleanseVector(superKey_);
    cleanseVector(ksid_);
    cleanseVector(wtSessionTicket_);
    cleanseVector(wtSessionTicketKey_);
    clearPsKeys();
}

void SessionStore::clearPsKeys() noexcept {
    for (auto& [k, v] : pskeys_) {
        cleanseString(v);
    }
    pskeys_.clear();
}

void SessionStore::setIdentity(std::uint64_t uin, std::string uid) {
    uin_ = uin;
    uid_ = std::move(uid);
}

void SessionStore::setAccountProfile(AccountProfile profile) {
    accountProfile_ = std::move(profile);
}

void SessionStore::setDeviceIdentity(DeviceIdentity device) {
    device_ = std::move(device);
}

std::expected<void, CredentialError> SessionStore::replaceCoreTickets(
    std::span<const std::uint8_t> a2,
    std::span<const std::uint8_t> d2,
    std::span<const std::uint8_t> d2Key) {
    return credentials_.replace(a2, d2, d2Key);
}

void SessionStore::setExtraTicket(std::uint16_t tag, std::span<const std::uint8_t> value) {
    switch (tag) {
        case 0x103: assignClean(stWeb_, value); break;
        case 0x106: assignClean(a1_, value); break;
        case 0x108: assignClean(ksid_, value); break;
        case 0x10c: assignClean(a1Key_, value); break;
        case 0x10d: assignClean(a2Key_, value); break;
        case 0x10e: assignClean(stKey_, value); break;
        case 0x114: assignClean(st_, value); break;
        case 0x120: assignClean(skey_, value); break;
        case 0x133: assignClean(wtSessionTicket_, value); break;
        case 0x134: assignClean(wtSessionTicketKey_, value); break;
        case 0x16a: assignClean(noPicSig_, value); break;
        case 0x16d: assignClean(superKey_, value); break;
        default: break;
    }
}

void SessionStore::setTgtgtKey(std::span<const std::uint8_t> value) {
    assignClean(tgtgtKey_, value);
}

void SessionStore::setPsKey(std::string domain, std::string key) {
    if (auto it = pskeys_.find(domain); it != pskeys_.end()) {
        cleanseString(it->second);
    }
    pskeys_[std::move(domain)] = std::move(key);
}

std::expected<void, TicketImportError>
importLogin09Session(const wtlogin::Login09ReplyView& response,
                     std::uint64_t uin,
                     SessionStore& store,
                     std::span<const std::uint8_t, 16> tgtgtKey) {
    if (response.retcode != 0) return std::unexpected(TicketImportError::LoginFailed);
    std::span<const std::uint8_t> bundle;
    bool foundBundle = false;
    bool hasDirectTickets = false;
    for (const auto& tlv : response.tlvs) {
        if (tlv.tag == 0x119) {
            if (foundBundle) return std::unexpected(TicketImportError::DuplicateTicket);
            foundBundle = true;
            bundle = tlv.value;
        } else if (tlv.tag == 0x10a || tlv.tag == 0x143 || tlv.tag == 0x305) {
            hasDirectTickets = true;
        }
    }
    if (!foundBundle) {
        return applyTlvs(response.tlvs, uin, store);
    }
    if (hasDirectTickets) return std::unexpected(TicketImportError::AmbiguousTicket);
    SensitiveVector plain{crypto::teaDecrypt(bundle, tgtgtKey)};
    if (plain.bytes.empty()) return std::unexpected(TicketImportError::MalformedBundle);
    auto parsed = codec::parseTlvList(plain.bytes);
    if (!parsed || parsed->consumed != plain.bytes.size()) {
        return std::unexpected(TicketImportError::MalformedBundle);
    }
    auto res = applyTlvs(parsed->entries, uin, store);
    if (res) {
        store.setTgtgtKey(tgtgtKey);
    }
    return res;
}

} // namespace deepsuki::qqnt::session
