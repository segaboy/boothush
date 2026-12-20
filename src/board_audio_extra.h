#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace boothush::board {

// GI AY-3-8914 tone register subset. Noise and envelope synthesis remain unimplemented.
class Ay38914Audio {
public:
    uint64_t chip_hz = 0;
    std::array<uint16_t, 3> period{};
    std::array<uint8_t, 3> vol{};
    std::array<double, 3> phase{};
    uint8_t enable = 0x3F;
    uint8_t noise_period = 1;
    uint32_t lfsr = 0x1FFFFu;
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        period.fill(0); vol.fill(0); phase.fill(0.0);
        enable = 0x3F; noise_period = 1; lfsr = 0x1FFFFu;
        reg_writes = 0; pcm_acc = 0; stem_pcm.clear();
    }

    void write(uint16_t reg, uint16_t val) {
        reg &= 0x0Fu;
        ++reg_writes;
        if (reg < 3) period[reg] = static_cast<uint16_t>((period[reg] & 0xF00u) | (val & 0xFFu));
        else if (reg >= 4 && reg < 7) period[reg - 4] = static_cast<uint16_t>((period[reg - 4] & 0x0FFu) | ((val & 0x0Fu) << 8));
        else if (reg == 8) enable = static_cast<uint8_t>(val & 0xFFu);
        else if (reg == 9) noise_period = static_cast<uint8_t>(val & 0x1Fu);
        else if (reg >= 11 && reg <= 13) vol[reg - 11] = static_cast<uint8_t>(val & 0x0Fu);
    }

    int16_t step_sample(uint64_t source_hz, double sample_rate) {
        int32_t acc = 0;
        for (int i = 0; i < 3; ++i) {
            if (vol[static_cast<size_t>(i)] == 0 || (enable & (1u << i))) continue;
            uint16_t p = period[static_cast<size_t>(i)] ? period[static_cast<size_t>(i)] : 1;
            double hz = static_cast<double>(source_hz) / (16.0 * p);
            int32_t amp = static_cast<int32_t>(vol[static_cast<size_t>(i)]) * 110;
            acc += (phase[static_cast<size_t>(i)] < 0.5) ? amp : -amp;
            phase[static_cast<size_t>(i)] += hz / sample_rate;
            phase[static_cast<size_t>(i)] -= std::floor(phase[static_cast<size_t>(i)]);
        }
        return muted ? 0 : static_cast<int16_t>(acc);
    }

    void tick(unsigned cyc, uint64_t clock_hz = 894886, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cyc) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            if (stem_pcm.size() < stem_limit)
                stem_pcm.push_back(step_sample(chip_hz ? chip_hz : clock_hz, static_cast<double>(out_rate)));
        }
    }
};

// The PC Engine accepts per-channel waveform uploads. Other donors and
// channels without an upload keep the original diagnostic oscillator.
class WavetablePsgAudio {
public:
    struct Ch {
        uint16_t freq = 0;
        uint8_t vol = 0;
        bool on = false;
        double phase = 0.0;
        std::array<uint8_t, 32> wave{};
        uint8_t write_index = 0;
        bool direct = false;
        bool uploaded = false;
    };
    std::array<Ch, 6> ch{};
    bool huc6280 = false;
    uint8_t sel = 0;
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        for (auto &c : ch) c = Ch{};
        sel = 0; reg_writes = 0; pcm_acc = 0; stem_pcm.clear();
    }

    void write(uint16_t reg, uint8_t val) {
        reg &= 0x0Fu;
        ++reg_writes;
        if (reg == 0) sel = val % 6;
        else if (reg == 2) ch[sel].freq = static_cast<uint16_t>((ch[sel].freq & 0xF00u) | val);
        else if (reg == 3) ch[sel].freq = static_cast<uint16_t>((ch[sel].freq & 0x0FFu) | ((val & 0x0Fu) << 8));
        else if (reg == 4) {
            auto &c = ch[sel];
            c.on = (val & 0x80) != 0;
            c.vol = val & 0x1Fu;
            if (huc6280) {
                // Leaving direct-data mode rewinds the waveform write address.
                if (c.direct && !(val & 0x40)) c.write_index = 0;
                c.direct = (val & 0x40) != 0;
            }
        } else if (huc6280 && reg == 6) {
            auto &c = ch[sel];
            if (c.on || c.direct) return;
            c.wave[c.write_index] = val & 0x1Fu;
            c.write_index = (c.write_index + 1) & 31;
            c.uploaded = true;
            c.phase = 0.0;
        }
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        constexpr double kTwoPi = 6.28318530717958647692;
        double acc = 0.0;
        for (auto &c : ch) {
            if (!c.on || c.vol == 0) continue;
            double hz = 111860.0 / static_cast<double>(c.freq > 16 ? c.freq : 256);
            double amp = static_cast<double>(c.vol) * 52.0;
            if (c.uploaded) {
                const auto index = static_cast<unsigned>(c.phase * (32.0 / kTwoPi)) & 31;
                acc += (static_cast<int>(c.wave[index]) - 16) * (amp / 16.0);
            } else {
                acc += (std::sin(c.phase) + 0.30 * std::sin(c.phase * 3.0)) * amp;
            }
            c.phase += kTwoPi * hz / sample_rate;
            if (c.phase >= kTwoPi) c.phase -= kTwoPi;
        }
        return muted ? 0 : static_cast<int16_t>(acc);
    }

    void tick(unsigned cyc, uint64_t clock_hz = 3579545, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cyc) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(step_sample(static_cast<double>(out_rate)));
        }
    }
};

