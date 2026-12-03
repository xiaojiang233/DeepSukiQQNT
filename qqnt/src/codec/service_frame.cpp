#include "deepsuki/qqnt/codec/service_frame.hpp"

#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"

#include <array>

namespace deepsuki::qqnt::codec {
namespace {

constexpr std::size_t kMaxD2Length = 4096;

bool allDigits(std::string_view s) {
    if (s.empty()) {
        return false;
    }
    for (const char c : s) {
        if (c < '0' || c > '9') {
            return false;
        }
    }
    return true;
}

} // namespace

std::optional<ServiceFrame> parseServiceFrame(std::span<const std::uint8_t> frame) {
    if (frame.size() < 18) {
        return std::nullopt;
    }
    Reader outer(frame);
    std::uint32_t total = 0;
    if (!outer.u32(total) || total < 18 || total > frame.size()) {
        return std::nullopt;
    }
    Reader br(frame.subspan(4, total - 4));

    std::int32_t proto = 0;
    if (!br.i32(proto) || (proto != 12 && proto != 13)) {
        return std::nullopt;
    }
    std::uint8_t enc = 0;
    if (!br.u8(enc) || enc > 2) {
        return std::nullopt;
    }

    auto readUinTail = [proto, enc](Reader& r, std::string layout,
                                    std::vector<std::uint8_t> d2)
        -> std::optional<ServiceFrame> {
        std::uint8_t zero = 0;
        if (!r.u8(zero) || zero != 0) {
            return std::nullopt;
        }
        std::uint32_t uinLen = 0;
        if (!r.u32(uinLen) || uinLen < 4 || uinLen > 32) {
            return std::nullopt;
        }
        std::span<const std::uint8_t> uinView;
        if (!r.raw(uinLen - 4, uinView) || uinView.empty()) {
            return std::nullopt;
        }
        std::string uin(reinterpret_cast<const char*>(uinView.data()), uinView.size());
        if (!allDigits(uin)) {
            return std::nullopt;
        }
        ServiceFrame f;
        f.protocol = static_cast<ServiceProtocol>(proto);
        f.encrypt = static_cast<EncryptType>(enc);
        f.uin = std::move(uin);
        f.layout = std::move(layout);
        f.d2 = std::move(d2);
        const auto tail = r.tail();
        f.cipher.assign(tail.begin(), tail.end());
        return f;
    };

    if (proto == 12) {
        // request: [i32 length including prefix][d2][u8 0][uin pref][cipher]
        {
            Reader r = br;
            std::int32_t d2len = 0;
            if (r.i32(d2len) && d2len > 4 &&
                d2len <= static_cast<std::int32_t>(kMaxD2Length + 4)) {
                std::span<const std::uint8_t> d2view;
                if (r.raw(static_cast<std::size_t>(d2len - 4), d2view)) {
                    std::vector<std::uint8_t> d2(d2view.begin(), d2view.end());
                    if (auto f = readUinTail(r, "request12", std::move(d2))) {
                        return f;
                    }
                }
            }
        }
        // request without D2: fixed i32 4 dummy, then flag/uin
        {
            Reader r = br;
            std::int32_t dummy = 0;
            if (r.i32(dummy) && dummy == 4) {
                if (auto f = readUinTail(r, "request12-nod2", {})) {
                    return f;
                }
            }
        }
        // reply: [u8 0][uin pref][cipher]
        {
            Reader r = br;
            return readUinTail(r, "reply12", {});
        }
    }

    // protocol 13 reply: [u8 0][uin pref][cipher]
    {
        Reader r = br;
        if (auto f = readUinTail(r, "reply13", {})) {
            return f;
        }
    }
    // protocol 13 request: [i32 seq][u8 0][uin pref][cipher]
    {
        Reader r = br;
        std::int32_t sequence = 0;
        if (r.i32(sequence)) {
            if (auto f = readUinTail(r, "request13", {})) {
                f->sequence = sequence;
                return f;
            }
        }
    }
    return std::nullopt;
}

std::vector<std::uint8_t> buildServiceFrame(ServiceProtocol protocol, EncryptType encrypt,
                                            std::string_view uin, std::int32_t sequence,
                                            std::span<const std::uint8_t> inner) {
    static constexpr std::array<std::uint8_t, 16> kNoKey{};
    return buildServiceFrame(protocol, encrypt, uin, sequence, inner, kNoKey);
}

std::vector<std::uint8_t> buildServiceFrame(ServiceProtocol protocol, EncryptType encrypt,
                                            std::string_view uin, std::int32_t sequence,
                                            std::span<const std::uint8_t> inner,
                                            std::span<const std::uint8_t, 16> d2Key) {
    return buildServiceFrame(protocol, encrypt, uin, sequence, inner, d2Key, {});
}

std::vector<std::uint8_t> buildServiceFrame(ServiceProtocol protocol, EncryptType encrypt,
                                            std::string_view uin, std::int32_t sequence,
                                            std::span<const std::uint8_t> inner,
                                            std::span<const std::uint8_t, 16> d2Key,
                                            std::span<const std::uint8_t> d2) {
    if (d2.size() > kMaxD2Length ||
        (!d2.empty() && (protocol != ServiceProtocol::Protocol12 || encrypt != EncryptType::D2Key))) {
        return {};
    }
    std::vector<std::uint8_t> cipher;
    switch (encrypt) {
        case EncryptType::None:
            cipher.assign(inner.begin(), inner.end());
            break;
        case EncryptType::Empty:
            cipher = crypto::teaEncrypt(inner, crypto::kZeroTeaKey);
            break;
        case EncryptType::D2Key:
            cipher = crypto::teaEncrypt(inner, d2Key);
            break;
    }

    Writer body;
    body.i32(static_cast<std::int32_t>(protocol));
    body.u8(static_cast<std::uint8_t>(encrypt));
    if (protocol == ServiceProtocol::Protocol12) {
        body.pref32Incl(d2); // empty D2 is encoded as the four-byte prefix alone
        body.u8(0);
    } else {
        body.i32(sequence);
        body.u8(0);
    }
    body.i32(static_cast<std::int32_t>(uin.size() + 4));
    body.raw(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(uin.data()), uin.size()));
    body.raw(cipher);

    const auto& b = body.data();
    Writer out;
    out.u32(static_cast<std::uint32_t>(b.size() + 4));
    out.raw(b);
    return out.take();
}

std::expected<std::vector<std::uint8_t>, std::string>
decryptServicePayload(const ServiceFrame& frame, std::span<const std::uint8_t, 16> teaKey) {
    if (frame.encrypt == EncryptType::None) {
        return frame.cipher;
    }
    auto plain = crypto::teaDecrypt(frame.cipher, teaKey);
    if (plain.empty() && !frame.cipher.empty()) {
        return std::unexpected("TEA decrypt produced empty plaintext");
    }
    return plain;
}

} // namespace deepsuki::qqnt::codec
