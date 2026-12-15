#pragma once

#include "board_memory.h"

#include <array>
#include <cstdint>
#include <vector>

namespace boothush::board {

// NTSC 32X direct-color scanout. The keyed crop and placement registers are
// board wiring, separate from the donor's bitmap and framebuffer controls.
// One publish() represents one vertical boundary, never a host repaint.
struct Vdp32x {
    static constexpr unsigned bank_bytes = 128 * 1024, table_words = 256, line_words = 320;
    static constexpr unsigned crop_w = 128, crop_h = 28, scale = 2;
    static constexpr unsigned out_w = 640, out_h = 480;
    uint16_t mode = 0, fs = 0, requested = 0, key = 0, x = 0, y = 0;
    uint64_t register_writes = 0, frames = 0, swaps = 0, line_reads = 0;
    uint64_t pixels_read = 0, visible_pixels = 0, output_pixels = 0;
    std::array<uint64_t, 2> bank_reads{};

    // The bus admits only aligned 16-bit transfers. Keep a wider argument
    // here so accidental truncation of invalid caller values cannot succeed.
    bool write(uint32_t reg, uint32_t value) {
        switch (reg) {
        case 0x00: // PRI and M1, blank or direct color
            if (value & ~0x82u) return false;
            mode = uint16_t(value);
            break;
        case 0x0a: // FS is latched at publication
            if (value > 1) return false;
            requested = uint16_t(value);
            break;
        case 0x10:
            if (value > 0x7fffu) return false;
            key = uint16_t(value);
            break;
        case 0x12:
            if (value > out_w - crop_w * scale) return false;
            x = uint16_t(value);
            break;
        case 0x14:
            if (value > out_h - crop_h * scale) return false;
            y = uint16_t(value);
            break;
        default: return false;
        }
        ++register_writes;
        return true;
    }

    bool read(uint32_t reg, uint32_t &value) const {
        switch (reg) {
        case 0x00: value = 0x8000u | mode; return true; // NTSC
        case 0x0a: value = 0x2000u | fs; return true; // PEN, no fill busy
        case 0x10: value = key; return true;
        case 0x12: value = x; return true;
        case 0x14: value = y; return true;
        default: return false;
        }
    }

    bool publish(const std::vector<uint8_t> &bank0, const std::vector<uint8_t> &bank1,
                 ByteFootprint *stats0, ByteFootprint *stats1, std::vector<uint8_t> &rgb) {
        if (requested > 1 || (mode & ~0x82u)) return false;
        if (!(mode & 2)) {
            latch();
            return true;
        }
        if (bank0.size() != bank_bytes || bank1.size() != bank_bytes ||
            rgb.size() != out_w * out_h * 3 || x > out_w - crop_w * scale ||
            y > out_h - crop_h * scale || key > 0x7fff) return false;

        const auto &bank = requested ? bank1 : bank0;
        auto *stats = requested ? stats1 : stats0;
        auto word = [&](unsigned index) -> uint16_t {
            return uint16_t(bank[index*2] | (uint16_t(bank[index*2+1]) << 8));
        };
        // Resolve all pointers before committing a swap or modifying RGB.
        // Each line must fit in DRAM even though the board only taps its crop.
        std::array<uint16_t, crop_h> lines;
        for (unsigned i = 0; i < crop_h; ++i) {
            lines[i] = word(i);
            if (lines[i] < table_words || lines[i] > bank_bytes/2 - line_words)
                return false;
        }
        latch();
        uint64_t visible = 0;
        const auto through = (mode & 0x80u) << 8;
        auto expand = [](unsigned c) { return uint8_t((c << 3) | (c >> 2)); };
        if (stats) stats->read(0, crop_h*2);
        for (unsigned i = 0; i < crop_h; ++i) {
            if (stats) stats->read(lines[i]*2, crop_w*2);
            auto *dst = rgb.data() + ((y + scale*i) * out_w + x) * 3;
            for (unsigned j = 0; j < crop_w; ++j, dst += scale*3) {
                const auto color = word(lines[i] + j);
                // The underlying RGB display is opaque. A through-bit
                // reverses PRI. The independent board key always wins.
                if ((color & 0x8000u) == through || (color & 0x7fffu) == key) continue;
                const uint8_t red = expand(color & 31);
                const uint8_t green = expand((color >> 5) & 31);
                const uint8_t blue = expand((color >> 10) & 31);
                for (unsigned dy = 0; dy < scale; ++dy) {
                    auto *p = dst + dy*out_w*3;
                    for (unsigned dx = 0; dx < scale; ++dx) {
                        *p++ = red;
                        *p++ = green;
                        *p++ = blue;
                    }
                }
                ++visible;
            }
        }
        ++frames;
        line_reads += crop_h;
        pixels_read += crop_w * crop_h;
        visible_pixels += visible;
        output_pixels += visible * scale * scale;
        bank_reads[fs] += (1+crop_w) * crop_h;
        return true;
    }

private:
    void latch() {
        if (fs != requested) ++swaps;
        fs = requested;
    }
};

} // namespace boothush::board
