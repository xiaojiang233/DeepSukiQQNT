#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace deepsuki::qqnt::codec {

// Minimal protobuf wire-format writer.
class ProtoWriter {
public:
    void varintField(std::uint32_t field, std::uint64_t value);
    void varintFieldIfNonZero(std::uint32_t field, std::uint64_t value);
    void signedVarintField(std::uint32_t field, std::int64_t value);
    void boolField(std::uint32_t field, bool value);
    void boolFieldIfTrue(std::uint32_t field, bool value);
    void fixed32Field(std::uint32_t field, std::uint32_t value);
    void fixed64Field(std::uint32_t field, std::uint64_t value);
    // Omits empty spans (preserving legacy optional-field behavior).
    void bytesField(std::uint32_t field, std::span<const std::uint8_t> data);
    void stringField(std::uint32_t field, std::string_view s);
    // Always emits length-delimited field, even when empty (nested messages / map entries).
    void messageField(std::uint32_t field, std::span<const std::uint8_t> data);
    void stringFieldAlways(std::uint32_t field, std::string_view s);

    template <typename Fn>
    void nestedField(std::uint32_t field, Fn&& build, bool writeIfEmpty = false) {
        ProtoWriter child;
        build(child);
        if (writeIfEmpty || !child.data().empty()) {
            messageField(field, child.data());
        }
    }

    [[nodiscard]] const std::vector<std::uint8_t>& data() const noexcept { return buf_; }
    std::vector<std::uint8_t> take() { return std::move(buf_); }

private:
    void tag(std::uint32_t field, std::uint32_t wireType);
    void varint(std::uint64_t value);

    std::vector<std::uint8_t> buf_;
};

// Minimal protobuf reader; tolerates unknown fields via skipField().
class ProtoReader {
public:
    explicit ProtoReader(std::span<const std::uint8_t> data) : data_(data) {}

    bool nextField(std::uint32_t& field, std::uint32_t& wireType);
    bool readVarint(std::uint64_t& value);
    bool readBytes(std::span<const std::uint8_t>& out);
    bool readString(std::string& out);
    bool readBytesVec(std::vector<std::uint8_t>& out);
    bool readBool(bool& out);
    bool readU32(std::uint32_t& out);
    bool readI32(std::int32_t& out);
    bool readU64(std::uint64_t& out);
    bool readI64(std::int64_t& out);
    bool readFixed32(std::uint32_t& out);
    bool readFixed64(std::uint64_t& out);
    bool skipField(std::uint32_t wireType);

    [[nodiscard]] bool done() const noexcept { return pos_ >= data_.size(); }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_{0};
};

} // namespace deepsuki::qqnt::codec