// Atari Lynx Mikey register subset, with a square wave in place of the LFSR.
class MikeyAudio {
public:
    struct Ch { int8_t vol = 0; uint8_t reload = 0; uint8_t ctrl = 0; double phase = 0.0; };
    std::array<Ch, 4> ch{};
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() { for (auto &c : ch) c = Ch{}; reg_writes = 0; pcm_acc = 0; stem_pcm.clear(); }

    void write(uint16_t reg, uint8_t val) {
        ++reg_writes;
        unsigned ci = (reg >> 3) & 3u;
        unsigned r = reg & 7u;
        if (r == 0) ch[ci].vol = static_cast<int8_t>(val);
        else if (r == 4) ch[ci].reload = val;
        else if (r == 5) ch[ci].ctrl = val;
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        int32_t acc = 0;
        for (auto &c : ch) {
            if (!(c.ctrl & 0x08) || c.vol == 0) continue;
            double hz = 62500.0 / static_cast<double>(c.reload + 1u);
            int32_t amp = static_cast<int32_t>(c.vol < 0 ? -c.vol : c.vol) * 14;
            acc += (c.phase < 0.5) ? amp : -amp;
            c.phase += hz / sample_rate;
            c.phase -= std::floor(c.phase);
        }
        return muted ? 0 : static_cast<int16_t>(acc);
    }

    void tick(unsigned cyc, uint64_t clock_hz = 4000000, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cyc) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(step_sample(static_cast<double>(out_rate)));
        }
    }
};

// 4. Odyssey 2 Intel 8244 24-bit Shift-Register Audio (odyssey2.vdc_sound).
class Odyssey2Audio {
public:
    uint32_t shift_reg = 0;
    uint8_t ctrl = 0;
    double phase = 0.0;
    uint8_t bit_idx = 0;
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() { shift_reg = 0; ctrl = 0; phase = 0.0; bit_idx = 0; reg_writes = 0; pcm_acc = 0; stem_pcm.clear(); }

    void write(uint16_t reg, uint8_t val) {
        ++reg_writes;
        reg &= 7u;
        if (reg == 0) shift_reg = (shift_reg & 0xFFFF00u) | val;
        else if (reg == 1) shift_reg = (shift_reg & 0xFF00FFu) | (static_cast<uint32_t>(val) << 8);
        else if (reg == 2) shift_reg = (shift_reg & 0x00FFFFu) | (static_cast<uint32_t>(val) << 16);
        else if (reg == 3) ctrl = val;
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        if (!(ctrl & 0x80) || muted) return 0;
        double hz = (ctrl & 0x20) ? 3933.0 : 983.0;
        phase += hz / sample_rate;
        if (phase >= 1.0) {
            phase -= 1.0;
            bit_idx = static_cast<uint8_t>((bit_idx + 1) % 24);
        }
        int32_t amp = static_cast<int32_t>(ctrl & 0x0Fu) * 115;
        return static_cast<int16_t>(((shift_reg >> bit_idx) & 1u) ? amp : -amp);
    }

    void tick(unsigned cyc, uint64_t clock_hz = 1790000, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cyc) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(step_sample(static_cast<double>(out_rate)));
        }
    }
};

