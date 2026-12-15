#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace boothush::board {

// SN76489-family approximation (3 square-wave tone channels + 15-bit LFSR noise channel).
// Reusable across Genesis (315-5313), Master System, ColecoVision, and Game Gear.
class PsgSn76489 {
public:
    std::array<uint16_t, 4> tone_period{};
    std::array<uint16_t, 4> counter{};
    std::array<uint8_t, 4> atten{15, 15, 15, 15}; // 0=max, 15=silent
    std::array<int8_t, 4> out_sign{1, 1, 1, 1};
    uint8_t latched_ch = 0;
    bool latched_vol = false;
    uint8_t noise_ctrl = 0;
    uint16_t lfsr = 0x4000;
    uint64_t writes = 0;
    bool muted = false;
    uint64_t psg_acc = 0;
    uint64_t chip_hz = 0; // A paired CPU need not run at the PSG clock.
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        tone_period.fill(0);
        counter.fill(1);
        atten.fill(15);
        out_sign.fill(1);
        latched_ch = 0;
        latched_vol = false;
        noise_ctrl = 0;
        lfsr = 0x4000;
        writes = 0;
        psg_acc = pcm_acc = 0;
        stem_pcm.clear();
    }

    void write(uint8_t val) {
        ++writes;
        if (val & 0x80) {
            latched_ch = static_cast<uint8_t>((val >> 5) & 3);
            latched_vol = (val & 0x10) != 0;
            uint8_t data4 = val & 0x0F;
            if (latched_vol) {
                atten[latched_ch] = data4;
            } else if (latched_ch == 3) {
                noise_ctrl = data4;
                lfsr = 0x4000;
            } else {
                tone_period[latched_ch] = static_cast<uint16_t>((tone_period[latched_ch] & 0x3F0u) | data4);
            }
        } else {
            if (latched_vol) {
                atten[latched_ch] = val & 0x0F;
            } else if (latched_ch == 3) {
                noise_ctrl = val & 0x0F;
                lfsr = 0x4000;
            } else {
                tone_period[latched_ch] = static_cast<uint16_t>((tone_period[latched_ch] & 0x00Fu) | ((val & 0x3Fu) << 4));
            }
        }
    }

    void step_psg_clock() {
        for (int i = 0; i < 3; ++i) {
            if (counter[static_cast<size_t>(i)] > 0) --counter[static_cast<size_t>(i)];
            if (counter[static_cast<size_t>(i)] == 0) {
                uint16_t p = tone_period[static_cast<size_t>(i)];
                counter[static_cast<size_t>(i)] = p > 0 ? p : 1;
                if (p > 1) out_sign[static_cast<size_t>(i)] = static_cast<int8_t>(-out_sign[static_cast<size_t>(i)]);
                else out_sign[static_cast<size_t>(i)] = 1;
            }
        }
        if (counter[3] > 0) --counter[3];
        if (counter[3] == 0) {
            uint8_t rate = noise_ctrl & 3;
            uint16_t reload = (rate == 0) ? 0x10 : (rate == 1) ? 0x20 : (rate == 2) ? 0x40 : (tone_period[2] ? tone_period[2] : 0x10);
            counter[3] = reload;
            bool white = (noise_ctrl & 4) != 0;
            uint16_t fb = white ? static_cast<uint16_t>((lfsr ^ (lfsr >> 1)) & 1) : static_cast<uint16_t>(lfsr & 1);
            lfsr = static_cast<uint16_t>((lfsr >> 1) | (fb << 14));
            out_sign[3] = (lfsr & 1) ? 1 : -1;
        }
    }

    int16_t current_sample() const {
        if (muted) return 0;
        // 2 dB per step attenuation table scaled for clean headroom in multi-chip mix
        static constexpr int16_t kVol[16] = {
            2400, 1906, 1514, 1202, 955, 759, 603, 479,
            380, 302, 240, 190, 151, 120, 95, 0
        };
        int32_t acc = 0;
        for (int i = 0; i < 4; ++i) {
            acc += static_cast<int32_t>(out_sign[static_cast<size_t>(i)]) * kVol[atten[static_cast<size_t>(i)] & 15];
        }
        return static_cast<int16_t>(acc);
    }

    // Advance to each PCM boundary in CPU clocks. Preserve the fractional
    // device divider across instructions, including host bus waits.
    void tick(unsigned cycles, uint64_t cpu_hz = 3579545, uint64_t out_rate = 44100) {
        const uint64_t divider = 16 * cpu_hz;
        while (cycles) {
            const uint64_t until_sample = (cpu_hz - pcm_acc + out_rate - 1) / out_rate;
            const auto elapsed = static_cast<unsigned>(until_sample < cycles ? until_sample : cycles);
            cycles -= elapsed;
            psg_acc += elapsed * (chip_hz ? chip_hz : cpu_hz);
            while (psg_acc >= divider) {
                psg_acc -= divider;
                step_psg_clock();
            }
            pcm_acc += elapsed * out_rate;
            while (pcm_acc >= cpu_hz) {
                pcm_acc -= cpu_hz;
                if (stem_pcm.size() < stem_limit) stem_pcm.push_back(current_sample());
            }
        }
    }
};

