#pragma once

#include "board_raster_io.h"
#include <array>
#include <cstdint>

namespace boothush::board {
namespace raster_blit_detail {

// Device memory is byte addressed. The board's ARM adapter has already
// decoded the argument registers, but pixel streams retain their own order.
inline uint32_t be16(RasterIO &io, uint32_t off) {
    const uint32_t hi = io.get(off);
    return (hi << 8) | io.get(off + 1);
}

inline void store16(RasterIO &io, uint32_t off, uint32_t pixel) {
    io.put(off, uint8_t(pixel >> 8));
    io.put(off + 1, uint8_t(pixel));
}

inline bool reserved(const RasterIO &io, unsigned first) {
    for (unsigned i = first; i < io.a.size(); ++i)
        if (io.a[i]) return true;
    return false;
}

// MADAM. One unpacked, uncoded RGB555 cel row into one half of an
// interleaved VRAM row pair. Source P mode selects the same opaque PIXC
// operation in both cases. The adapter exposes BGND and UNCLSB.
inline bool cel(RasterIO &io) {
    const auto [src, dst, flags, lsb, a4, a5, a6, a7] = io.a;
    if ((src & 1) || (dst & 3) || flags > 3 || lsb > 3 || (a4 | a5 | a6 | a7) ||
        !io.span(src, 16) || !io.span(dst, 32)) return false;
    const uint32_t row = (flags & 1) * 2;
    const bool bgnd = (flags & 2) != 0;
    for (unsigned x = 0; x < 8; ++x) {
        uint32_t p = be16(io, src + 2 * x) & 0x7fff;
        if (lsb == 1) p &= ~1u;
        if (lsb >= 2) p = (p & ~1u) | ((p >> (lsb + 2)) & 1);
        io.out[x] = p;
    }
    for (unsigned x = 0; x < 8; ++x) {
        const uint32_t address = dst + 4 * x + row;
        if (bgnd || io.out[x]) store16(io, address, io.out[x]);
        else io.out[x] = be16(io, address);
    }
    return true;
}

// TOM blitter. The four LFU minterms are bits 21..24 of B_CMD, passed
// right-justified by the bridge. Use a full two-phrase source snapshot.
inline bool jag_lfu(RasterIO &io) {
    const uint32_t src = io.a[0], dst = io.a[1], lfu = io.a[2];
    if (((src | dst) & 7) || lfu > 15 || reserved(io, 3) ||
        !io.span(src, 16) || !io.span(dst, 16)) return false;
    for (unsigned i = 0; i < 8; ++i) {
        const uint32_t s = be16(io, src + 2 * i);
        const uint32_t d = be16(io, dst + 2 * i);
        io.out[i] = 0xffffu & (((lfu & 1) ? ~s & ~d : 0u) |
                               ((lfu & 2) ? ~s &  d : 0u) |
                               ((lfu & 4) ?  s & ~d : 0u) |
                               ((lfu & 8) ?  s &  d : 0u));
    }
    for (unsigned i = 0; i < 8; ++i) store16(io, dst + 2 * i, io.out[i]);
    return true;
}

inline uint32_t nibble(RasterIO &io, uint32_t base, unsigned x) {
    const uint32_t pair = io.get(base + (x >> 1));
    return (pair >> ((x & 1) ? 0 : 4)) & 15;
}

// Suzy. Fully literal, four bits per source pixel, optional pen table.
// Normal, background and XOR sprite pixel paths. Preserve the other
// half-byte on a transparent pen or odd destination pixel.
inline bool suzy(RasterIO &io) {
    const uint32_t src = io.a[0], dst = io.a[1], flags = io.a[2], palette = io.a[3];
    const unsigned odd = (flags >> 3) & 1;
    const bool bg = (flags & 2) != 0, xor_mode = (flags & 4) != 0;
    if ((bg && xor_mode) || flags > 15 || reserved(io, 4) ||
        !io.span(src, 4) || !io.span(dst, 4 + odd) ||
        (palette && !io.span(palette, 8))) return false;
    for (unsigned i = 0; i < 8; ++i) {
        const unsigned code = nibble(io, src, (flags & 1) ? 7 - i : i);
        io.out[i] = palette ? nibble(io, palette, code) : code;
    }
    for (unsigned i = 0; i < 8; ++i) {
        const uint32_t address = dst + ((i + odd) >> 1);
        const unsigned shift = ((i + odd) & 1) ? 0 : 4;
        const uint32_t pair = io.get(address), old = (pair >> shift) & 15;
        if (!bg && !io.out[i]) {
            io.out[i] = old;
            continue;
        }
        if (xor_mode) io.out[i] ^= old;
        io.put(address, uint8_t((pair & ~(15u << shift)) | (io.out[i] << shift)));
    }
    return true;
}

// RDP fill cycle. A 32-bit fill register repeats once per word, so the
// two halves can differ in RGBA5551 mode. No coverage/hidden RDRAM bits.
inline bool rdp_fill(RasterIO &io) {
    const uint32_t dst = io.a[0], fill = io.a[1], wide = io.a[2];
    if ((dst & 7) || wide > 1 || reserved(io, 3) ||
        !io.span(dst, wide ? 32 : 16)) return false;
    for (unsigned i = 0; i < 8; ++i) {
        if (wide) {
            io.out[i] = fill;
            store16(io, dst + 4 * i, fill >> 16);
            store16(io, dst + 4 * i + 2, fill);
        } else {
            io.out[i] = (fill >> ((i & 1) ? 0 : 16)) & 0xffff;
            store16(io, dst + 2 * i, io.out[i]);
        }
    }
    return true;
}

// VI point samples from the same bank as RDP. The host receives RGB24,
// without alpha, anti-aliasing, divot, gamma or dithering stages.
inline bool vi_scan(RasterIO &io) {
    const uint32_t src = io.a[0], wide = io.a[1];
    const uint32_t step = io.a[2] ? io.a[2] : 1024u, start = io.a[3];
    if ((src & 7) || wide > 1 || step > 4095 || start > 4095 || reserved(io, 4))
        return false;
    const uint32_t size = wide ? 4 : 2;
    if (!io.span(src, (1 + ((start + 7 * step) >> 10)) * size)) return false;
    for (unsigned i = 0; i < 8; ++i) {
        const uint32_t address = src + ((start + i * step) >> 10) * size;
        const uint32_t p = be16(io, address);
        if (wide) io.out[i] = (p << 8) | (be16(io, address + 2) >> 8);
        else {
            const auto expand = [](uint32_t c) { return (c << 3) | (c >> 2); };
            io.out[i] = (expand(p >> 11) << 16) | (expand((p >> 6) & 31) << 8)
                      | expand((p >> 1) & 31);
        }
    }
    return true;
}

// Mega-CD ASIC. One preselected 16x16 stamp in 2 Mbit word RAM, stored
// in four 8x8 cells in column order. Trace coordinates wrap within it.
inline bool stamp(RasterIO &io) {
    const auto [src, dst, x0, y0, dx, dy, a6, a7] = io.a;
    if (!src || (src & 127) || (dst & 1) || (a6 | a7) ||
        (x0 | y0 | dx | dy) > 0xffffu ||
        !io.span(src, 128) || !io.span(dst, 4)) return false;
    // A 13.3 start becomes an 11-fractional-bit accumulator. In the
    // repeating 16-pixel domain unsigned add also handles negative steps.
    uint32_t u = x0 << 8, v = y0 << 8;
    for (unsigned i = 0; i < 8; ++i, u += dx, v += dy) {
        const uint32_t x = (u >> 11) & 15, y = (v >> 11) & 15;
        const uint32_t tile = 2 * (x >> 3) + (y >> 3);
        io.out[i] = nibble(io, src + 32 * tile + (y & 7) * 4, x & 7);
    }
    for (unsigned i = 0; i < 4; ++i)
        io.put(dst + i, uint8_t((io.out[2 * i] << 4) | io.out[2 * i + 1]));
    return true;
}

} // namespace raster_blit_detail

inline bool raster_blit(unsigned slot, RasterIO &io) {
    if (!io.bank || (slot != 12 && io.bank->read_only)) return false;
    switch (slot) {
    case 0:  return raster_blit_detail::cel(io);
    case 9:  return raster_blit_detail::jag_lfu(io);
    case 10: return raster_blit_detail::suzy(io);
    case 11: return raster_blit_detail::rdp_fill(io);
    case 12: return raster_blit_detail::vi_scan(io);
    case 20: return raster_blit_detail::stamp(io);
    default: return false;
    }
}
} // namespace boothush::board
