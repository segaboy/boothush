#pragma once

#include "board_memory.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace boothush::board {

// Saturn VDP1, manual draw in normal 16-bit mode. Each plot reads a guest
// command list and textures from VRAM. Only the vertical boundary exposes
// the completed page to the board compositor. No host image or guest callback.
struct Vdp1 {
    static constexpr unsigned bank_bytes = 512 * 1024, width = 512, height = 256;
    static constexpr unsigned out_w = 640, out_h = 480;
    static constexpr unsigned max_commands = 4096, max_samples = 4 * 1024 * 1024;
    uint16_t edsr = 0, lopr = 0, copr = 0;
    uint16_t x = 64, y = 224, blend = 0;
    uint64_t register_writes = 0, starts = 0, commands = 0, sprites = 0;
    uint64_t pixels_written = 0, texture_reads = 0, command_reads = 0, shading_reads = 0;
    uint64_t frames = 0, visible_pixels = 0, swaps = 0;
    const char *error = nullptr;

    // Register offsets in bytes. The board bridge accepts aligned little-
    // endian halfwords. Reject reserved values before narrowing the write.
    bool write(uint32_t reg, uint32_t value, MemoryBank &vram) {
        error = nullptr;
        switch (reg) {
        case 0x00: // TVMR, normal mode only
        case 0x02: // FBCR, automatic page change
            if (value) return fail("unsupported VDP1 display mode");
            break;
        case 0x04: // PTMR
            if (value > 1) return fail("unsupported VDP1 plot trigger");
            if (value && !plot(vram)) return false;
            break;
        case 0x20: // Board tap, separate from donor MMIO
            if (value > out_w - width) return fail("VDP1 tap X out of bounds");
            x = uint16_t(value);
            break;
        case 0x22:
            if (value > out_h - height) return fail("VDP1 tap Y out of bounds");
            y = uint16_t(value);
            break;
        case 0x24:
            if (value > 1) return fail("unsupported VDP1 tap blending mode");
            blend = uint16_t(value);
            break;
        default: return fail("invalid VDP1 register write");
        }
        ++register_writes;
        return true;
    }

    bool read(uint32_t reg, uint32_t &value) const {
        switch (reg) {
        case 0x10: value = edsr; return true;
        case 0x12: value = lopr; return true;
        case 0x14: value = copr; return true;
        case 0x20: value = x; return true;
        case 0x22: value = y; return true;
        case 0x24: value = blend; return true;
        default: return false;
        }
    }

    bool publish(std::vector<uint8_t> &rgb) {
        if (!pending && !swaps) return true; // No complete page yet.
        if (rgb.size() != out_w * out_h * 3 || x > out_w - width || y > out_h - height)
            return fail("invalid VDP1 display bounds");
        if (pending) {
            front ^= 1;
            pending = false;
            ++swaps;
            lopr = copr;
            edsr >>= 1; // CEF becomes BEF at page change.
        }
        const auto &page = pages[front];
        for (unsigned row = 0; row < height; ++row) {
            auto *dst = rgb.data() + ((y + row) * out_w + x) * 3;
            for (unsigned col = 0; col < width; ++col, dst += 3) {
                const unsigned i = row * width + col;
                const unsigned color = page.pixels[i];
                if (!(color & 0x8000)) continue;
                const unsigned shift = page.under[i];
                for (unsigned k = 0; k < 3; ++k) {
                    const unsigned c = (color >> (5 * k)) & 31;
                    const unsigned v = (c << 3) | (c >> 2);
                    dst[k] = uint8_t(v + (shift ? dst[k] >> shift : 0));
                }
                ++visible_pixels;
            }
        }
        ++frames;
        return true;
    }

private:
    struct Page {
        std::vector<uint16_t> pixels;
        // Optional board-side attenuation for the RGB layer underneath.
        std::vector<uint8_t> under;
        void clear() {
            pixels.assign(width * height, 0);
            under.assign(width * height, 0);
        }
    };
    Page pages[2];
    unsigned front = 0;
    bool pending = false;

