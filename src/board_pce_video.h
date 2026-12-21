#pragma once

#include "board_memory.h"
#include "board_vdp.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace boothush::board {

// HuC6270 background and HuC6260 palette ports. One compose() samples a
// complete frame. No raster IRQ, DMA, PCE sprite engine or scanline timing.
// VRAM and all telemetry pointers belong to the caller and must stay stable.
class PceVideo {
public:
    static constexpr unsigned width = 256, height = 224;
    static constexpr unsigned out_width = 320, out_height = 240;
    std::array<uint16_t, 32> regs{};
    std::array<uint16_t, 512> palette{};
    uint64_t vdc_writes = 0, vce_writes = 0;
    // Board-side video mixer, separate from the two donor chips.
    // Bit 6 selects saturated addition. Bits 0..5 fade the composite
    // toward black (or white when bit 7 is set). Zero is unmodified.
    uint8_t mixer = 0;
    // Independent gain inputs on the paired board. Scale before addition,
    // so a bright foreground cannot clip the background during a dissolve.
    uint8_t vce_gain = 255, vdp_gain = 255;

    void set_gain(unsigned input, uint8_t level) {
        if (input == 0) vce_gain = level;
        if (input == 1) vdp_gain = level;
    }

    void reset(uint8_t *vram, MemoryBank *pce_bank = nullptr,
               MemoryBank *genesis_vram = nullptr, MemoryBank *genesis_cram = nullptr) {
        *this = PceVideo{};
        ram = vram;
        pce = pce_bank;
        md = genesis_vram;
        cram = genesis_cram;
        // Board defaults. A guest can reprogram CR and MWR.
        regs[5] = 0x80; // background enabled
        regs[9] = 0x50; // 64x64 BAT
    }

    void write_vdc(unsigned off, uint8_t data) {
        ++vdc_writes;
        switch (off & 3) {
        case 0: selected = data & 31; return;
        case 1: return;
        case 2: regs[selected] = uint16_t((regs[selected] & 0xff00) | data); return;
        default: regs[selected] = uint16_t((regs[selected] & 0xff) | (data << 8)); break;
        }
        if (selected == 1) {
            prefetch();
        } else if (selected == 2) {
            // MAWR and MARR count words. Only the lower 32K words have RAM.
            if (ram && regs[0] < 0x8000) {
                const unsigned a = regs[0] * 2;
                ram[a] = uint8_t(regs[2]);
                ram[a + 1] = data;
                if (pce) mark_bank_write(*pce, a, 2);
            }
            regs[0] += increment();
        }
    }

    uint8_t read_vdc(unsigned off) {
        switch (off & 3) {
        case 2: return uint8_t(read_latch);
        case 3: {
            const auto high = uint8_t(read_latch >> 8);
            if (selected == 2) {
                regs[1] += increment();
                prefetch();
            }
            return high;
        }
        default: return 0; // never busy, no interrupts
        }
    }

    void write_vce(unsigned off, uint8_t data) {
        ++vce_writes;
        switch (off & 7) {
        case 0: control = data; break; // dot clock is external to this compositor
        case 2: index = uint16_t((index & 0x100) | data); break;
        case 3: index = uint16_t((index & 0xff) | ((data & 1) << 8)); break;
        case 4: palette[index] = uint16_t((palette[index] & 0x100) | data); break;
        case 5:
            palette[index] = uint16_t((palette[index] & 0xff) | ((data & 1) << 8));
            index = (index + 1) & 511;
            break;
        // Unused VCE aperture bytes decoded by the paired board only.
        case 6: raster = data == 0xa1 || data == 0xa3 ? data : 0; break;
        case 7: sprite_mode = data == 0xb1 || data == 0xb2 ? data : 0; break;
        }
    }

    uint8_t read_vce(unsigned off) {
        switch (off & 7) {
        case 4: return uint8_t(palette[index]);
        case 5: {
            const auto high = uint8_t(0xfe | (palette[index] >> 8));
            index = (index + 1) & 511;
            return high;
        }
        default: return 0xff;
        }
    }

