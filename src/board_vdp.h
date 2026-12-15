#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace boothush::board {

// Sega 315-5313 Genesis VDP backed directly by board's genesis.vram_64k and genesis.cram_128b banks.
class GenesisVdp {
public:
    static constexpr uint32_t kWidth = 320;
    static constexpr uint32_t kHeight = 224;

    uint8_t *vram = nullptr; // 65536 bytes (board bank genesis.vram_64k)
    uint8_t *cram = nullptr; // 128 bytes (board bank genesis.cram_128b)
    std::array<uint8_t, 24> regs{};
    uint8_t cmd_code = 0; // 1=VRAM write, 3=CRAM write, 5=VSRAM write
    uint16_t cmd_addr = 0;
    bool cmd_pending = false;
    uint16_t cmd_first = 0;
    uint64_t ctrl_writes = 0;
    uint64_t data_writes = 0;

    void reset(uint8_t *vram_ptr, uint8_t *cram_ptr) {
        vram = vram_ptr;
        cram = cram_ptr;
        regs.fill(0);
        regs[2] = 0x30; // Default Plane A base = 0xC000
        regs[15] = 2;   // Default auto-increment = 2 bytes
        cmd_code = 0;
        cmd_addr = 0;
        cmd_pending = false;
        cmd_first = 0;
        ctrl_writes = 0;
        data_writes = 0;
    }

    void write_ctrl16(uint16_t val) {
        ++ctrl_writes;
        if (!cmd_pending && (val & 0xC000) == 0x8000) {
            uint8_t reg = static_cast<uint8_t>((val >> 8) & 0x1F);
            if (reg < regs.size()) regs[reg] = static_cast<uint8_t>(val & 0xFF);
            return;
        }
        if (!cmd_pending) {
            cmd_first = val;
            cmd_pending = true;
        } else {
            uint32_t full = (static_cast<uint32_t>(cmd_first) << 16) | val;
            cmd_code = static_cast<uint8_t>(((full >> 30) & 0x03) | (((full >> 4) & 0x0F) << 2));
            cmd_addr = static_cast<uint16_t>(((full >> 16) & 0x3FFF) | ((full & 0x03) << 14));
            cmd_pending = false;
        }
    }

    void write_data16(uint16_t val) {
        ++data_writes;
        cmd_pending = false;
        uint8_t inc = regs[15]; // Zero intentionally repeats the same word.
        if ((cmd_code & 0x0F) == 0x01 && vram) { // VRAM write
            vram[cmd_addr] = static_cast<uint8_t>(val >> 8);
            vram[cmd_addr ^ 1] = static_cast<uint8_t>(val & 0xFF);
        } else if ((cmd_code & 0x0F) == 0x03 && cram) { // CRAM write
            uint16_t a = static_cast<uint16_t>(cmd_addr & 0x7E);
            cram[a] = static_cast<uint8_t>(val >> 8);
            cram[static_cast<uint16_t>(a + 1)] = static_cast<uint8_t>(val & 0xFF);
        }
        cmd_addr = static_cast<uint16_t>(cmd_addr + inc);
    }

    uint16_t read_ctrl16() {
        cmd_pending = false;
        return 0x3400; // Static status, no FIFO or scanline timing.
    }
    uint16_t read_data16() {
        cmd_pending = false;
        // Logical word readback. Prefetch and open-bus bits are not modeled.
        uint16_t value = 0;
        if ((cmd_code & 0x0F) == 0x00 && vram) {
            uint16_t a = cmd_addr & 0xFFFE;
            value = static_cast<uint16_t>((vram[a] << 8) | vram[a + 1]);
        } else if ((cmd_code & 0x0F) == 0x08 && cram) {
            uint16_t a = cmd_addr & 0x7E;
            value = static_cast<uint16_t>(((cram[a] << 8) | cram[a + 1]) & 0x0EEE);
        }
        cmd_addr = static_cast<uint16_t>(cmd_addr + regs[15]);
        return value;
    }