    using Command = std::array<uint16_t, 16>;
    struct Clip {
        int left = 0, top = 0, right = width - 1, bottom = height - 1;
        bool contains(int px, int py) const {
            return px >= left && px <= right && py >= top && py <= bottom;
        }
    };
    struct Draw {
        Clip system, user;
        int dx = 0, dy = 0;
        unsigned samples = 0;
    };

    bool fail(const char *message) {
        error = message;
        return false;
    }
    static uint16_t fetch(MemoryBank &bank, unsigned offset) {
        mark_bank_read(bank, offset, 2);
        return uint16_t(bank.data[offset] | (bank.data[offset + 1] << 8));
    }
    static int coord(uint16_t word) {
        return int((word & 0x7ff) ^ 0x400) - 0x400;
    }

    bool plot(MemoryBank &bank) {
        if (bank.data.size() != bank_bytes || bank.usable_bytes != bank_bytes)
            return fail("VDP1 requires 512 KiB local VRAM");
        ++starts;
        pending = false;
        edsr >>= 1;
        pages[front ^ 1].clear();
        Draw draw;
        unsigned pc = 0, ret = 0;
        for (unsigned n = 0; n < max_commands; ++n) {
            if (pc % 32 || pc > bank_bytes - 32)
                return fail("VDP1 command outside VRAM or misaligned");
            copr = uint16_t(pc >> 3);
            Command c;
            for (unsigned i = 0; i < c.size(); ++i) c[i] = fetch(bank, pc + 2 * i);
            command_reads += c.size();
            ++commands;
            const unsigned ctrl = c[0];
            if (ctrl & 0x8000) {
                edsr |= 2;
                pending = true;
                return true;
            }
            if (!(ctrl & 0x4000)) { // Skip forms execute only the branch.
                switch (ctrl & 15) {
                case 0: // normal sprite
                case 1: // scaled sprite, two-coordinate form
                    if (!sprite(bank, draw, c)) return false;
                    break;
                case 8: // user clip
                    draw.user = {coord(c[6]), coord(c[7]), coord(c[10]), coord(c[11])};
                    break;
                case 9: // system clip
                    draw.system.right = std::clamp(coord(c[10]), -1, int(width - 1));
                    draw.system.bottom = std::clamp(coord(c[11]), -1, int(height - 1));
                    break;
                case 10: // local coordinates
                    draw.dx = coord(c[6]);
                    draw.dy = coord(c[7]);
                    break;
                default: return fail("unsupported VDP1 command");
                }
            }
            switch ((ctrl >> 12) & 3) {
            case 0: pc += 32; break;
            case 1: pc = c[1] * 8u; break;
            case 2:
                if (ret) return fail("nested VDP1 call");
                ret = pc + 32;
                pc = c[1] * 8u;
                break;
            case 3:
                if (!ret) return fail("VDP1 return without call");
                pc = ret;
                ret = 0;
                break;
            }
        }
        return fail("VDP1 command limit reached");
    }

    // Gouraud entries are RGB555 offsets centered at 16. Interpolate the
    // A-B and D-C edges, then clamp the sum with the source, per channel.
    struct Gouraud {
        std::array<uint16_t, 4> table{};
        bool flat = true;
        uint16_t shade(unsigned src, int u, int v, int w, int h) const {
            unsigned color = 0x8000;
            for (int shift = 0; shift < 15; shift += 5) {
                auto channel = [&](unsigned i) { return int((table[i] >> shift) & 31); };
                int level = channel(0);
                if (!flat) {
                    const int dx = std::max(w - 1, 1), dy = std::max(h - 1, 1);
                    const int top = (dx - u) * level + u * channel(1);
                    const int bottom = (dx - u) * channel(3) + u * channel(2);
                    level = ((dy - v) * top + v * bottom) / (dx * dy);
                }
                color |= std::clamp(int((src >> shift) & 31) + level - 16, 0, 31) << shift;
            }
            return uint16_t(color);
        }
    };

