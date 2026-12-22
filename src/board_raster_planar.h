#pragma once
#include "board_raster_io.h"
#include <array>
#include <cstdint>

namespace boothush::board {

// The bridge passes an already selected tile's byte address and display row.
// Each successful command fetches one row, in the donor's plane order.
inline bool raster_planar(unsigned slot, RasterIO &io) {
    const auto &a = io.a;
    const uint32_t base = a[0], y = a[1], attr = a[2];
    if (!io.bank || y > 7 || a[5] || a[6] || a[7]) return false;

    // TMS9928A Graphics II. Color zero on either side selects the backdrop.
    if (slot == 4) {
        if (attr > 1 || (!attr && a[3]) || a[4] > 15 ||
            !io.span(base, attr ? 8 : 16) || (attr && !io.span(a[3], 8))) return false;
        const auto pattern = io.get(base + y);
        const auto colors = io.get((attr ? a[3] : base + 8) + y);
        for (unsigned x = 0; x < 8; ++x) {
            const uint32_t color = pattern & (0x80u >> x) ? colors >> 4 : colors & 15;
            io.out[x] = color ? color : a[4];
        }
        return true;
    }

    // 2C02 background. Each attribute byte selects four 16x16 quadrants.
    // Pixel zero always uses the universal background palette entry.
    if (slot == 14) {
        if (attr > 255 || a[3] > 3 || a[4] || !io.span(base, 16)) return false;
        const uint32_t palette = ((attr >> (2 * a[3])) & 3) << 2;
        const uint32_t lo = io.get(base + y), hi = io.get(base + 8 + y);
        for (unsigned x = 0; x < 8; ++x) {
            const auto pixel = ((lo >> (7 - x)) & 1) | (((hi >> (7 - x)) & 1) << 1);
            io.out[x] = pixel ? palette | pixel : 0;
        }
        return true;
    }

    // DMG and CGB background patterns have both bytes of a row adjacent.
    if (slot == 5 || slot == 7) {
        const bool cgb = slot == 7;
        if (a[3] || a[4] || base > 0x2000 - 16) return false;
        if (cgb ? (attr & ~0x6fu) != 0 : (attr && (attr < 0x100 || attr > 0x1ff))) return false;
        const uint32_t tile = base + (cgb && (attr & 8) ? 0x2000u : 0u);
        if (!io.span(tile, 16)) return false;
        const auto row = tile + 2 * (cgb && (attr & 0x40) ? 7 - y : y);
        const uint32_t lo = io.get(row), hi = io.get(row + 1);
        const uint32_t bgp = attr ? attr & 255 : 0xe4;
        for (unsigned x = 0; x < 8; ++x) {
            const unsigned bit = cgb && (attr & 0x20) ? x : 7 - x;
            const unsigned pixel = ((lo >> bit) & 1) | (((hi >> bit) & 1) << 1);
            io.out[x] = cgb ? (attr & 7) * 4 + pixel : (bgp >> (2 * pixel)) & 3;
        }
        return true;
    }

    // Sega Mode 4 and Sphinx 4bpp both accept row-interleaved bitplanes.
    // The Sphinx has a second format with the left pixel in the high nibble.
    const bool sphinx = slot == 24;
    if (!sphinx && slot != 6 && slot != 21) return false;
    if (!io.span(base, 32)) return false;
    const bool gear = slot == 6;
    if (sphinx) {
        if ((attr & ~0xde00u) || a[3] > 1 || a[4]) return false;
    } else {
        // Optional CRAM shadow in the same bank, 32 colors in donor format.
        if ((attr & ~0xe00u) || a[4] > 1 || (!a[4] && a[3]) ||
            (a[4] && !io.span(a[3], gear ? 64 : 32))) return false;
    }
    const bool hflip = (attr & (sphinx ? 0x4000 : 0x200)) != 0;
    const bool vflip = (attr & (sphinx ? 0x8000 : 0x400)) != 0;
    const unsigned palette = sphinx ? ((attr >> 9) & 15) : ((attr >> 11) & 1);
    const uint32_t row = base + 4 * (vflip ? 7 - y : y);
    std::array<uint8_t, 4> bytes{};
    for (unsigned i = 0; i < 4; ++i) bytes[i] = io.get(row + i);
    for (unsigned x = 0; x < 8; ++x) {
        const unsigned sx = hflip ? 7 - x : x;
        unsigned pixel = 0;
        if (sphinx && a[3]) {
            pixel = (bytes[sx / 2] >> ((sx & 1) ? 0 : 4)) & 15;
        } else {
            for (unsigned i = 0; i < 4; ++i) pixel |= ((bytes[i] >> (7 - sx)) & 1u) << i;
        }
        const uint32_t index = palette * 16 + pixel;
        if (!a[4]) io.out[x] = index;
        else if (!gear) io.out[x] = io.get(a[3] + index) & 63;
        else {
            const uint32_t entry = a[3] + 2 * index;
            const uint32_t lo = io.get(entry);
            io.out[x] = lo | ((io.get(entry + 1) & 15u) << 8);
        }
    }
    return true;
}

} // namespace boothush::board
