#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace boothush::board {

// Atari 2600 MOS 6532 RIOT (I/O ports & interval timer; RAM lives in board memory bank).
class Atari2600Riot {
public:
    uint8_t swcha_input = 0xFF; // Active-low joystick pins (bit 4=Up, 5=Down, 6=Left, 7=Right for P0)
    uint8_t swcha_out = 0x00;
    uint8_t swacnt = 0x00;
    uint8_t swchb_input = 0x3F;
    uint8_t swchb_out = 0x00;
    uint8_t swbcnt = 0x00;
    uint8_t intim = 0xFF;
    uint8_t instat = 0x00;
    uint32_t timer_div = 1024;
    uint32_t timer_sub = 0;
    uint64_t io_reads = 0;
    uint64_t io_writes = 0;

    void reset() {
        swcha_input = 0xFF;
        swcha_out = 0;
        swacnt = 0;
        swchb_input = 0x3F;
        swchb_out = 0;
        swbcnt = 0;
        intim = 0xFF;
        instat = 0;
        timer_div = 1024;
        timer_sub = 0;
        io_reads = 0;
        io_writes = 0;
    }

    void tick(unsigned cpu_cycles) {
        timer_sub += cpu_cycles;
        while (timer_sub >= timer_div) {
            timer_sub -= timer_div;
            if (intim == 0) {
                intim = 0xFF;
                instat |= 0x80; // Timer expired. Bit 6 is a separate PA7 edge flag.
                timer_div = 1;
            } else {
                --intim;
            }
        }
    }

    uint8_t read(uint16_t offset) {
        ++io_reads;
        switch (offset & 0x07) {
        case 0: return static_cast<uint8_t>((swcha_out & swacnt) | (swcha_input & ~swacnt));
        case 1: return swacnt;
        case 2: return static_cast<uint8_t>((swchb_out & swbcnt) | (swchb_input & ~swbcnt));
        case 3: return swbcnt;
        case 4:
        case 6:
            instat &= 0x7F;
            return intim;
        case 5:
        case 7: {
            uint8_t v = instat;
            instat &= 0xBF;
            return v;
        }
        default: return 0xFF;
        }
    }

    void write(uint16_t offset, uint8_t val) {
        ++io_writes;
        if ((offset & 0x14) == 0x14) {
            intim = val;
            instat &= 0x7F;
            timer_sub = 0;
            switch (offset & 3) {
            case 0: timer_div = 1; break;
            case 1: timer_div = 8; break;
            case 2: timer_div = 64; break;
            case 3: timer_div = 1024; break;
            }
            return;
        }
        switch (offset & 0x03) {
        case 0: swcha_out = val; break;
        case 1: swacnt = val; break;
        case 2: swchb_out = val; break;
        case 3: swbcnt = val; break;
        }
    }
};

// Atari 2600 CO10444 TIA: real polynomial audio channels (AUDC/AUDF/AUDV) + timed playfield/color scanlines.
class Atari2600Tia {
public:
    static constexpr uint32_t kWidth = 160;
    static constexpr uint32_t kHudLines = 16;

    // Video registers
    uint8_t vsync = 0;
    uint8_t vblank = 0;
    uint8_t colupf = 0;
    uint8_t colubk = 0;
    uint8_t ctrlpf = 0;
    uint8_t pf0 = 0, pf1 = 0, pf2 = 0;
    uint32_t cur_line = 0;
    uint64_t wsync_writes = 0;
    uint64_t video_writes = 0;
    uint64_t scanlines_rendered = 0;
    std::array<uint8_t, kWidth * kHudLines * 3> hud_rgb{};

    // Audio registers (2 channels)
    struct AudioCh {
        uint8_t audc = 0;
        uint8_t audf = 0;
        uint8_t audv = 0;
        uint8_t div_cnt = 0;
        uint16_t poly4 = 0x0F;
        uint16_t poly5 = 0x1F;
        uint16_t poly9 = 0x1FF;
        bool out_bit = false;
    };
    std::array<AudioCh, 2> ch{};
    uint64_t audio_writes = 0;
    bool muted = false;

