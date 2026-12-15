#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace boothush::board {

// Optional, bounded telemetry. Allocate two bits per byte in banks actually
// loaded or written, at most 128 MiB for a 512 MiB board, plus word padding.
// Distinct counts survive overlap, rewrites, aliases, and zero-filled data.
struct ByteFootprint {
    struct Block { uint64_t loads = 0, stores = 0; };
    std::vector<Block> blocks;
    uint64_t capacity = 0, loaded = 0, written = 0, populated = 0;
    uint64_t read_end = 0, write_end = 0;
    uint64_t read_bytes = 0, written_bytes = 0;
    bool read_end_known = true;

    void read(uint64_t offset, uint64_t length) {
        if (length && offset < capacity && length <= capacity - offset) {
            read_end = std::max(read_end, offset + length);
            read_bytes += length;
        }
    }

    // One block in the common case, including unaligned and repeated stores.
    void mark(uint64_t offset, uint64_t length, bool load = false) {
        if (!length || offset >= capacity || length > capacity - offset) return;
        if (!load) {
            write_end = std::max(write_end, offset + length);
            written_bytes += length;
        }
        if (blocks.empty()) blocks.resize(static_cast<size_t>((capacity + 63) / 64));
        while (length) {
            auto &b = blocks[static_cast<size_t>(offset >> 6)];
            const unsigned first = offset & 63;
            const unsigned n = static_cast<unsigned>(std::min<uint64_t>(length, 64 - first));
            const uint64_t mask = (UINT64_MAX >> (64 - n)) << first;
            auto &bits = load ? b.loads : b.stores;
            if (const auto added = mask & ~bits) {
                (load ? loaded : written) += std::popcount(added);
                populated += std::popcount(added & ~(b.loads | b.stores));
                bits |= mask;
            }
            offset += n;
            length -= n;
        }
    }
};

struct MemoryBank {
    std::string instance_id;
    std::string role;
    bool read_only = false;
    uint64_t capacity_bytes = 0;
    uint64_t usable_bytes = 0;
    std::vector<uint8_t> data;
    ByteFootprint activity;
    uint64_t read_count = 0;
    uint64_t write_count = 0;
    uint64_t fetch_count = 0;
    uint64_t max_offset_written = 0;
    bool any_written = false;
    bool any_read = false;
    std::vector<uint8_t> live_written_bitmap; // 1 bit per 16 bytes for compact live-byte accounting
};

inline void mark_bank_read(MemoryBank &bank, uint64_t offset = 0, uint32_t length = 0) {
    if (bank.activity.capacity) {
        if (length) bank.activity.read(offset, length);
        else bank.activity.read_end_known = false;
    }
    ++bank.read_count;
    bank.any_read = true;
}

// Ranges are already bounds-checked by the memory decoder or device.
// One physical transaction can cover multiple ranges (mirror wrap) or
// more than one byte (including a 256-byte EEPROM bulk erase).
inline void mark_bank_range(MemoryBank &bank, uint64_t offset, uint32_t length) {
    if (!length) return;
    if (bank.activity.capacity) bank.activity.mark(offset, length);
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
