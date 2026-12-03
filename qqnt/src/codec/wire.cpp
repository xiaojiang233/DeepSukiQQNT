#include "deepsuki/qqnt/codec/wire.hpp"

#include <cstring>

namespace deepsuki::qqnt::codec {
namespace {

void appendBe(std::vector<std::uint8_t>& buf, std::uint64_t value, int width) {
    for (int i = width - 1; i >= 0; --i) {
        buf.push_back(static_cast<std::uint8_t>((value >> (i * 8)) & 0xFF));
    }
}

} // namespace

bool Reader::u8(std::uint8_t& v) {
    if (!remaining()) {
        return false;
    }
    v = data_[pos_++];
    return true;
}

bool Reader::u16(std::uint16_t& v) {
    if (remaining() < 2) {
        return false;
    }
    auto raw = data_.subspan(pos_);
    v = loadBe16(raw.data());
    pos_ += 2;
    return true;
}

bool Reader::u32(std::uint32_t& v) {
    if (remaining() < 4) {
        return false;
    }
    auto raw = data_.subspan(pos_);
    v = loadBe32(raw.data());
    pos_ += 4;
    return true;
}

bool Reader::i32(std::int32_t& v) {
    std::uint32_t u = 0;
    if (!u32(u)) {
        return false;
    }
    v = static_cast<std::int32_t>(u);
    return true;
}

bool Reader::raw(std::size_t n, std::span<const std::uint8_t>& out) {
    if (remaining() < n) {
        return false;
    }
    out = data_.subspan(pos_, n);
    pos_ += n;
    return true;
}

bool Reader::pref32Incl(std::span<const std::uint8_t>& out) {
    const auto start = pos_;
    std::uint32_t v = 0;
    if (!u32(v) || v < 4 || remaining() < v - 4) {
        pos_ = start;
        return false;
    }
    out = data_.subspan(pos_, v - 4);
    pos_ += v - 4;
    return true;
}

bool Reader::pref32Incl(std::string& out) {
    std::span<const std::uint8_t> view;
    if (!pref32Incl(view)) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(view.data()), view.size());
    return true;
}

bool Reader::pref32Incl(std::vector<std::uint8_t>& out) {
    std::span<const std::uint8_t> view;
    if (!pref32Incl(view)) {
        return false;
    }
    out.assign(view.begin(), view.end());
    return true;
}

bool Reader::pref16Incl(std::span<const std::uint8_t>& out) {
    const auto start = pos_;
    std::uint16_t v = 0;
    if (!u16(v) || v < 2 || remaining() < v - 2) {
        pos_ = start;
        return false;
    }
    out = data_.subspan(pos_, v - 2);
    pos_ += v - 2;
    return true;
}

bool Reader::str32(std::string& out) {
    const auto start = pos_;
    std::uint32_t v = 0;
    if (!u32(v) || remaining() < v) {
        pos_ = start;
        return false;
    }
    out.assign(reinterpret_cast<const char*>(data_.data() + pos_), v);
    pos_ += v;
    return true;
}

void Writer::u8(std::uint8_t v) {
    buf_.push_back(v);
}

void Writer::u16(std::uint16_t v) {
    appendBe(buf_, v, 2);
}

void Writer::u32(std::uint32_t v) {
    appendBe(buf_, v, 4);
}

void Writer::i32(std::int32_t v) {
    appendBe(buf_, static_cast<std::uint32_t>(v), 4);
}

void Writer::i64(std::int64_t v) {
    appendBe(buf_, static_cast<std::uint64_t>(v), 8);
}

void Writer::raw(std::span<const std::uint8_t> data) {
    buf_.insert(buf_.end(), data.begin(), data.end());
}

void Writer::raw(const std::vector<std::uint8_t>& data) {
    raw(std::span<const std::uint8_t>(data.data(), data.size()));
}

void Writer::pref32Incl(std::span<const std::uint8_t> data) {
    u32(static_cast<std::uint32_t>(data.size() + 4));
    raw(data);
}

void Writer::pref16Incl(std::span<const std::uint8_t> data) {
    u16(static_cast<std::uint16_t>(data.size() + 2));
    raw(data);
}

void Writer::str32(std::string_view s) {
    u32(static_cast<std::uint32_t>(s.size()));
    buf_.insert(buf_.end(), s.begin(), s.end());
}

std::uint16_t loadBe16(const std::uint8_t* p) {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

std::uint32_t loadBe32(const std::uint8_t* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}

std::uint64_t loadBe64(const std::uint8_t* p) {
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8) | p[i];
    }
    return v;
}

} // namespace deepsuki::qqnt::codec
