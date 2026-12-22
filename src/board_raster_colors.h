#pragma once
#include "board_raster_io.h"

namespace boothush::board {
namespace raster_color_detail {

inline uint32_t word(RasterIO &io, uint32_t off) {
    const uint32_t lo = io.get(off);
    return lo | (uint32_t(io.get(off + 1)) << 8);
}

// A pair of planes occupies sixteen bytes. Fetch just the requested row.
inline bool tile(RasterIO &io, uint32_t base, uint32_t row, unsigned bits, bool flip,
                 uint32_t palette) {
    if (!io.span(base, bits * 8)) return false;
    io.out.fill(0);
    for (unsigned b = 0; b < bits; b += 2) {
        const uint32_t planes = word(io, base + b * 8 + row * 2);
        for (unsigned x = 0; x < 8; ++x) {
            const uint32_t pair = planes >> (flip ? x : 7 - x);
            io.out[x] |= ((pair & 1) | ((pair >> 7) & 2)) << b;
        }
    }
    for (auto &index : io.out) {
        if (index) index |= palette;
    }
    return true;
}

inline bool vdc(RasterIO &io) {
    uint32_t base = io.a[0], attr = io.a[1], palette = 0;
    if (attr > 15 || (base & 1)) return false;
    if (attr & 8) {
        // BAT supplies the pattern number and the background palette.
        if (!io.span(base, 2)) return false;
        const uint32_t bat = word(io, base);
        base = (bat & 0xfff) * 32;
        palette = (bat >> 12) << 4;
    } else if (base & 31) {
        return false;
    }
    return tile(io, base, attr & 7, 4, false, palette);
}

inline bool ppu1(RasterIO &io) {
    const uint32_t base = io.a[0], attr = io.a[1];
    const unsigned bits = io.a[2] ? io.a[2] : 4;
    if (attr > 31 || (bits != 2 && bits != 4 && bits != 8) || base % (bits * 8))
        return false;
    const unsigned row = (attr & 7) ^ ((attr & 16) ? 7 : 0);
    return tile(io, base, row, bits, (attr & 8) != 0, 0);
}

// Five-bit components, with half addition preceding saturation.
inline uint32_t fixed_math(uint32_t color, uint32_t fixed, unsigned mode) {
    if (!(mode & 1)) return color;
    uint32_t result = 0;
    for (unsigned shift = 0; shift < 15; shift += 5) {
        const unsigned x = (color >> shift) & 31, y = (fixed >> shift) & 31;
        unsigned sum = (mode & 4) ? (x >= y ? x - y : 0) : x + y;
        if (mode & 2) sum >>= 1;
        result |= (sum > 31 ? 31 : sum) << shift;
    }
    return result;
}

inline bool palette_row(RasterIO &io, bool snes) {
    const uint32_t packed = io.a[0], base = io.a[1], group = io.a[2];
    const uint32_t fixed = io.a[3], mode = io.a[4];
    if (group >= (snes ? 8u : 16u) || (base & 1) || !io.span(base, 32 * (group + 1)))
        return false;
    if (snes && (fixed > 0x7fff || mode > 7 || (mode && !(mode & 1)))) return false;
    for (unsigned x = 0; x < 8; ++x) {
        const unsigned index = (packed >> (4 * x)) & 15;
        // A transparent background pixel exposes the common backdrop.
        const uint32_t addr = index ? base + 32 * group + 2 * index : base;
        const uint32_t entry = word(io, addr);
        io.out[x] = snes ? fixed_math(entry & 0x7fff, fixed, mode) : entry & 0x1ff;
    }
    return true;
}

inline bool scu_dma(RasterIO &io) {
    const uint32_t src = io.a[0], dst = io.a[1], add = io.a[2];
    if ((src & 3) || (dst & 1) || add > 7 || !io.span(src, 32) ||
        !io.second || io.second == io.bank || io.second->read_only) return false;
    // One direct transfer from high work RAM to the VDP1 B-bus port.
    // Each longword splits into two 16-bit writes, each advances DxWA.
    const uint32_t step = add ? 1u << add : 2;
    if (uint64_t(dst) + 15 * step + 2 > io.second->data.size()) return false;
    for (unsigned i = 0; i < 8; ++i) {
        uint32_t value = 0;
        for (unsigned half = 0; half < 2; ++half) {
            const uint32_t from = src + 4 * i + 2 * half;
            const uint32_t to = dst + (2 * i + half) * step;
            const uint8_t hi = io.get(from), lo = io.get(from + 1);
            value = (value << 16) | (uint32_t(hi) << 8) | lo;
            io.second->data[to] = hi;
            io.second->data[to + 1] = lo;
            mark_bank_write(*io.second, to, 2);
        }
        io.out[i] = value;
    }
    return true;
}

} // namespace raster_color_detail

inline bool raster_colors(unsigned slot, RasterIO &io) {
    if (io.a[5] || io.a[6] || io.a[7] || (slot != 23 && (io.a[3] || io.a[4])) ||
        (slot == 18 && io.a[2])) return false;
    switch (slot) {
    case 17: return raster_color_detail::palette_row(io, false);
    case 18: return raster_color_detail::vdc(io);
    case 19: return raster_color_detail::scu_dma(io);
    case 22: return raster_color_detail::ppu1(io);
    case 23: return raster_color_detail::palette_row(io, true);
    default: return false;
    }
}
} // namespace boothush::board
