#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace deepsuki::qqnt::codec {

// Big-endian wire reader. All parse methods consume on success only.
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> data) : data_(data) {}

    [[nodiscard]] std::size_t pos() const noexcept { return pos_; }
    [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - pos_; }
    [[nodiscard]] std::span<const std::uint8_t> tail() const noexcept {
        return data_.subspan(pos_);
    }
    bool seek(std::size_t pos) noexcept {
        if (pos > data_.size()) return false;
        pos_ = pos;
        return true;
    }

    bool u8(std::uint8_t& v);
    bool u16(std::uint16_t& v);
    bool u32(std::uint32_t& v);
    bool i32(std::int32_t& v);
    bool raw(std::size_t n, std::span<const std::uint8_t>& out);

    // [u32 length][payload], where length includes the 4-byte prefix.
    bool pref32Incl(std::span<const std::uint8_t>& out);
    bool pref32Incl(std::string& out);
    bool pref32Incl(std::vector<std::uint8_t>& out);
    // [u16 length][payload], where length includes the 2-byte prefix.
    bool pref16Incl(std::span<const std::uint8_t>& out);
    // [u32 length][payload], where length excludes the prefix (command/guid).
    bool str32(std::string& out);

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_{0};
};

// Big-endian wire writer.
class Writer {
public:
    void u8(std::uint8_t v);
    void u16(std::uint16_t v);
    void u32(std::uint32_t v);
    void i32(std::int32_t v);
    void i64(std::int64_t v);
    void raw(std::span<const std::uint8_t> data);
    void raw(const std::vector<std::uint8_t>& data);
    void pref32Incl(std::span<const std::uint8_t> data);
    void pref16Incl(std::span<const std::uint8_t> data);
    void str32(std::string_view s);

    [[nodiscard]] std::size_t size() const noexcept { return buf_.size(); }
    [[nodiscard]] const std::vector<std::uint8_t>& data() const noexcept { return buf_; }
    std::vector<std::uint8_t> take() { return std::move(buf_); }

private:
    std::vector<std::uint8_t> buf_;
};

std::uint16_t loadBe16(const std::uint8_t* p);
std::uint32_t loadBe32(const std::uint8_t* p);
std::uint64_t loadBe64(const std::uint8_t* p);

} // namespace deepsuki::qqnt::codec