// 5. Generic Multi-Channel Console Audio DSP/PCM Synthesizer:
// Reusable for Neo Geo YM2610 OPNB, Sega CD RF5C164, Saturn SCSP, Dreamcast AICA DSP,
// 3DO CLIO DSPP, Atari Jaguar Jerry DSP, and N64 RCP Audio Interface (AI).
class ConsoleDspAudio {
public:
    struct Voice {
        uint16_t freq_hz = 220;
        uint16_t vol = 0; // 0..255
        uint8_t wave = 0; // 0=sine/FM, 1=saw, 2=square
        bool active = false;
        double phase = 0.0;
    };
    std::array<Voice, 8> voices{};
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        for (auto &v : voices) v = Voice{};
        reg_writes = 0; pcm_acc = 0; stem_pcm.clear();
    }

    // Simple deterministic MMIO layout per voice (8 bytes/voice):
    // +0: freq_lo, +1: freq_hi, +2: vol, +3: ctrl (bit7=enable, bits1..0=wave)
    // +4..+7: reserved, read zero. The board bridge translates byte lanes.
    uint32_t read(uint32_t offset, uint8_t width) const {
        if (offset & 4u) return 0;
        const Voice &voice = voices[(offset >> 3) & 7u];
        uint32_t packed = voice.freq_hz | (static_cast<uint32_t>(voice.vol) << 16) |
                          (static_cast<uint32_t>(voice.wave) << 24) |
                          (voice.active ? 0x80000000u : 0u);
        return (packed >> ((offset & 3u) * 8u)) & (0xFFFFFFFFu >> ((4u - width) * 8u));
    }

    void write(uint32_t offset, uint32_t val, uint8_t width) {
        if (offset & 4u) return;
        ++reg_writes;
        unsigned vi = (offset >> 3) & 7u;
        unsigned r = offset & 7u;
        if (width == 1) {
            if (r == 0) voices[vi].freq_hz = static_cast<uint16_t>((voices[vi].freq_hz & 0xFF00u) | (val & 0xFFu));
            else if (r == 1) voices[vi].freq_hz = static_cast<uint16_t>((voices[vi].freq_hz & 0x00FFu) | ((val & 0xFFu) << 8));
            else if (r == 2) voices[vi].vol = static_cast<uint16_t>(val & 0xFFu);
            else if (r == 3) { voices[vi].active = (val & 0x80) != 0; voices[vi].wave = val & 3u; }
        } else if (width == 2) {
            if (r == 0) voices[vi].freq_hz = static_cast<uint16_t>(val & 0xFFFFu);
            else if (r == 2) {
                voices[vi].vol = static_cast<uint16_t>(val & 0xFFu);
                voices[vi].active = (val & 0x8000u) != 0;
                voices[vi].wave = static_cast<uint8_t>((val >> 8) & 3u);
            }
        } else {
            voices[vi].freq_hz = static_cast<uint16_t>(val & 0xFFFFu);
            voices[vi].vol = static_cast<uint16_t>((val >> 16) & 0xFFu);
            voices[vi].active = (val & 0x80000000u) != 0;
            voices[vi].wave = static_cast<uint8_t>((val >> 24) & 3u);
        }
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        constexpr double kTwoPi = 6.28318530717958647692;
        double acc = 0.0;
        for (auto &v : voices) {
            if (!v.active || v.vol == 0) continue;
            double hz = v.freq_hz > 20 ? static_cast<double>(v.freq_hz) : 220.0;
            double amp = static_cast<double>(v.vol) * 6.5;
            double s = 0.0;
            if (v.wave == 0) s = std::sin(v.phase + 0.6 * std::sin(v.phase * 2.0));
            else if (v.wave == 1) s = (v.phase / 3.141592653589793) - 1.0;
            else s = (v.phase < 3.141592653589793) ? 1.0 : -1.0;
            acc += s * amp;
            v.phase += kTwoPi * hz / sample_rate;
            if (v.phase >= kTwoPi) v.phase = std::fmod(v.phase, kTwoPi);
        }
        return muted ? 0 : static_cast<int16_t>(acc);
    }

    void tick(unsigned cyc, uint64_t clock_hz, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cyc) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(step_sample(static_cast<double>(out_rate)));
        }
    }
};

} // namespace boothush::board
