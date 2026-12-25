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
        if (gpu.deep()) {
            enlarge(gpu, rgb);
            ++frames;
            return true;
        }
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
            // Select a packed RGB565 word first. Replicate the PS1/Saturn
            // green MSB into its sixth bit before expanding to RGB24.
            unsigned shown = 0;
            for (unsigned x=0; x<640; ++x) {
                const unsigned fg = layer ? row[x] : 0;
                const unsigned keyed = ((fg & 31) << 11) | ((fg & 0x3e0) << 1) |
                                       ((fg & 0x200) >> 4) | ((fg >> 10) & 31);
                const unsigned bg = src[x*2] | (src[x*2+1] << 8);
                const unsigned word = fg ? keyed : bg;
                shown += !fg;
                unsigned r = word >> 11, g = (word >> 5) & 63, b = word & 31;
                p[3*x] = uint8_t((r << 3) | (r >> 2));
                p[3*x+1] = uint8_t((g << 2) | (g >> 4));
                p[3*x+2] = uint8_t((b << 3) | (b >> 2));
            }
            p += 640*3;
            exposed += shown;
        }
        ++frames;
        pixels_read += 640*480;
        visible_pixels += exposed;
        return true;
    }

    // The board's scaler for the PS1's 24-bit pictures of 320x240. Each new
    // pixel takes 9/16 of the nearest old one, 3/16 of the next one in its row
    // and in its column, and 1/16 of the one across. Nothing lies behind such
    // a picture, so the scanout of the other chips rests.
    static void enlarge(const Ps1Gpu &gpu, std::vector<uint8_t> &rgb) {
        constexpr unsigned width = Ps1Gpu::kWidth, height = Ps1Gpu::kHeight, bytes = 3*width;
        std::vector<uint8_t> in(bytes * height);
        for (unsigned y=0; y<height; ++y) gpu.deep_row(y, in.data() + y*bytes);
        std::array<unsigned,bytes> mix;
        for (unsigned y=0; y<2*height; ++y) {
            const unsigned near = y/2, far = y & 1 ? (std::min)(near+1, height-1) : near - (near > 0);
            const auto *a = in.data() + near*bytes, *b = in.data() + far*bytes;
            for (unsigned i=0; i<bytes; ++i) mix[i] = 3u*a[i] + b[i];
            auto *out = rgb.data() + y*2*bytes;
            for (unsigned x=0; x<width; ++x) {
                for (unsigned i=3*x; i<3*x+3; ++i, ++out) {
                    out[0] = uint8_t((3*mix[i] + mix[x ? i-3 : i] + 8) >> 4);
                    out[3] = uint8_t((3*mix[i] + mix[x+1 < width ? i+3 : i] + 8) >> 4);
                }
                out += 3;
            }
        }
    }
};
} // namespace boothush::board