    // This board wires a Genesis 64-cell Plane A above its linked sprites,
    // with index zero on both layers exposing the pixel below. Priorities
    // between the two layers are fixed, independent of VDP priority bits.
    std::vector<uint8_t> compose(const GenesisVdp &vdp) const {
        std::vector<Pixel> frame(width * height);
        if (raster && ram && vdp.vram && vdp.cram)
            draw_raster(frame, vdp);
        else
            draw_background(frame);
        if (vdp.vram && vdp.cram) {
            draw_sprites(frame, vdp);
            draw_plane(frame, vdp);
        }
        if (const unsigned fade = mixer & 63) {
            const unsigned target = (mixer & 128) ? 255 : 0;
            for (auto &pixel : frame)
                for (auto &v : pixel) v = uint8_t((v * (63 - fade) + target * fade + 31) / 63);
        }
        // Expand only after the chips are mixed. The player expects RGB24.
        std::vector<uint8_t> rgb(out_width * out_height * 3);
        auto *dst = rgb.data();
        for (unsigned y = 0; y < out_height; ++y) {
            const auto *row = frame.data() + (y * height / out_height) * width;
            for (unsigned x = 0; x < out_width; ++x) {
                const auto &c = row[x * width / out_width];
                *dst++ = c[0];
                *dst++ = c[1];
                *dst++ = c[2];
            }
        }
        return rgb;
    }

private:
    using Pixel = std::array<uint8_t, 3>;
    uint8_t *ram = nullptr;
    MemoryBank *pce = nullptr, *md = nullptr, *cram = nullptr;
    uint8_t selected = 0, control = 0, raster = 0, sprite_mode = 0;
    uint16_t index = 0, read_latch = 0;

    uint16_t increment() const {
        constexpr uint16_t increments[] = {1, 32, 64, 128};
        return increments[(regs[5] >> 11) & 3];
    }

    uint16_t word(unsigned a) const {
        if (pce) mark_bank_read(*pce, a, 2);
        return uint16_t(ram[a] | (ram[a + 1] << 8));
    }

    void prefetch() {
        read_latch = ram && regs[1] < 0x8000 ? word(2 * regs[1]) : 0;
    }

    static Pixel vce_rgb(uint16_t color) {
        // HuC6260 color words contain 0000000 GGG RRR BBB.
        const auto channel = [](unsigned n) { return uint8_t((n & 7) * 255 / 7); };
        return {channel(color >> 3), channel(color >> 6), channel(color)};
    }

    static Pixel apply_gain(Pixel value, uint8_t gain) {
        if (gain != 255)
            for (auto &component : value)
                component = uint8_t((unsigned(component) * gain + 127) / 255);
        return value;
    }

    template<class Emit>
    void vdc_row(unsigned origin, unsigned sy, unsigned pitch, Emit emit) const {
        unsigned x = 0;
        while (x < width) {
            const unsigned sx = (origin + x) & (pitch * 8 - 1);
            const unsigned cell = word(((sy / 8) * pitch + sx / 8) * 2);
            // One BAT word plus the two bitplane words for this row.
            const unsigned a = (cell & 4095) * 32 + (sy & 7) * 2;
            const unsigned lo = a < 65536 ? word(a) : 0;
            const unsigned hi = a < 65536 ? word(a + 16) : 0;
            for (unsigned i = sx & 7; i < 8 && x < width; ++i, ++x) {
                const unsigned p = lo >> (7 - i), q = hi >> (7 - i);
                const unsigned pen = (p & 1) | ((p >> 7) & 2) | ((q & 1) << 2) | ((q >> 5) & 8);
                emit(x, cell >> 12, pen);
            }
        }
    }

    unsigned background_pitch() const {
        constexpr unsigned widths[] = {32, 64, 128, 128};
        return widths[(regs[9] >> 4) & 3];
    }

    unsigned background_y(unsigned y) const {
        return (regs[8] + y) & ((regs[9] & 0x40) ? 511u : 255u);
    }

