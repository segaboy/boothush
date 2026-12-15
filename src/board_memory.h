#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace boothush::board {

struct MemoryBank {
    std::string instance_id;
    std::string role;
    bool read_only = false;
    uint64_t capacity_bytes = 0;
    uint64_t usable_bytes = 0;
    std::vector<uint8_t> data;
    uint64_t read_count = 0;
    uint64_t write_count = 0;
    uint64_t fetch_count = 0;
    uint64_t max_offset_written = 0;
    bool any_written = false;
    bool any_read = false;
    std::vector<uint8_t> live_written_bitmap; // 1 bit per 16 bytes for compact live-byte accounting
};

inline void mark_bank_read(MemoryBank &bank) {
    ++bank.read_count;
    bank.any_read = true;
}

// Ranges are already bounds-checked by the memory decoder or device.
// One physical transaction can cover multiple ranges (mirror wrap) or
// more than one byte (including a 256-byte EEPROM bulk erase).
inline void mark_bank_range(MemoryBank &bank, uint64_t offset, uint32_t length) {
    if (!length) return;
    bank.any_written = true;
    if (offset + length > bank.max_offset_written) bank.max_offset_written = offset + length;
    for (std::size_t bit = static_cast<std::size_t>(offset >> 4); bit <= ((offset + length - 1) >> 4); ++bit) {
        if (bit / 8 < bank.live_written_bitmap.size()) {
            bank.live_written_bitmap[bit / 8] |= static_cast<uint8_t>(1u << (bit & 7));
        }
    }
}

inline void mark_bank_write(MemoryBank &bank, uint64_t offset, uint32_t length) {
    ++bank.write_count;
    mark_bank_range(bank, offset, length);
}

} // namespace boothush::board