// YM2612 register subset with two-operator synthesis and a channel 6 DAC.
class FmYm2612 {
public:
    struct Channel {
        uint16_t fnum = 0;
        uint8_t block = 0;
        uint8_t alg = 0;
        uint8_t fb = 0;
        std::array<uint8_t, 4> mul{1, 1, 1, 1};
        std::array<uint8_t, 4> tl{127, 127, 127, 127}; // Total level attenuation (0=loud, 127=silent)
        bool key_on = false;
        double phase_mod = 0.0;
        double phase_car = 0.0;
        double env = 0.0;
    };

    std::array<Channel, 6> ch{};
    uint8_t addr_latch[2]{};
    uint8_t fnum_hi_latch[6]{};
    uint8_t dac_sample = 0x80;
    bool dac_enabled = false;
    uint64_t reg_writes = 0;
    uint64_t key_on_events = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        for (auto &c : ch) c = Channel{};
        addr_latch[0] = addr_latch[1] = 0;
        for (auto &f : fnum_hi_latch) f = 0;
        dac_sample = 0x80;
        dac_enabled = false;
        reg_writes = key_on_events = 0;
        pcm_acc = 0;
        stem_pcm.clear();
    }

    void write_port(uint8_t port, uint8_t val) {
        port &= 3;
        if (port == 0) { addr_latch[0] = val; return; }
        if (port == 2) { addr_latch[1] = val; return; }
        unsigned bank = (port == 3) ? 1u : 0u;
        uint8_t reg = addr_latch[bank];
        ++reg_writes;

        if (bank == 0 && reg == 0x2A) { dac_sample = val; return; }
        if (bank == 0 && reg == 0x2B) { dac_enabled = (val & 0x80) != 0; return; }
        if (bank == 0 && reg == 0x28) { // Key On/Off
            if ((val & 3u) == 3u) return; // No channel is selected by codes 3 and 7.
            unsigned cidx = val & 7;
            if (cidx >= 4) cidx -= 1;
            if (cidx < 6) {
                bool on = (val & 0xF0) != 0;
                if (on && !ch[cidx].key_on) {
                    ++key_on_events;
                    ch[cidx].phase_mod = ch[cidx].phase_car = 0.0;
                    ch[cidx].env = 1.0;
                }
                ch[cidx].key_on = on;
            }
            return;
        }
        unsigned ch_off = reg & 3;
        if (ch_off == 3) return;
        unsigned cidx = bank * 3 + ch_off;
        if (cidx >= 6) return;
        if (reg >= 0x30 && reg < 0x40) {
            unsigned op = (reg - 0x30) >> 2;
            ch[cidx].mul[op] = val & 0x0F;
        } else if (reg >= 0x40 && reg < 0x50) {
            unsigned op = (reg - 0x40) >> 2;
            ch[cidx].tl[op] = val & 0x7F;
        } else if (reg >= 0xA4 && reg <= 0xA6) {
            fnum_hi_latch[cidx] = val;
        } else if (reg >= 0xA0 && reg <= 0xA2) {
            uint8_t hi = fnum_hi_latch[cidx];
            ch[cidx].fnum = static_cast<uint16_t>(((hi & 7) << 8) | val);
            ch[cidx].block = (hi >> 3) & 7;
        } else if (reg >= 0xB0 && reg <= 0xB2) {
            ch[cidx].alg = val & 7;
            ch[cidx].fb = (val >> 3) & 7;
        }
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        constexpr double kTwoPi = 6.28318530717958647692;
        double acc = 0.0;
        for (int i = 0; i < 6; ++i) {
            if (i == 5 && dac_enabled) {
                acc += (static_cast<double>(dac_sample) - 128.0) * 32.0;
                continue;
            }
            Channel &c = ch[static_cast<size_t>(i)];
            if (!c.key_on && c.env <= 0.001) continue;
            // Authentic YM2612 frequency equation: f = (fnum * 7670454 / 144) / 2^(20 - block)
            double hz = (static_cast<double>(c.fnum) * 53267.04) / static_cast<double>(1u << (20 - (c.block & 7)));
            double mul_mod = c.mul[0] ? static_cast<double>(c.mul[0]) : 0.5;
            double mul_car = c.mul[2] ? static_cast<double>(c.mul[2]) : 0.5;
            double mod_idx = 3.5 * std::pow(10.0, -0.0375 * static_cast<double>(c.tl[0]));
            double car_amp = 4200.0 * std::pow(10.0, -0.0375 * static_cast<double>(c.tl[2]));
            double mod_sig = std::sin(c.phase_mod) * mod_idx;
            double car_sig = std::sin(c.phase_car + mod_sig) * car_amp * c.env;
            acc += car_sig;
            c.phase_mod += kTwoPi * (hz * mul_mod) / sample_rate;
            c.phase_car += kTwoPi * (hz * mul_car) / sample_rate;
            if (c.phase_mod >= kTwoPi) c.phase_mod = std::fmod(c.phase_mod, kTwoPi);
            if (c.phase_car >= kTwoPi) c.phase_car = std::fmod(c.phase_car, kTwoPi);
            if (!c.key_on) c.env *= 0.996;
            else if (c.env > 0.25) c.env *= 0.9997;
        }
        if (muted) return 0;
        if (acc > 32767.0) acc = 32767.0;
        if (acc < -32768.0) acc = -32768.0;
        return static_cast<int16_t>(acc);
    }

    void tick(unsigned z80_cycles, uint64_t z80_clock_hz = 3579545, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(z80_cycles) * out_rate;
        while (pcm_acc >= z80_clock_hz) {
            pcm_acc -= z80_clock_hz;
            int16_t s = step_sample(static_cast<double>(out_rate));
            if (stem_pcm.size() < stem_limit) {
                stem_pcm.push_back(s);
            }
        }
    }
};