    static std::array<uint8_t, 3> cram_to_rgb(const uint8_t *cram_ptr, uint8_t idx) {
        if (!cram_ptr) return {0, 0, 0};
        uint16_t off = static_cast<uint16_t>((idx & 0x3F) * 2);
        uint16_t raw = static_cast<uint16_t>((static_cast<uint16_t>(cram_ptr[off]) << 8) | cram_ptr[off + 1]);
        // Genesis CRAM format: 0000 BBB0 GGG0 RRR0
        uint8_t r3 = static_cast<uint8_t>((raw >> 1) & 7);
        uint8_t g3 = static_cast<uint8_t>((raw >> 5) & 7);
        uint8_t b3 = static_cast<uint8_t>((raw >> 9) & 7);
        return {static_cast<uint8_t>(r3 * 36), static_cast<uint8_t>(g3 * 36), static_cast<uint8_t>(b3 * 36)};
    }

    // Render 320x224 RGB24 image from Plane A nametable (40x28 cells) + 8x8 4bpp VRAM tiles + CRAM.
    std::vector<uint8_t> render_rgb24() const {
        std::vector<uint8_t> rgb(static_cast<size_t>(kWidth) * kHeight * 3, 0);
        if (!vram || !cram) return rgb;
        uint16_t plane_a_base = static_cast<uint16_t>(regs[2] & 0x38) << 10;
        uint8_t bg_idx = regs[7] & 0x3F;
        auto bg_col = cram_to_rgb(cram, bg_idx);
        for (uint32_t y = 0; y < kHeight; ++y) {
            uint32_t ty = y / 8;
            uint32_t py = y & 7;
            for (uint32_t x = 0; x < kWidth; ++x) {
                uint32_t tx = x / 8;
                uint32_t px = x & 7;
                // 64-cell wide Plane A stride (Genesis default H40 nametable width 64)
                uint16_t cell_off = static_cast<uint16_t>((plane_a_base + (ty * 64 + tx) * 2) & 0xFFFE);
                uint16_t entry = static_cast<uint16_t>((static_cast<uint16_t>(vram[cell_off]) << 8) | vram[cell_off + 1]);
                uint16_t tile = entry & 0x07FF;
                uint8_t pal = static_cast<uint8_t>((entry >> 13) & 3);
                bool hflip = (entry & 0x0800) != 0;
                bool vflip = (entry & 0x1000) != 0;
                uint32_t sx = hflip ? (7 - px) : px;
                uint32_t sy = vflip ? (7 - py) : py;
                uint16_t tile_byte = static_cast<uint16_t>((tile * 32 + sy * 4 + (sx >> 1)) & 0xFFFF);
                uint8_t b = vram[tile_byte];
                uint8_t cidx = (sx & 1) ? (b & 0x0F) : (b >> 4);
                auto col = (cidx == 0) ? bg_col : cram_to_rgb(cram, static_cast<uint8_t>(pal * 16 + cidx));
                size_t out_off = (static_cast<size_t>(y) * kWidth + x) * 3;
                rgb[out_off + 0] = col[0];
                rgb[out_off + 1] = col[1];
                rgb[out_off + 2] = col[2];
            }
        }
        return rgb;
    }
};

// Board Display Compositor: combines Genesis 315-5313 320x224 view + timed Atari 2600 TIA 16-line HUD -> 320x240 RGB24.
struct BoardCompositor {
    static constexpr uint32_t kWidth = 320;
    static constexpr uint32_t kHeight = 240;

    static std::vector<uint8_t> composite(const std::vector<uint8_t> &vdp_rgb,
                                          const std::array<uint8_t, 160 * 16 * 3> &tia_hud_rgb) {
        std::vector<uint8_t> out(static_cast<size_t>(kWidth) * kHeight * 3, 0);
        if (vdp_rgb.size() == static_cast<size_t>(320) * 224 * 3) {
            std::copy(vdp_rgb.begin(), vdp_rgb.end(), out.begin());
        }
        // Rows 224..239: real Atari 2600 TIA timed scanlines (160px horizontally doubled to 320px).
        for (uint32_t y = 0; y < 16; ++y) {
            for (uint32_t x = 0; x < 160; ++x) {
                size_t src = (static_cast<size_t>(y) * 160 + x) * 3;
                size_t dst0 = (static_cast<size_t>(224 + y) * 320 + x * 2) * 3;
                size_t dst1 = dst0 + 3;
                for (int c = 0; c < 3; ++c) {
                    out[dst0 + c] = tia_hud_rgb[src + c];
                    out[dst1 + c] = tia_hud_rgb[src + c];
                }
            }
        }
        return out;
    }
};

} // namespace boothush::board
