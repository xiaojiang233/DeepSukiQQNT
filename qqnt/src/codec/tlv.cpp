#include "deepsuki/qqnt/codec/tlv.hpp"

#include "deepsuki/qqnt/codec/wire.hpp"

#include <limits>

namespace deepsuki::qqnt::codec {
namespace {
constexpr std::size_t kMaxEntries = 1024;
constexpr std::size_t kMaxBytes = 1024 * 1024;
}

std::expected<TlvListView, TlvError> parseTlvList(std::span<const std::uint8_t> input) {
    Reader reader(input);
    std::uint16_t count = 0;
    if (!reader.u16(count)) return std::unexpected(TlvError::Truncated);
    if (count > kMaxEntries) return std::unexpected(TlvError::TooManyEntries);
    TlvListView list;
    list.entries.reserve(count);
    for (std::uint16_t i = 0; i < count; ++i) {
        std::uint16_t tag = 0;
        std::uint16_t length = 0;
        std::span<const std::uint8_t> value;
        if (!reader.u16(tag) || !reader.u16(length)) {
            return std::unexpected(TlvError::Truncated);
        }
        if (reader.pos() > kMaxBytes || length > kMaxBytes - reader.pos()) {
            return std::unexpected(TlvError::TooLarge);
        }
        if (!reader.raw(length, value)) return std::unexpected(TlvError::Truncated);
        list.entries.push_back({tag, value});
    }
    list.consumed = reader.pos();
    return list;
}

std::expected<std::vector<std::uint8_t>, TlvError>
encodeTlvList(std::span<const TlvView> entries) {
    if (entries.size() > kMaxEntries) return std::unexpected(TlvError::TooManyEntries);
    std::size_t total = 2;
    for (const auto& entry : entries) {
        if (entry.value.size() > std::numeric_limits<std::uint16_t>::max() ||
            entry.value.size() + 4 > kMaxBytes - total) {
            return std::unexpected(TlvError::TooLarge);
        }
        total += entry.value.size() + 4;
    }
    Writer writer;
    writer.u16(static_cast<std::uint16_t>(entries.size()));
    for (const auto& entry : entries) {
        writer.u16(entry.tag);
        writer.u16(static_cast<std::uint16_t>(entry.value.size()));
        writer.raw(entry.value);
    }
    return writer.take();
}

} // namespace deepsuki::qqnt::codec