// Standalone Atari POKEY (C012294) 4-channel programmable poly-counter sound generator (Atari 5200).
class PokeyAudio {
public:
    uint64_t chip_hz = 0;
    std::array<uint8_t, 4> audf{};
    std::array<uint8_t, 4> audc{};
    // Elapsed source clocks in units of 1/output_rate, modulo the divider.
    std::array<uint64_t, 4> phase{};
    std::array<bool, 4> positive{};
    uint32_t lfsr = 0x1FFFFu;
    uint8_t audctl = 0;
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        audf.fill(0);
        audc.fill(0);
        phase.fill(0);
        positive.fill(true);
        lfsr = 0x1FFFFu;
        audctl = 0;
        reg_writes = 0;
        pcm_acc = 0;
        stem_pcm.clear();
    }

    void write(uint8_t reg, uint8_t val) {
        reg &= 0x0F;
        ++reg_writes;
        if (reg < 8) {
            if ((reg & 1) == 0) audf[reg >> 1] = val;
            else audc[reg >> 1] = val;
        } else if (reg == 8) {
            audctl = val;
        } else if (reg == 9) { // STIMER, approximated at the guest write boundary.
            phase.fill(0);
            positive.fill(true);
        }
    }

    // Atari POKEY C012294 documentation, AUDCTL "Exact Frequencies".
    // Clocked high bytes use the combined divisor when a pair is joined.
    uint32_t divider(unsigned i) const {
        const bool joined = (i & 1u) && (audctl & (i < 2 ? 0x10u : 0x08u));
        const bool direct = (joined || !(i & 1u)) && (audctl & (i < 2 ? 0x40u : 0x20u));
        const uint32_t n = joined ? (static_cast<uint32_t>(audf[i]) << 8) | audf[i-1] : audf[i];
        if (direct) return n + (joined ? 7u : 4u);
        return (n + 1u) * ((audctl & 1u) ? 114u : 28u);
    }

    int16_t step_sample(uint64_t clock_hz, uint64_t sample_rate) {
        int32_t acc = 0;
        for (unsigned i = 0; i < 4; ++i) {
            const uint64_t half = sample_rate * divider(i);
            phase[i] += clock_hz;
            const uint64_t edges = phase[i] / half;
            phase[i] %= half;
            if (edges & 1u) positive[i] = !positive[i];
            uint8_t ctrl = audc[i];
            uint8_t vol = ctrl & 0x0F;
            if (vol == 0) continue;
            int32_t amp = static_cast<int32_t>(vol) * 140;
            if (ctrl & 0x10u) {
                acc += amp; // Volume-only mode bypasses the waveform.
            } else if ((ctrl & 0xA0u) == 0xA0u) {
                acc += positive[i] ? amp : -amp;
            } else { // Approximate polynomial noise. Filters and poly combinations remain incomplete.
                for (uint64_t edge = 0; edge < edges; ++edge) {
                    uint32_t bit = (lfsr ^ (lfsr >> 5)) & 1u;
                    lfsr = (lfsr >> 1) | (bit << 16);
                }
                acc += (lfsr & 1u) ? amp : -amp;
            }
        }
        if (muted) return 0;
        return static_cast<int16_t>(acc);
    }

    void tick(unsigned cpu_cycles, uint64_t clock_hz = 1789773, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cpu_cycles) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            int16_t s = step_sample(chip_hz ? chip_hz : clock_hz, out_rate);
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(s);
        }
    }
};

