#include "deepsuki/qqnt/wtlogin/login_reply.hpp"

#include "deepsuki/qqnt/codec/wire.hpp"
#include "deepsuki/qqnt/crypto/tea.hpp"

namespace deepsuki::qqnt::wtlogin {

std::expected<std::vector<std::uint8_t>, std::string>
decryptLogin09Reply(std::span<const std::uint8_t> packet, const TransEmp31Request& attempt) {
    codec::Reader reader(packet);
    std::uint8_t head = 0;
    std::uint16_t length = 0;
    std::uint16_t version = 0;
    std::uint16_t command = 0;
    std::uint16_t sequence = 0;
    std::uint32_t uin = 0;
    std::uint8_t flag = 0;
    std::uint8_t encrypt = 0;
    std::uint8_t state = 0;
    if (!reader.u8(head) || !reader.u16(length) || !reader.u16(version) ||
        !reader.u16(command) || !reader.u16(sequence) || !reader.u32(uin) ||
        !reader.u8(flag) || !reader.u8(encrypt) || !reader.u8(state)) {
        return std::unexpected("wtlogin09: truncated response header");
    }
    if (head != 2 || length != packet.size() || version != 8001 || command != 0x810 ||
        reader.remaining() < 2 || reader.tail().back() != 3) {
        return std::unexpected("wtlogin09: invalid response envelope");
    }
    if (encrypt != 0 || (state != 0 && state != 180)) {
        return std::unexpected("wtlogin09: unsupported response encryption");
    }
    const auto cipher = reader.tail().first(reader.remaining() - 1);
    const auto& key = state == 180 ? attempt.randomKey : attempt.shareKey;
    auto plain = crypto::teaDecrypt(cipher, key);
    if (plain.empty()) return std::unexpected("wtlogin09: response decryption failed");
    return plain;
}

std::expected<Login09ReplyView, std::string>
parseLogin09Payload(std::span<const std::uint8_t> plaintext) {
    codec::Reader reader(plaintext);
    std::uint16_t command = 0;
    Login09ReplyView result;
    if (!reader.u16(command) || !reader.u8(result.retcode) || command != 9) {
        return std::unexpected("wtlogin09: malformed response payload");
    }
    if (result.retcode != 0) return result;
    auto entries = codec::parseTlvList(reader.tail());
    if (!entries) return std::unexpected("wtlogin09: malformed response TLVs");
    result.tlvs = std::move(entries->entries);
    return result;
}

std::expected<Login09Failure, std::string>
parseLogin09Failure(std::span<const std::uint8_t> plaintext) {
    codec::Reader reader(plaintext);
    std::uint16_t command = 0;
    Login09Failure out;
    if (!reader.u16(command) || !reader.u8(out.retcode) || command != 9) {
        return std::unexpected("wtlogin09: malformed response payload");
    }
    if (reader.remaining() < 2) {
        return out;
    }
    auto entries = codec::parseTlvList(reader.tail());
    if (!entries) {
        return out;
    }
    for (const auto& tlv : entries->entries) {
        if (tlv.tag != 0x146) continue;
        codec::Reader er(tlv.value);
        Login09ErrorInfo info;
        std::uint16_t titleLen = 0;
        std::uint16_t msgLen = 0;
        std::span<const std::uint8_t> titleView;
        std::span<const std::uint8_t> msgView;
        if (!er.u32(info.errorCode) || !er.u16(titleLen) || !er.raw(titleLen, titleView) ||
            !er.u16(msgLen) || !er.raw(msgLen, msgView)) {
            break;
        }
        info.title.assign(reinterpret_cast<const char*>(titleView.data()), titleView.size());
        info.message.assign(reinterpret_cast<const char*>(msgView.data()), msgView.size());
        out.errorInfo = std::move(info);
        break;
    }
    return out;
}

} // namespace deepsuki::qqnt::wtlogin
