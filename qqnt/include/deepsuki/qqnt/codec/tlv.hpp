#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>

namespace deepsuki::qqnt::codec {

enum class TlvError { Truncated, TooManyEntries, TooLarge };

struct TlvView {
    std::uint16_t tag{0};
    std::span<const std::uint8_t> value;
};

struct TlvListView {
    // Views borrow from the input; they expire when it is changed or freed.
    std::vector<TlvView> entries;
    std::size_t consumed{0};
};

// Count-prefixed TLV list: [u16 count] followed by [u16 tag][u16 size][value].
// Duplicate tags are preserved so protocol-specific parsers can decide policy.
// Parsing is limited to 1024 entries and 1 MiB of list data.
std::expected<TlvListView, TlvError> parseTlvList(std::span<const std::uint8_t> input);
std::expected<std::vector<std::uint8_t>, TlvError> encodeTlvList(std::span<const TlvView> entries);

} // namespace deepsuki::qqnt::codec