    void draw_background(std::vector<Pixel> &frame) const {
        std::array<Pixel, 256> colors;
        for (unsigned i = 0; i < colors.size(); ++i)
            colors[i] = apply_gain(vce_rgb(palette[i]), vce_gain);
        if (!ram || !(regs[5] & 0x80)) {
            std::fill(frame.begin(), frame.end(), colors[0]);
            return;
        }
        const unsigned pitch = background_pitch();
        for (unsigned y = 0; y < height; ++y) {
            vdc_row(regs[7], background_y(y), pitch, [&](unsigned x, unsigned bank, unsigned pen) {
                frame[y * width + x] = colors[pen ? (bank * 16 + pen) : 0];
            });
        }
    }

    // An eight-pixel span in screen space covers one or two BAT cells.
    // Sample their stencils in VDC space, independent of Genesis flips.
    unsigned foreground_row(int x, int y) const {
        if (!ram || raster || !(regs[5] & 0x80)) return 0;
        const unsigned pitch = background_pitch(), sy = background_y(unsigned(y));
        const unsigned sx = regs[7] + unsigned(x);
        const auto stencil = [&](unsigned col) -> unsigned {
            const auto tile = word((sy / 8 * pitch + (col & (pitch - 1))) * 2) & 4095;
            if (tile < 256 || tile >= 1280) return 0;
            const unsigned id = 0x9400 + tile - 256;
            if (pce) mark_bank_read(*pce, id, 1);
            const unsigned row = 0x9800 + ram[id] * 8 + (sy & 7);
            if (pce) mark_bank_read(*pce, row, 1);
            return ram[row];
        };
        const unsigned shift = sx & 7;
        unsigned bits = stencil(sx / 8) << shift;
        if (shift) bits |= stencil(sx / 8 + 1) >> (8 - shift);
        return bits;
    }

    uint16_t md_word(const GenesisVdp &vdp, unsigned a) const {
        a &= 0xfffe;
        if (md) mark_bank_read(*md, a, 2);
        return uint16_t((vdp.vram[a] << 8) | vdp.vram[a + 1]);
    }

    // The optional board mixer wires two banks of the nine-bit palettes
    // together. Return five-bit channels until after the half sum.
    Pixel raster_color(const GenesisVdp &vdp, unsigned i) const {
        if (cram) mark_bank_read(*cram, 2 * i, 2);
        const unsigned g = (vdp.cram[2 * i] << 8) | vdp.cram[2 * i + 1];
        const auto channel = [&](unsigned vce_shift, unsigned md_shift) {
            const unsigned a = palette[i] >> vce_shift, b = g >> md_shift;
            return uint8_t(i < 16 ? ((a & 7) << 2) | (b & 3)
                                  : ((b & 7) << 2) | (a & 3));
        };
        return {channel(3, 1), channel(6, 5), channel(0, 9)};
    }

    static Pixel expand5(Pixel c) {
        for (auto &v : c) v = uint8_t((v << 3) | (v >> 2));
        return c;
    }

    Pixel raster_mix(Pixel a, Pixel b) const {
        if (vce_gain == vdp_gain) {
            for (unsigned i = 0; i < 3; ++i) a[i] = uint8_t((a[i] + b[i]) >> 1);
            return apply_gain(expand5(a), vce_gain);
        }
        a = apply_gain(expand5(a), vce_gain);
        b = apply_gain(expand5(b), vdp_gain);
        for (unsigned i = 0; i < 3; ++i) a[i] = uint8_t((a[i] + b[i]) >> 1);
        return a;
    }

    void plane_b_row(const GenesisVdp &vdp, unsigned origin, unsigned sy,
                     std::array<uint8_t, width> &pens) const {
        const unsigned base = unsigned(vdp.regs[4] & 7) << 13;
        unsigned x = 0;
        while (x < width) {
            const unsigned sx = (origin + x) & 255;
            const unsigned cell = md_word(vdp, base + 2 * ((sy / 8) * 32 + sx / 8));
            const unsigned row = (sy & 7) ^ (cell & 0x1000 ? 7 : 0);
            const unsigned a = (cell & 2047) * 32 + row * 4;
            if (md) mark_bank_read(*md, a, 4);
            for (unsigned i = sx & 7; i < 8 && x < width; ++i, ++x) {
                const unsigned px = (cell & 0x800) ? 7 - i : i;
                const auto b = vdp.vram[a + px / 2];
                pens[x] = (px & 1) ? b & 15 : b >> 4;
            }
        }
    }