// Standalone Sega 32X PWM Dual-Channel Audio Generator (driven by 23 MHz SH-2 Master/Slave).
class Pwm32xAudio {
public:
    uint16_t ctrl = 0;
    uint16_t cycle_reg = 0x0410;
    uint16_t lch = 0x0200;
    uint16_t rch = 0x0200;
    bool active = false;
    double phase = 0.0;
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        ctrl = 0;
        cycle_reg = 0x0410;
        lch = rch = 0x0200;
        active = false;
        phase = 0.0;
        reg_writes = 0;
        pcm_acc = 0;
        stem_pcm.clear();
    }

    void write16(uint32_t offset, uint16_t val) {
        ++reg_writes;
        switch (offset & 0x0Eu) {
        case 0x00: ctrl = val; active = (val & 0x000F) != 0; break;
        case 0x02: cycle_reg = (val > 8) ? val : 0x0410; break;
        case 0x04: lch = val & 0x0FFFu; active = true; break;
        case 0x06: rch = val & 0x0FFFu; active = true; break;
        case 0x08: lch = rch = val & 0x0FFFu; active = true; break; // Mono PWM write
        default: break;
        }
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        int16_t out = 0;
        if (active && !muted) {
            // Hydraulic PWM carrier modulated by SH-2 cycle_reg and pulse width lch/rch
            double hz = 220000.0 / static_cast<double>(cycle_reg > 32 ? cycle_reg : 512);
            double duty = static_cast<double>(lch & 0x3FFu) / 1024.0;
            if (duty < 0.08) duty = 0.08;
            if (duty > 0.92) duty = 0.92;
            out = (phase < duty) ? 2100 : -2100;
            phase += hz / sample_rate;
            if (phase >= 1.0) phase -= 1.0;
        }
        return out;
    }

    void tick(unsigned cpu_cycles, uint64_t clock_hz = 23011361, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cpu_cycles) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            int16_t s = step_sample(static_cast<double>(out_rate));
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(s);
        }
    }
};

