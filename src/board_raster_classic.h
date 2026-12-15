#pragma once
#include "board_raster_io.h"

namespace boothush::board {

// The guest selects one row. Values stay in each donor's index or color
// space. Zero means transparent only for layers with that convention.
inline bool raster_classic(unsigned slot, RasterIO &io) {
    const auto &a = io.a;
    const uint32_t base = a[0];
    if (!io.bank || a[5] || a[6] || a[7]) return false;

    switch (slot) {
    case 1: { // ANTIC mode E. Each two-bit field selects BK/PF0/PF1/PF2.
        if (a[1] || a[2] || a[3] || a[4] || !io.span(base, 2)) return false;
        for (unsigned group = 0; group < 2; ++group) {
            const auto code = io.get(base + group);
            for (unsigned i = 0; i < 4; ++i)
                io.out[4 * group + i] = (code >> (6 - 2 * i)) & 3;
        }
        return true;
    }
    case 2: { // GTIA normal playfield color selection, no player/missile overlay.
        // Four-bit lanes carry the guest's ANTIC results. The low bit of
        // each hue/luminance register is ignored in this mode.
        if ((a[1] & 0xccccccccu) || a[2] || a[3] || a[4] || !io.span(base, 4)) return false;
        std::array<uint8_t, 4> palette{};
        for (unsigned i = 0; i < 4; ++i) palette[i] = io.get(base + i) & 0xfe;
        for (unsigned x = 0; x < 8; ++x) io.out[x] = palette[(a[1] >> (4 * x)) & 3];
        return true;
    }
    case 3: { // MARIA 160A direct graphics, palette and line RAM write mask.
        // A transparent pair preserves the existing line unless Kangaroo
        // mode is on. That mode writes a background-color entry instead.
        if (a[1] > 7 || a[2] > 31 || a[3] > 1 || a[4] || !io.span(base, 2)) return false;
        const uint32_t old = a[3] ? 0 : a[2];
        for (unsigned n = 0; n < 2; ++n) {
            const auto code = io.get(base + n);
            for (unsigned i = 0; i < 4; ++i) {
                const unsigned color = (code >> (6 - 2 * i)) & 3;
                io.out[4 * n + i] = color ? (a[1] << 2) | color : old;
            }
        }
        return true;
    }
    case 8: { // STIC GRAM foreground/background card. Color fields arrive unpacked.
        if (a[1] > 7 || a[2] > 15 || a[3] > 7 || a[4] || !io.span(base, 8)) return false;
        const auto pattern = io.get(base + a[3]);
        for (unsigned x = 0; x < 8; ++x)
            io.out[x] = pattern & (0x80u >> x) ? a[1] : a[2];
        return true;
    }
    case 13: { // LSPC2 FIX. Two pixels per byte, right half stored first.
        if (a[1] > 15 || a[2] > 7 || a[3] || a[4] || !io.span(base, 32)) return false;
        for (unsigned pair = 0; pair < 4; ++pair) {
            const auto pixels = io.get(base + (pair ^ 2u) * 8 + a[2]);
            for (unsigned lane = 0; lane < 2; ++lane) {
                const unsigned color = (pixels >> (4 * lane)) & 15;
                io.out[2 * pair + lane] = color ? (a[1] << 4) | color : 0;
            }
        }
        return true;
    }
    case 15: { // K2GE color scroll-plane character, packed little-endian rows.
        if (a[1] > 15 || a[2] > 7 || a[3] > 3 || a[4] || !io.span(base, 16)) return false;
        const uint32_t row = base + 2 * ((a[3] & 2) ? 7 - a[2] : a[2]);
        const uint32_t lo = io.get(row);
        const uint32_t pixels = lo | (uint32_t(io.get(row + 1)) << 8);
        for (unsigned x = 0; x < 8; ++x) {
            const unsigned shift = 2 * ((a[3] & 1) ? x : 7 - x);
            const unsigned color = (pixels >> shift) & 3;
            io.out[x] = color ? (a[1] << 2) | color : 0;
        }
        return true;
    }
    case 16: { // 8244 sprite. Bit 0 is leftmost, unlike the STIC card.
        const bool doubled = (a[1] & 4) != 0;
        if ((a[1] & ~0x3cu) || a[2] >= (doubled ? 16u : 8u) ||
            a[3] > unsigned(doubled) || a[4] > 15 || !io.span(base, 8)) return false;
        const uint32_t color = 8 | (a[1] >> 3);
        const auto row = io.get(base + (a[2] >> doubled));
        for (unsigned x = 0; x < 8; ++x) {
            const unsigned src = (8 * a[3] + x) >> doubled;
            io.out[x] = row & (1u << src) ? color : a[4];
        }
        return true;
    }
    default: return false;
    }
}

} // namespace boothush::board
