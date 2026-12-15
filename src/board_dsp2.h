#pragma once

#include <array>
#include <cstdint>

namespace boothush::board {

// SNES cartridge DSP-2. Original synchronous command model, separate from S-DSP.
// Register map and command IDs: Martin Korth, Fullsnes (DSP Mapping, DSP2 Commands)
// https://problemkaputt.de/fullsnes.htm
// Byte counts and startup: Overload, Snes9x DSP Team, DSP2 interface tables
// https://www.crazysmart.net.au/dsp/dsp2.html
// Plane order: https://snes.nesdev.org/wiki/Tiles
// No NEC firmware, instruction timing, DMA or undocumented arithmetic quirks.
class Dsp2 {
public:
    uint64_t data_reads = 0, status_reads = 0, data_writes = 0;
    uint64_t commands = 0, rejected = 0;

    void reset() { *this = Dsp2{}; }

    // Board offsets 0 and 1 stand for the DR and SR selects. Only RQM is
    // modeled. The next transfer is ready immediately, including during a packet.
    uint8_t read(uint16_t offset) {
        if (offset == 1) {
            ++status_reads;
            return 0x80;
        }
        if (offset == 0) {
            ++data_reads;
            if (cursor_ < ready_) return result_[cursor_++];
        }
        ++rejected;
        return 0xff; // Board policy for unexpected reads, not a chip signature.
    }

    void write(uint16_t offset, uint8_t value) {
        if (offset != 0) {
            ++rejected;
            return;
        }
        ++data_writes;
        if (cursor_ != ready_) {
            ++rejected; // Never overwrite a partially drained result.
            return;
        }
        if (!needed_) {
            begin(value & 15);
            return;
        }
        packet_[used_++] = value;
        if (used_ == 1 && (op_ == 5 || op_ == 6)) {
            if (!value) {
                ++rejected;
                needed_ = 0;
                return;
            }
            needed_ += value * (op_ == 5 ? 2u : 1u);
        }
        if (used_ == needed_) {
            finish();
            needed_ = 0;
            ++commands;
        }
    }

private:
    // Largest input is a byte count followed by two 255-byte scanlines.
    std::array<uint8_t, 1 + 2 * 255> packet_{};
    std::array<uint8_t, 255> result_{};
    unsigned used_ = 0, needed_ = 0, cursor_ = 0, ready_ = 0;
    bool started_ = false;
    uint8_t op_ = 0, key_ = 0;

    void begin(uint8_t op) {
        if (op == 15) {
            started_ = true;
            ++commands;
            return;
        }
        if (!started_) {
            ++rejected;
            return;
        }
        op_ = op;
        used_ = cursor_ = ready_ = 0;
        switch (op) {
        case 1: needed_ = 32; break;
        case 3: case 5: case 6: needed_ = 1; break;
        case 7: case 8: needed_ = 8; break;
        case 9: needed_ = 4; break;
        default: ++rejected; break; // Includes 0D: scaling rule unverified.
        }
    }

    // Packed source rows run left to right, high nibble first. Each pair
    // of planes occupies 16 bytes with pixels 0..7 in bits 7..0.
    void tile() {
        for (unsigned y = 0; y < 8; ++y) {
            for (unsigned plane = 0; plane < 4; ++plane) {
                unsigned row = 0;
                for (unsigned x = 0; x < 8; ++x) {
                    const unsigned pair = packet_[4 * y + x / 2];
                    const unsigned bit = plane + ((x & 1) ? 0 : 4);
                    row = (row << 1) | ((pair >> bit) & 1u);
                }
                result_[16 * (plane / 2) + 2 * y + plane % 2] = static_cast<uint8_t>(row);
            }
        }
        ready_ = 32;
    }

    void bitmap() {
        const unsigned n = packet_[0];
        for (unsigned i = 0; i < n; ++i) {
            if (op_ == 6) {
                const unsigned pair = packet_[n - i];
                result_[i] = static_cast<uint8_t>((pair >> 4) | (pair << 4));
            } else {
                const unsigned bg = packet_[1 + i], fg = packet_[1 + n + i];
                const unsigned mask = ((fg >> 4) == key_ ? 0xf0u : 0u) |
                                      ((fg & 15) == key_ ? 0x0fu : 0u);
                result_[i] = static_cast<uint8_t>((bg & mask) | (fg & ~mask));
            }
        }
        ready_ = n;
    }

    void arithmetic() {
        // Little-endian 32-bit wrap on add/sub. Multiply models the nominal
        // unsigned 16x16 product only. Fullsnes flags a DSP-2 multiply bug.
        const unsigned width = op_ == 9 ? 2u : 4u;
        uint32_t a = 0, b = 0;
        for (unsigned i = 0; i < width; ++i) {
            a |= uint32_t(packet_[i]) << (8 * i);
            b |= uint32_t(packet_[width + i]) << (8 * i);
        }
        const uint32_t value = op_ == 9 ? a * b : op_ == 7 ? a + b : a - b;
        for (unsigned i = 0; i < 4; ++i) result_[i] = static_cast<uint8_t>(value >> (8 * i));
        ready_ = 4;
    }

    void finish() {
        switch (op_) {
        case 1: tile(); break;
        case 3: key_ = packet_[0] & 15; break;
        case 5: case 6: bitmap(); break;
        case 7: case 8: case 9: arithmetic(); break;
        }
    }
};

} // namespace boothush::board
