#pragma once
#include "board_ps1_gpu.h"
#include "board_vdp2.h"
#include <array>
#include <cstdint>
#include <vector>

namespace boothush::board {
// Packed 16-bit PVR2 display registers, progressive RGB565 only. The separate
// synchronous key input belongs to the custom board, not stock Dreamcast silicon.
struct Pvr2Display {
    uint32_t ctrl = 0, start = 0, size = 0;
    uint64_t frames = 0, pixels_read = 0, visible_pixels = 0, register_writes = 0;
    bool write(uint32_t reg, uint32_t value) {
        switch (reg) {
        case 0x44:
            if ((value & ~0x00800005u) || ((value & 1) && !(value & 4))) return false;
            ctrl = value;
            break;
        case 0x50:
            if (value & ~0x007ffffcu) return false;
            start = value;
            break;
        case 0x5c:
            if ((value & 1023) != 319 || ((value >> 10) & 1023) != 479 ||
                (value >> 30) || !(value >> 20)) return false;
            size = value;
            break;
        default: return false;
        }
        ++register_writes;
        return true;
    }
    bool read(uint32_t reg, uint32_t &value) const {
        switch (reg) {
        case 0x44: value = ctrl; return true;
        case 0x50: value = start; return true;
        case 0x5c: value = size; return true;
        default: return false;
        }
    }
    bool present(const std::vector<uint8_t> &vram, ByteFootprint *stats, const Ps1Gpu &gpu,
                 std::vector<uint8_t> &rgb, Vdp2 *background = nullptr) {
        if (!(ctrl & 1) || !size) return false;
        const unsigned pitch = ((size & 1023u) + (size >> 20)) * 4;
        if (uint64_t(start) + 479* pitch + 1280 > vram.size()) return false;
        if (background && (!background->vram || background->vram->data.size() != 524288)) return false;
        rgb.resize(640*480*3);
        std::array<uint16_t,640> row;
        auto *p = rgb.data();
        uint64_t exposed = 0;
        for (unsigned y=0; y<480; ++y) {
            unsigned offset = start + y*pitch;
            if (stats) stats->read(offset, 1280);
            const auto *src = vram.data() + offset;
            bool layer = gpu.wide_row(y, row.data());
            if (background && background->enabled && y < 256) {
                background->compose(y, layer, row);
                layer = true;
            }
            for (unsigned x=0; x<640; ++x) {
                unsigned r, g, b;
                if (layer && row[x]) {
                    unsigned word = row[x];
                    r = word & 31;
                    g = (word >> 5) & 31;
                    b = (word >> 10) & 31;
                    g = (g << 1) | (g >> 4);
                } else {
                    unsigned word = src[x*2] | (src[x*2+1] << 8);
                    r = word >> 11; g = (word >> 5) & 63; b = word & 31;
                    ++exposed;
                }
                *p++ = uint8_t((r << 3) | (r >> 2));
                *p++ = uint8_t((g << 2) | (g >> 4));
                *p++ = uint8_t((b << 3) | (b >> 2));
            }
        }
        ++frames;
        pixels_read += 640*480;
        visible_pixels += exposed;
        return true;
    }
};
} // namespace boothush::board
