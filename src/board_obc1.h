#pragma once

#include <cstdint>

namespace boothush::board {

// SNES cartridge OBC1, byte window $6000..$7fff. See Martin Korth's
// Fullsnes, "SNES Cart OBC1 (OBJ Controller)", https://problemkaputt.de/fullsnes.htm.
// A single board-owned 8 KiB SRAM holds both workspaces and the selector bytes.
// Readback of $7ff4 as an entire packed byte is provisional. No $7ff7 control,
// power-cycle persistence, SRAM gating or hardware prefetch timing is modeled.
class Obc1 {
    uint8_t *ram_ = nullptr;

    static constexpr uint16_t data_port = 0x1ff0;
    static constexpr uint16_t bits_port = 0x1ff4;
    static constexpr uint16_t base_port = 0x1ff5;
    static constexpr uint16_t index_port = 0x1ff6;

public:
    uint64_t reads = 0, writes = 0, indexed_writes = 0, packed_writes = 0;

    void reset(uint8_t *ram) {
        ram_ = ram;
        reads = writes = indexed_writes = packed_writes = 0;
    }

    // The runner validates the SRAM size and 13-bit window before use.
    uint16_t ram_offset(uint16_t offset) const {
        if (offset < data_port || offset > bits_port) return offset;
        const unsigned base = (ram_[base_port] & 1u) ? 0x1800u : 0x1c00u;
        const unsigned index = ram_[index_port] & 0x7fu;
        const unsigned field = offset == bits_port ? 512u + index / 4u
                                                   : 4u * index + (offset - data_port);
        return static_cast<uint16_t>(base + field);
    }

    uint8_t read(uint16_t offset) {
        ++reads;
        return ram_[ram_offset(offset)];
    }

    void write(uint16_t offset, uint8_t value) {
        ++writes;
        uint8_t &cell = ram_[ram_offset(offset)];
        if (offset == bits_port) {
            ++packed_writes;
            const unsigned shift = 2u * (ram_[index_port] & 3u);
            cell = static_cast<uint8_t>((cell & ~(3u << shift)) | ((value & 3u) << shift));
        } else {
            if (offset >= data_port && offset < bits_port) ++indexed_writes;
            cell = value;
        }
    }
};

} // namespace boothush::board