    void draw_raster(std::vector<Pixel> &frame, const GenesisVdp &vdp) const {
        // Decode at most 30 colors and all possible pen combinations once
        // per publication. Pen zero is black on VDC and transparent on B.
        const bool dual = raster == 0xa3;
        std::array<Pixel, 32> colors{};
        for (unsigned i = 1; i < (dual ? 32u : 16u); ++i)
            if (i != 16) colors[i] = raster_color(vdp, i);
        std::array<Pixel, 256> lut{};
        for (unsigned p = 0; p < 16; ++p) {
            lut[p] = apply_gain(expand5(colors[p]), vce_gain);
            if (dual) for (unsigned q = 1; q < 16; ++q)
                lut[q * 16 + p] = raster_mix(colors[p], colors[16 + q]);
        }
        const unsigned window = word(0xf7fe);
        const unsigned first = window >> 8 ? window & 255 : 0;
        const unsigned end = window >> 8 ? std::min(height, window >> 8) : height;
        std::array<uint8_t, width> secondary{};
        for (unsigned y = first; y < end; ++y) {
            const unsigned address = 0xf800 + 2 * y;
            if (dual) {
                const unsigned b = md_word(vdp, address);
                plane_b_row(vdp, b & 255, b >> 8, secondary);
            }
            const unsigned a = word(address);
            vdc_row(a & 255, a >> 8, 32, [&](unsigned x, unsigned, unsigned p) {
                frame[y * width + x] = lut[secondary[x] * 16 + p];
            });
        }
    }

    // The paired mixer can extend a sprite's CRAM color with three VCE
    // bits per channel. The upper four slots carry both halves in VCE.
    Pixel sprite_color(const GenesisVdp &vdp, unsigned slot, unsigned color,
                       unsigned tone, bool rgb666) const {
        const unsigned entry = 16 * slot + (color & 15);
        const unsigned lo = palette[256 + entry];
        unsigned hi;
        if (slot < 4) {
            if (cram) mark_bank_read(*cram, 2 * color, 2);
            const unsigned c = (vdp.cram[2 * color] << 8) | vdp.cram[2 * color + 1];
            hi = ((c >> 9) & 7) | (((c >> 1) & 7) << 3) | (((c >> 5) & 7) << 6);
        } else {
            hi = palette[384 + entry];
        }
        const auto channel = [&](unsigned shift) {
            const int six = ((hi >> shift & 7) << 3) | (lo >> shift & 7);
            if (!rgb666) return uint8_t(six >> 1);
            constexpr int delta[] = {0, -3, -1, 2};
            const int v = std::clamp(six + delta[tone], 0, 63);
            return uint8_t((v << 2) | (v >> 4));
        };
        const Pixel rgb{channel(3), channel(6), channel(0)};
        return rgb666 ? rgb : expand5(rgb);
    }

    // A Genesis tile row is four packed bytes, high nibble on the left.
    // Tone bits follow the same source row, including whole-sprite flips.
    void tile_line(std::vector<Pixel> &frame, const GenesisVdp &vdp, int x, int y,
                   unsigned tile, unsigned line, unsigned attr, unsigned yword = 0) const {
        if (y < 0 || y >= int(height) || x <= -8 || x >= int(width)) return;
        tile &= 2047;
        const unsigned a = tile * 32 + line * 4;
        if (md) mark_bank_read(*md, a, 4);
        const bool paired = sprite_mode && (yword & 0x8000);
        const bool rgb666 = paired && sprite_mode == 0xb2 && !(yword & 0x4000);
        const unsigned hidden = paired && (yword & 0x1000) ? foreground_row(x, y) : 0;
        const unsigned slot = (yword >> 9) & 7;
        unsigned tones = 0;
        if (rgb666 && ram && tile < 1376) {
            const unsigned row = 0xa100 + 16 * tile + 2 * line;
            if (pce) mark_bank_read(*pce, row, 2);
            tones = (ram[row] << 8) | ram[row + 1];
        }
        for (int i = 0; i < 8; ++i) {
            if (x + i < 0 || x + i >= int(width)) continue;
            const unsigned px = (attr & 0x0800) ? 7 - i : i;
            const unsigned b = vdp.vram[a + px / 2];
            const unsigned pen = (px & 1) ? b & 15 : b >> 4;
            if (!pen || (hidden & (0x80u >> i))) continue;
            const auto color = uint8_t(((attr >> 13) & 3) * 16 + pen);
            auto &pixel = frame[unsigned(y) * width + unsigned(x + i)];
            Pixel c;
            if (!paired) {
                if (cram) mark_bank_read(*cram, color * 2, 2);
                c = GenesisVdp::cram_to_rgb(vdp.cram, color);
            } else {
                c = sprite_color(vdp, slot, color, (tones >> (14 - 2 * px)) & 3, rgb666);
            }
            c = apply_gain(c, vdp_gain);
            if (mixer & 64)
                for (unsigned j = 0; j < 3; ++j)
                    c[j] = uint8_t(unsigned(c[j]) + pixel[j] > 255 ? 255 : c[j] + pixel[j]);
            pixel = c;
        }
    }