    // Packed arithmetic never carries across the 5-bit channel boundaries.
    static unsigned half(unsigned c) { return (c & 0x7bde) >> 1; }
    void put(Page &page, unsigned i, unsigned src, unsigned op) {
        unsigned dst = page.pixels[i], shift = 0;
        if (op == 1 || op == 3) {
            if (dst & 0x8000) {
                shift = page.under[i];
                if (shift) shift = std::min(8u, shift + 1);
                src = op == 1 ? half(dst) :
                      half(src) + half(dst) + (src & dst & 0x421);
                src |= 0x8000;
            } else if (blend) {
                // Board extension. Keep the lower layer's contribution
                // deferred until the other chips have completed scanout.
                src = 0x8000 | (op == 1 ? 0 : half(src));
                shift = 1;
            } else if (op == 1) {
                return;
            }
        } else if (op == 2) {
            src = 0x8000 | half(src);
        }
        page.pixels[i] = uint16_t(src);
        page.under[i] = uint8_t(shift);
        ++pixels_written;
    }

    bool sprite(MemoryBank &bank, Draw &draw, const Command &c) {
        const unsigned ctrl = c[0], mode = c[2];
        if ((ctrl & 0xfc0) || (mode & 0xf000) || (mode & 0x38) != 0x28 ||
            (mode & 7) == 5 || (mode & 0x600) == 0x200)
            return fail("unsupported VDP1 sprite mode");
        const unsigned base = c[4] * 8u;
        const int sw = (c[5] >> 8) * 8, sh = c[5] & 255;
        if (!sw || sw > 504 || !sh || base + 2u * sw * sh > bank_bytes)
            return fail("invalid VDP1 sprite texture range");
        const int left = coord(c[6]) + draw.dx, top = coord(c[7]) + draw.dy;
        const int w = (ctrl & 1) ? coord(c[10]) + draw.dx - left + 1 : sw;
        const int h = (ctrl & 1) ? coord(c[11]) + draw.dy - top + 1 : sh;
        if (w <= 0 || h <= 0) return fail("invalid VDP1 scaled rectangle");
        Gouraud g;
        if (mode & 4) {
            const unsigned address = c[14] * 8u;
            for (unsigned i = 0; i < 4; ++i) {
                g.table[i] = fetch(bank, address + i * 2);
                g.flat &= g.table[i] == g.table[0];
            }
            shading_reads += 4;
        }
        ++sprites;
        const int x0 = std::max(left, 0), x1 = std::min(left + w - 1, draw.system.right);
        const int y0 = std::max(top, 0), y1 = std::min(top + h - 1, draw.system.bottom);
        if (x1 < x0 || y1 < y0) return true;
        // Bound both the texture fetch work and the clipped raster work.
        draw.samples += unsigned((sw + x1 - x0 + 1) * (y1 - y0 + 1));
        if (draw.samples > max_samples) return fail("VDP1 raster limit reached");
        auto &page = pages[front ^ 1];
        std::array<uint16_t, 504> row;
        int last = -1, length = 0;
        for (int py = y0; py <= y1; ++py) {
            int sy = (py - top) * sh / h;
            if (ctrl & 32) sy = sh - sy - 1;
            if (last != sy) {
                // Process end codes in texture order, even where a sprite is
                // clipped or reduced. A repeated source row reuses the cache.
                last = sy;
                int ends = 0;
                for (length = 0; length < sw; ++length) {
                    const int sx = (ctrl & 16) ? sw - length - 1 : length;
                    const auto color = fetch(bank, base + 2 * (sy * sw + sx));
                    ++texture_reads;
                    if (!(mode & 0x80) && color == 0x7fff && ++ends == 2) break;
                    row[length] = color;
                }
            }
            for (int px = x0; px <= x1; ++px) {
                const int sx = w == sw ? px - left : (px - left) * sw / w;
                if (sx >= length) break;
                auto src = row[sx];
                if (!(mode & 0x80) && src == 0x7fff) continue;
                if (!(mode & 0x40) && !src) continue;
                if ((mode & 0x100) && ((px ^ py) & 1)) continue;
                if ((mode & 0x400) && draw.user.contains(px, py) == bool(mode & 0x200)) continue;
                if (mode & 4) src = g.shade(src, px - left, py - top, w, h);
                put(page, py * width + px, src, mode & 3);
            }
        }
        return true;
    }
};

} // namespace boothush::board
