#pragma once
#include "board_memory.h"
#include <algorithm>
#include <array>
#include <cstdint>

namespace boothush::board {
// One direct-color background in the physical 512 KiB VDP2 bank. The
// two ARM masters use a board-specific word bridge, not Saturn MMIO.
struct Vdp2 {
    uint32_t enabled = 0, x = 0, y = 0;
    uint64_t register_writes = 0, frames = 0, pixels_read = 0, visible_pixels = 0;
    MemoryBank *vram = nullptr;

    bool read(uint32_t offset, uint32_t &value) const {
        switch (offset) {
        case 0: value = enabled; return true;
        case 2: value = x; return true;
        case 4: value = y; return true;
        default: return false;
        }
    }
    bool write(uint32_t offset, uint32_t value) {
        switch (offset) {
        case 0:
            if (value > 1) return false;
            enabled = value;
            break;
        case 2: x = value & 1023; break;
        case 4: y = value & 255; break;
        default: return false;
        }
        ++register_writes;
        return true;
    }
    // The PS1 and Saturn use red in the low five bits. Merge these two
    // inputs directly before the board's existing conversion to RGB24.
    void compose(unsigned line, bool foreground, std::array<uint16_t,640> &row) {
        if (!foreground) row.fill(0);
        const unsigned base = ((line + y) & 255) * 2048;
        const auto span = [&](unsigned start, unsigned dst, unsigned count) {
            const unsigned offset = base + 2*start;
            vram->activity.read(offset, 2*count);
            const auto *src = vram->data.data() + offset;
            unsigned shown = 0;
            for (unsigned i=0; i<count; ++i) {
                auto &pixel = row[dst+i];
                if ((src[2*i+1] & 128) && !pixel) {
                    pixel = uint16_t(src[2*i] | (src[2*i+1] << 8));
                    ++shown;
                }
            }
            visible_pixels += shown;
        };
        const unsigned first = (std::min)(640u, 1024u-x);
        span(x, 0, first);
        if (first < 640) span(0, first, 640-first);
        pixels_read += 640;
        vram->read_count += 640;
        vram->any_read = true;
        if (line == 255) ++frames;
    }
};
} // namespace boothush::board