    void draw_plane(std::vector<Pixel> &frame, const GenesisVdp &vdp) const {
        const unsigned base = unsigned(vdp.regs[2] & 0x38) << 10;
        // Mode 3 selects the Plane A word of each row's A/B scroll pair.
        if ((vdp.regs[11] & 3) == 3) {
            const unsigned scroll = (vdp.regs[13] & 63) << 10;
            for (unsigned y = 0; y < height; ++y) {
                const unsigned shift = md_word(vdp, scroll + 4 * y) & 511;
                for (int x = int(shift & 7) - 8; x < int(width); x += 8) {
                    const unsigned col = ((unsigned(x) - shift) & 511) >> 3;
                    const auto attr = md_word(vdp, base + ((y >> 3) * 64 + col) * 2);
                    tile_line(frame, vdp, x, y, attr, (y & 7) ^ (attr & 0x1000 ? 7 : 0), attr);
                }
            }
            return;
        }
        for (unsigned y = 0; y < height; y += 8) {
            for (unsigned x = 0; x < width; x += 8) {
                const auto attr = md_word(vdp, base + (y / 8 * 64 + x / 8) * 2);
                for (unsigned i = 0; i < 8; ++i)
                    tile_line(frame, vdp, x, y + i, attr, (attr & 0x1000) ? 7 - i : i, attr);
            }
        }
    }

    void draw_sprites(std::vector<Pixel> &frame, const GenesisVdp &vdp) const {
        struct Sprite { int x, y; unsigned cols, rows, attr, yword; };
        std::array<Sprite, 80> list;
        std::array<bool, 80> seen{};
        const unsigned base = unsigned(vdp.regs[5] & 0x7f) << 9;
        unsigned n = 0, slot = 0;
        do {
            seen[slot] = true;
            const unsigned a = base + slot * 8;
            const unsigned yword = md_word(vdp, a);
            const int y = int(yword & 511) - 128;
            const unsigned size_link = md_word(vdp, a + 2);
            const unsigned attr = md_word(vdp, a + 4);
            const int x = (md_word(vdp, a + 6) & 511) - 128;
            list[n++] = {x, y, 1 + ((size_link >> 10) & 3), 1 + ((size_link >> 8) & 3),
                         attr, yword};
            slot = size_link & 127;
        } while (slot && slot < list.size() && !seen[slot]);
        // First linked sprite wins at an opaque pixel. Resolve whole-sprite
        // flips before indexing the column-major sequence of hardware tiles.
        while (n) {
            const auto &s = list[--n];
            for (unsigned col = 0; col < s.cols; ++col) {
                const unsigned u = (s.attr & 0x800) ? s.cols - 1 - col : col;
                for (unsigned line = 0; line < 8 * s.rows; ++line) {
                    const unsigned v = (s.attr & 0x1000) ? 8 * s.rows - 1 - line : line;
                    const unsigned tile = (s.attr & 2047) + u * s.rows + v / 8;
                    tile_line(frame, vdp, s.x + int(col * 8), s.y + int(line), tile, v & 7,
                              s.attr, s.yword);
                }
            }
        }
    }
};

} // namespace boothush::board