// PS1 SPU voice-control subset. The current oscillator and envelope are diagnostic approximations.
class Ps1Spu {
public:
    struct Voice {
        int16_t vol_l = 0;
        int16_t vol_r = 0;
        uint16_t pitch = 0x1000; // 0x1000 = 44.1 kHz nominal
        bool key_on = false;
        double phase = 0.0;
        double env = 0.0;
    };

    std::array<Voice, 24> voices{};
    std::array<int16_t, 2048> reverb_ring{};
    size_t reverb_pos = 0;
    uint16_t spucnt = 0;
    uint64_t reg_writes = 0;
    uint64_t kon_events = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        for (auto &v : voices) v = Voice{};
        reverb_ring.fill(0);
        reverb_pos = 0;
        spucnt = 0;
        reg_writes = kon_events = 0;
        pcm_acc = 0;
        stem_pcm.clear();
    }

    void write16(uint32_t offset, uint16_t val) {
        ++reg_writes;
        if (offset < 0x180) {
            unsigned vi = offset >> 4;
            unsigned reg = (offset >> 1) & 7;
            if (vi < 24) {
                if (reg == 0) voices[vi].vol_l = static_cast<int16_t>(val);
                else if (reg == 1) voices[vi].vol_r = static_cast<int16_t>(val);
                else if (reg == 2) voices[vi].pitch = val;
            }
        } else if (offset == 0x188 || offset == 0x18A || offset == 0x18C || offset == 0x18E) {
            // KON / KOFF are 24-bit masks across adjacent low and high halfwords.
            const unsigned first = (offset & 2u) ? 16u : 0u;
            for (unsigned i = first; i < first + 16 && i < voices.size(); ++i) {
                if (!(val & (1u << (i - first)))) continue;
                if (offset & 4u) {
                    voices[i].key_on = false;
                } else {
                    voices[i].key_on = true;
                    voices[i].phase = 0.0;
                    voices[i].env = 1.0;
                    ++kon_events;
                }
            }
        } else if (offset == 0x1AA) { // SPUCNT
            spucnt = val;
        }
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        constexpr double kTwoPi = 6.28318530717958647692;
        double dry = 0.0;
        for (auto &v : voices) {
            if (!v.key_on && v.env <= 0.002) continue;
            double hz = 220.0 * (static_cast<double>(v.pitch ? v.pitch : 0x1000) / 4096.0);
            double vol = static_cast<double>(v.vol_l < 0 ? -v.vol_l : v.vol_l) / 32767.0;
            // Rich bell/chime harmonic pair (fundamental + 2x overtone)
            double sig = (std::sin(v.phase) + 0.35 * std::sin(v.phase * 2.0)) * 2800.0 * vol * v.env;
            dry += sig;
            v.phase += kTwoPi * hz / sample_rate;
            if (v.phase >= kTwoPi) v.phase -= kTwoPi;
            if (!v.key_on) v.env *= 0.996;
            else if (v.env > 0.30) v.env *= 0.9995;
        }
        double wet = static_cast<double>(reverb_ring[reverb_pos]) * 0.42;
        double out = dry + wet;
        int32_t fb = static_cast<int32_t>(dry * 0.55 + wet * 0.45);
        if (fb > 32767) fb = 32767;
        if (fb < -32768) fb = -32768;
        reverb_ring[reverb_pos] = static_cast<int16_t>(fb);
        reverb_pos = (reverb_pos + 1) % reverb_ring.size();
        if (muted) return 0;
        if (out > 32767.0) out = 32767.0;
        if (out < -32768.0) out = -32768.0;
        return static_cast<int16_t>(out);
    }

    void tick(unsigned cpu_cycles, uint64_t clock_hz = 33868800, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cpu_cycles) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            int16_t s = step_sample(static_cast<double>(out_rate));
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(s);
        }
    }
};

} // namespace boothush::board
