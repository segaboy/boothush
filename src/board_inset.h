#pragma once

#include "board_memory.h"
#include "board_atari2600.h"
#include "board_vdp.h"

namespace boothush::board {

// v19 display bridge. The last 32 bytes of Genesis VRAM hold an opt-in
// routing table. Each source rectangle is opaque, unscaled and independent.
// An invalid rectangle is blanked at the mixer (the underlying frame stays).
inline void composite_insets(std::vector<uint8_t> &rgb, const GenesisVdp &vdp,
                             const Atari2600Tia &tia, MemoryBank &vram, MemoryBank &cram) {
    constexpr unsigned width = 640, height = 480;
    if (!(vdp.regs[1] & 0x40) || rgb.size() != width * height * 3 ||
        vram.data.size() < 65536 || cram.data.size() < 128 ||
        vdp.vram != vram.data.data() || vdp.cram != cram.data.data()) return;
    auto word = [&](unsigned addr) -> unsigned {
        mark_bank_read(vram, addr, 2);
        return (unsigned(vdp.vram[addr]) << 8) | vdp.vram[addr + 1];
    };
    if (word(0xffe0) != 0x494e || word(0xffe2) != 0x5301) return; // INS v1
    for (unsigned source = 0; source < 2; ++source) {
        const unsigned base = 0xffe4 + 12 * source;
        const unsigned sx = word(base), sy = word(base + 2);
        const unsigned dx = word(base + 4), dy = word(base + 6);
        const unsigned w = word(base + 8), h = word(base + 10);
        const unsigned sw = source ? Atari2600Tia::kWidth : GenesisVdp::kWidth;
        const unsigned sh = source ? Atari2600Tia::kHudLines : GenesisVdp::kHeight;
        if (!w || !h || sx + w > sw || sy + h > sh || dx + w > width || dy + h > height) continue;
        if (source && !tia.scanlines_rendered) continue;
        for (unsigned y = sy; y < sy + h; ++y) {
            auto *dst = rgb.data() + ((dy + y - sy) * width + dx) * 3;
            if (source) {
                // Use only the TIA's WSYNC-latched pixels.
                std::copy_n(tia.hud_rgb.data() + (y * sw + sx) * 3, w * 3, dst);
                continue;
            }
            // H40 Plane A as in GenesisVdp::render_rgb24, fetching just the
            // touched cells and tile bytes. No intermediate 320x224 surface.
            const unsigned plane = (vdp.regs[2] & 0x38u) << 10;
            unsigned entry = 0, bits = 0;
            for (unsigned x = sx; x < sx + w; ++x) {
                if (x == sx || !(x & 7))
                    entry = word((plane + ((y / 8) * 64 + x / 8) * 2) & 0xfffe);
                const unsigned px = (x & 7) ^ ((entry & 0x0800) ? 7 : 0);
                const unsigned py = (y & 7) ^ ((entry & 0x1000) ? 7 : 0);
                if (x == sx || !(x & 1)) {
                    const unsigned addr = (entry & 0x7ff) * 32 + py * 4 + px / 2;
                    mark_bank_read(vram, addr, 1);
                    bits = vdp.vram[addr];
                }
                const unsigned nibble = (px & 1) ? (bits & 15) : (bits >> 4);
                const auto index = static_cast<uint8_t>(nibble ? ((entry >> 13) & 3) * 16 + nibble
                                                               : vdp.regs[7] & 63);
                mark_bank_read(cram, index * 2, 2);
                const auto color = GenesisVdp::cram_to_rgb(vdp.cram, index);
                dst = std::copy(color.begin(), color.end(), dst);
            }
        }
    }
}

} // namespace boothush::board