    // Resampler state from 6507 cycles (1,193,182 Hz) -> TIA audio clock (31,400 Hz = /38) & 44.1 kHz output
    uint64_t tia_tick_acc = 0;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        vsync = vblank = colupf = colubk = ctrlpf = pf0 = pf1 = pf2 = 0;
        cur_line = 0;
        wsync_writes = video_writes = scanlines_rendered = audio_writes = 0;
        hud_rgb.fill(0);
        ch[0] = AudioCh{};
        ch[1] = AudioCh{};
        tia_tick_acc = 0;
        pcm_acc = 0;
        stem_pcm.clear();
    }

    static std::array<uint8_t, 3> ntsc_color(uint8_t tia_col) {
        // Authentic 128-color NTSC TIA approximation: hue in bits 7..4, luma in bits 3..1.
        uint8_t hue = static_cast<uint8_t>((tia_col >> 4) & 0x0F);
        uint8_t lum = static_cast<uint8_t>((tia_col >> 1) & 0x07);
        uint8_t y = static_cast<uint8_t>(lum * 32 + 16);
        if (hue == 0) return {y, y, y};
        static constexpr int8_t kR[16] = {0, 48, 64, 72, 64, 40, 8, -24, -48, -56, -48, -24, 8, 32, 48, 56};
        static constexpr int8_t kG[16] = {0, 32, 16, -16, -40, -48, -40, -16, 16, 40, 56, 56, 48, 40, 24, 16};
        static constexpr int8_t kB[16] = {0, -48, -56, -48, -16, 24, 56, 72, 64, 40, 8, -24, -48, -56, -48, -32};
        auto clamp = [](int v) -> uint8_t { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); };
        return {clamp(y + kR[hue]), clamp(y + kG[hue]), clamp(y + kB[hue])};
    }

    void render_current_scanline() {
        uint32_t row = cur_line % kHudLines;
        auto bg = ntsc_color(colubk);
        auto fg = ntsc_color(colupf);
        if (vblank & 0x02) bg = fg = {0, 0, 0};
        bool reflect = (ctrlpf & 0x01) != 0;
        for (uint32_t x = 0; x < kWidth; ++x) {
            uint32_t pf_col = x / 4; // 40 playfield columns (4 pixels each)
            uint32_t half_col = pf_col < 20 ? pf_col : (reflect ? (39 - pf_col) : (pf_col - 20));
            bool bit = false;
            if (half_col < 4) bit = ((pf0 >> (4 + half_col)) & 1) != 0;
            else if (half_col < 12) bit = ((pf1 >> (7 - (half_col - 4))) & 1) != 0;
            else bit = ((pf2 >> (half_col - 12)) & 1) != 0;
            const auto &rgb = bit ? fg : bg;
            size_t off = (static_cast<size_t>(row) * kWidth + x) * 3;
            hud_rgb[off + 0] = rgb[0];
            hud_rgb[off + 1] = rgb[1];
            hud_rgb[off + 2] = rgb[2];
        }
        cur_line = (cur_line + 1) % kHudLines;
        ++scanlines_rendered;
    }

    void write(uint16_t reg, uint8_t val) {
        switch (reg & 0x3F) {
        case 0x00: vsync = val; if (val & 2) cur_line = 0; ++video_writes; break;
        case 0x01: vblank = val; ++video_writes; break;
        case 0x02: ++wsync_writes; ++video_writes; render_current_scanline(); break; // WSYNC latches timed scanline
        case 0x08: colupf = val; ++video_writes; break;
        case 0x09: colubk = val; ++video_writes; break;
        case 0x0A: ctrlpf = val; ++video_writes; break;
        case 0x0D: pf0 = val; ++video_writes; break;
        case 0x0E: pf1 = val; ++video_writes; break;
        case 0x0F: pf2 = val; ++video_writes; break;
        case 0x15: ch[0].audc = val & 0x0F; ++audio_writes; break;
        case 0x16: ch[1].audc = val & 0x0F; ++audio_writes; break;
        case 0x17: ch[0].audf = val & 0x1F; ++audio_writes; break;
        case 0x18: ch[1].audf = val & 0x1F; ++audio_writes; break;
        case 0x19: ch[0].audv = val & 0x0F; ++audio_writes; break;
        case 0x1A: ch[1].audv = val & 0x0F; ++audio_writes; break;
        default: ++video_writes; break;
        }
    }

    uint8_t read(uint16_t /*reg*/) const {
        return 0x00;
    }

    static void step_audio_channel(AudioCh &c) {
        if (c.div_cnt > 0) {
            --c.div_cnt;
            return;
        }
        c.div_cnt = c.audf;
        uint8_t mode = c.audc & 0x0F;
        if (mode == 0 || mode == 11) {
            c.out_bit = true;
            return;
        }
        // Step 4-bit, 5-bit, and 9-bit polynomial LFSRs (Atari TIA hardware equations).
        auto step_p4 = [&]() {
            uint16_t fb = ((c.poly4 & 1) ^ ((c.poly4 >> 1) & 1)) & 1;
            c.poly4 = static_cast<uint16_t>((c.poly4 >> 1) | (fb << 3));
            if (c.poly4 == 0) c.poly4 = 0x0F;
        };
        auto step_p5 = [&]() {
            uint16_t fb = ((c.poly5 & 1) ^ ((c.poly5 >> 2) & 1)) & 1;
            c.poly5 = static_cast<uint16_t>((c.poly5 >> 1) | (fb << 4));
            if (c.poly5 == 0) c.poly5 = 0x1F;
        };
        auto step_p9 = [&]() {
            uint16_t fb = ((c.poly9 & 1) ^ ((c.poly9 >> 4) & 1)) & 1;
            c.poly9 = static_cast<uint16_t>((c.poly9 >> 1) | (fb << 8));
            if (c.poly9 == 0) c.poly9 = 0x1FF;
        };
        switch (mode) {
        case 1: step_p4(); c.out_bit = (c.poly4 & 1) != 0; break;
        case 4:
        case 5: c.out_bit = !c.out_bit; break;
        case 8: step_p9(); c.out_bit = (c.poly9 & 1) != 0; break; // metallic/white ratchet noise!
        case 7:
        case 9: step_p5(); c.out_bit = (c.poly5 & 1) != 0; break;
        default:
            step_p5();
            if (c.poly5 & 1) step_p4();
            c.out_bit = (c.poly4 & 1) != 0;
            break;
        }
    }

    int16_t current_sample() const {
        if (muted) return 0;
        int32_t acc = 0;
        for (const auto &c : ch) {
            if (c.audv > 0) {
                int32_t amp = static_cast<int32_t>(c.audv) * 680;
                acc += c.out_bit ? amp : -amp;
            }
        }
        return static_cast<int16_t>(acc);
    }

    // Advance TIA audio clock in exact rational lockstep with 6507 cycles (1,193,182 Hz).
    void tick_audio(unsigned cpu_cycles, uint64_t cpu_clock_hz = 1193182, uint64_t out_rate = 44100) {
        tia_tick_acc += static_cast<uint64_t>(cpu_cycles) * 31400ULL;
        while (tia_tick_acc >= cpu_clock_hz) {
            tia_tick_acc -= cpu_clock_hz;
            step_audio_channel(ch[0]);
            step_audio_channel(ch[1]);
        }
        pcm_acc += static_cast<uint64_t>(cpu_cycles) * out_rate;
        while (pcm_acc >= cpu_clock_hz) {
            pcm_acc -= cpu_clock_hz;
            if (stem_pcm.size() < stem_limit) {
                stem_pcm.push_back(current_sample());
            }
        }
    }
};

} // namespace boothush::board
