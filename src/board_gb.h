#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace boothush::board {

// Standalone Sharp LR35902 (Game Boy / Game Boy Color) CPU core.
class CpuLr35902 {
public:
    using MemReadFn = std::function<uint8_t(uint16_t)>;
    using MemWriteFn = std::function<void(uint16_t, uint8_t)>;

    static constexpr uint8_t FLAG_Z = 0x80;
    static constexpr uint8_t FLAG_N = 0x40;
    static constexpr uint8_t FLAG_H = 0x20;
    static constexpr uint8_t FLAG_C = 0x10;

    uint8_t a = 0, f = 0, b = 0, c = 0, d = 0, e = 0, h = 0, l = 0;
    uint16_t sp = 0xDFF0, pc = 0xC000, instruction_pc = 0xC000;
    bool halted = false;
    bool ime = false;
    uint64_t instructions = 0;
    uint64_t cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;
    uint8_t fault_opcode = 0;

    MemReadFn mem_read;
    MemWriteFn mem_write;

    void reset(uint16_t start_pc = 0xC000, uint16_t init_sp = 0xDFF0) {
        a = f = b = c = d = e = h = l = 0;
        pc = instruction_pc = start_pc;
        sp = init_sp;
        halted = false;
        ime = false;
        instructions = cycles = 0;
        faulted = false;
        fault_reason = nullptr;
        fault_opcode = 0;
    }

    uint16_t bc() const { return static_cast<uint16_t>((b << 8) | c); }
    uint16_t de() const { return static_cast<uint16_t>((d << 8) | e); }
    uint16_t hl() const { return static_cast<uint16_t>((h << 8) | l); }
    void set_bc(uint16_t v) { b = static_cast<uint8_t>(v >> 8); c = static_cast<uint8_t>(v); }
    void set_de(uint16_t v) { d = static_cast<uint8_t>(v >> 8); e = static_cast<uint8_t>(v); }
    void set_hl(uint16_t v) { h = static_cast<uint8_t>(v >> 8); l = static_cast<uint8_t>(v); }

    unsigned step() {
        if (faulted) return 0;
        if (halted) { cycles += 16; return 16; }
        instruction_pc = pc;
        uint8_t op = fetch8();
        fault_opcode = op;
        if (faulted) return 0;

        unsigned cyc = 4;
        auto get_r = [&](unsigned idx) -> uint8_t {
            switch (idx & 7) {
            case 0: return b; case 1: return c; case 2: return d; case 3: return e;
            case 4: return h; case 5: return l; case 6: cyc += 4; return mem_read(hl());
            default: return a;
            }
        };
        auto set_r = [&](unsigned idx, uint8_t v) {
            switch (idx & 7) {
            case 0: b = v; break; case 1: c = v; break; case 2: d = v; break; case 3: e = v; break;
            case 4: h = v; break; case 5: l = v; break; case 6: cyc += 4; mem_write(hl(), v); break;
            default: a = v; break;
            }
        };
        auto add8 = [&](uint8_t v, unsigned carry = 0) {
            unsigned s = a + v + carry;
            f = static_cast<uint8_t>(((s & 0xFF) == 0 ? FLAG_Z : 0) | (s > 0xFF ? FLAG_C : 0) |
                                     ((a ^ v ^ s) & 0x10 ? FLAG_H : 0));
            a = static_cast<uint8_t>(s);
        };
        auto sub8 = [&](uint8_t v, bool store, unsigned borrow = 0) {
            uint8_t res = static_cast<uint8_t>(a - v - borrow);
            f = static_cast<uint8_t>((res == 0 ? FLAG_Z : 0) | FLAG_N | (a < v + borrow ? FLAG_C : 0) |
                                     ((a ^ v ^ res) & 0x10 ? FLAG_H : 0));
            if (store) a = res;
        };

        if (op >= 0x40 && op <= 0x7F) {
            if (op == 0x76) halted = true;
            else set_r((op >> 3) & 7, get_r(op & 7));
        } else if (op >= 0x80 && op <= 0xBF) {
            uint8_t v = get_r(op & 7);
            switch ((op >> 3) & 7) {
            case 0: add8(v); break;
            case 1: add8(v, (f & FLAG_C) != 0); break;
            case 2: sub8(v, true); break;
            case 3: sub8(v, true, (f & FLAG_C) != 0); break;
            case 4: a &= v; f = (a == 0 ? FLAG_Z : 0) | FLAG_H; break;
            case 5: a ^= v; f = (a == 0 ? FLAG_Z : 0); break;
            case 6: a |= v; f = (a == 0 ? FLAG_Z : 0); break;
            case 7: sub8(v, false); break;
            }
        } else {
            switch (op) {
            case 0x00: break; // NOP
            case 0x01: set_bc(fetch16()); cyc = 12; break;
            case 0x11: set_de(fetch16()); cyc = 12; break;
            case 0x21: set_hl(fetch16()); cyc = 12; break;
            case 0x31: sp = fetch16(); cyc = 12; break;
            case 0x02: mem_write(bc(), a); cyc = 8; break;
            case 0x12: mem_write(de(), a); cyc = 8; break;
            case 0x22: mem_write(hl(), a); set_hl(static_cast<uint16_t>(hl() + 1)); cyc = 8; break; // LD (HL+),A
            case 0x32: mem_write(hl(), a); set_hl(static_cast<uint16_t>(hl() - 1)); cyc = 8; break; // LD (HL-),A
            case 0x0A: a = mem_read(bc()); cyc = 8; break;
            case 0x1A: a = mem_read(de()); cyc = 8; break;
            case 0x2A: a = mem_read(hl()); set_hl(static_cast<uint16_t>(hl() + 1)); cyc = 8; break; // LD A,(HL+)
            case 0x3A: a = mem_read(hl()); set_hl(static_cast<uint16_t>(hl() - 1)); cyc = 8; break; // LD A,(HL-)
            case 0x03: set_bc(static_cast<uint16_t>(bc() + 1)); cyc = 8; break;
            case 0x13: set_de(static_cast<uint16_t>(de() + 1)); cyc = 8; break;
            case 0x23: set_hl(static_cast<uint16_t>(hl() + 1)); cyc = 8; break;
            case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C: {
                unsigned idx = (op >> 3) & 7;
                uint8_t v = static_cast<uint8_t>(get_r(idx) + 1);
                set_r(idx, v);
                f = static_cast<uint8_t>((v == 0 ? FLAG_Z : 0) | (f & FLAG_C) | ((v & 15) == 0 ? FLAG_H : 0));
                break;
            }
            case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D: {
                unsigned idx = (op >> 3) & 7;
                uint8_t v = static_cast<uint8_t>(get_r(idx) - 1);
                set_r(idx, v);
                f = static_cast<uint8_t>((v == 0 ? FLAG_Z : 0) | FLAG_N | (f & FLAG_C) | ((v & 15) == 15 ? FLAG_H : 0));
                break;
            }
            case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E:
                set_r((op >> 3) & 7, fetch8()); cyc += 4; break;
            case 0x18: { int8_t rel = static_cast<int8_t>(fetch8()); pc = static_cast<uint16_t>(pc + rel); cyc = 12; break; }
            case 0x20: { int8_t rel = static_cast<int8_t>(fetch8()); if (!(f & FLAG_Z)) { pc = static_cast<uint16_t>(pc + rel); cyc = 12; } else cyc = 8; break; }
            case 0x28: { int8_t rel = static_cast<int8_t>(fetch8()); if (f & FLAG_Z) { pc = static_cast<uint16_t>(pc + rel); cyc = 12; } else cyc = 8; break; }
            case 0x30: { int8_t rel = static_cast<int8_t>(fetch8()); if (!(f & FLAG_C)) { pc = static_cast<uint16_t>(pc + rel); cyc = 12; } else cyc = 8; break; }
            case 0x38: { int8_t rel = static_cast<int8_t>(fetch8()); if (f & FLAG_C) { pc = static_cast<uint16_t>(pc + rel); cyc = 12; } else cyc = 8; break; }
            case 0xC3: pc = fetch16(); cyc = 16; break;
            case 0xC2: case 0xCA: case 0xD2: case 0xDA: {
                uint16_t dst = fetch16();
                bool take = ((f & ((op & 0x10) ? FLAG_C : FLAG_Z)) != 0) == ((op & 8) != 0);
                if (take) pc = dst;
                cyc = take ? 16 : 12;
                break;
            }
            case 0xCD: { uint16_t dst = fetch16(); push16(pc); pc = dst; cyc = 24; break; }
            case 0xC9: pc = pop16(); cyc = 16; break;
            case 0xF5: push16(static_cast<uint16_t>((a << 8) | f)); cyc = 16; break; // PUSH AF
            case 0xF1: {
                uint16_t af = pop16();
                a = static_cast<uint8_t>(af >> 8);
                f = static_cast<uint8_t>(af & 0xF0);
                cyc = 12;
                break;
            }
            case 0xC6: add8(fetch8()); cyc = 8; break;
            case 0xCE: add8(fetch8(), (f & FLAG_C) != 0); cyc = 8; break;
            case 0xD6: sub8(fetch8(), true); cyc = 8; break;
            case 0xDE: sub8(fetch8(), true, (f & FLAG_C) != 0); cyc = 8; break;
            case 0xE6: a &= fetch8(); f = (a == 0 ? FLAG_Z : 0) | FLAG_H; cyc = 8; break;
            case 0xEE: a ^= fetch8(); f = (a == 0 ? FLAG_Z : 0); cyc = 8; break;
            case 0xF6: a |= fetch8(); f = (a == 0 ? FLAG_Z : 0); cyc = 8; break;
            case 0xFE: sub8(fetch8(), false); cyc = 8; break;
            case 0xE0: mem_write(static_cast<uint16_t>(0xFF00u | fetch8()), a); cyc = 12; break; // LDH (n),A
            case 0xF0: a = mem_read(static_cast<uint16_t>(0xFF00u | fetch8())); cyc = 12; break;  // LDH A,(n)
            case 0xEA: mem_write(fetch16(), a); cyc = 16; break; // LD (a16),A
            case 0xFA: a = mem_read(fetch16()); cyc = 16; break; // LD A,(a16)
            case 0xF3: ime = false; break;
            case 0xFB: ime = true; break;
            default:
                faulted = true;
                fault_reason = "unsupported_lr35902_opcode";
                pc = instruction_pc;
                return 0;
            }
        }
        if (faulted) return 0;
        ++instructions;
        cycles += cyc;
        return cyc;
    }

private:
    uint8_t fetch8() { return mem_read(pc++); }
    uint16_t fetch16() {
        uint8_t lo = fetch8();
        uint8_t hi = fetch8();
        return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }
    void push16(uint16_t v) {
        mem_write(--sp, static_cast<uint8_t>(v >> 8));
        mem_write(--sp, static_cast<uint8_t>(v));
    }
    uint16_t pop16() {
        uint8_t lo = mem_read(sp++);
        uint8_t hi = mem_read(sp++);
        return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }
};

// Authentic Game Boy DMG/CGB 4-channel APU ($FF10-$FF26): Pulse 1, Pulse 2, Wave, and LFSR Noise.
class GbApu {
public:
    struct PulseCh {
        uint8_t duty = 2;
        uint8_t vol = 0;
        uint16_t freq = 0; // 11-bit period
        bool enabled = false;
        double phase = 0.0;
    };

    PulseCh ch1, ch2;
    bool noise_enabled = false;
    uint8_t noise_vol = 0;
    uint8_t noise_poly = 0;
    uint16_t lfsr = 0x7FFF;
    uint32_t noise_acc = 0;
    bool master_on = false;
    bool muted = false;
    uint64_t reg_writes = 0;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        ch1 = PulseCh{};
        ch2 = PulseCh{};
        noise_enabled = false;
        noise_vol = noise_poly = 0;
        lfsr = 0x7FFF;
        noise_acc = 0;
        master_on = false;
        reg_writes = 0;
        pcm_acc = 0;
        stem_pcm.clear();
    }

    void write(uint16_t reg, uint8_t val) {
        ++reg_writes;
        switch (reg) {
        case 0xFF11: ch1.duty = (val >> 6) & 3; break;
        case 0xFF12: ch1.vol = (val >> 4) & 15; break;
        case 0xFF13: ch1.freq = static_cast<uint16_t>((ch1.freq & 0x700u) | val); break;
        case 0xFF14:
            ch1.freq = static_cast<uint16_t>((ch1.freq & 0x0FFu) | ((val & 7u) << 8));
            if (val & 0x80) { ch1.enabled = (ch1.vol > 0); ch1.phase = 0.0; }
            break;
        case 0xFF16: ch2.duty = (val >> 6) & 3; break;
        case 0xFF17: ch2.vol = (val >> 4) & 15; break;
        case 0xFF18: ch2.freq = static_cast<uint16_t>((ch2.freq & 0x700u) | val); break;
        case 0xFF19:
            ch2.freq = static_cast<uint16_t>((ch2.freq & 0x0FFu) | ((val & 7u) << 8));
            if (val & 0x80) { ch2.enabled = (ch2.vol > 0); ch2.phase = 0.0; }
            break;
        case 0xFF21: noise_vol = (val >> 4) & 15; break;
        case 0xFF22: noise_poly = val; break;
        case 0xFF23:
            if (val & 0x80) { noise_enabled = (noise_vol > 0); lfsr = 0x7FFF; }
            break;
        case 0xFF26:
            master_on = (val & 0x80) != 0;
            if (!master_on) { ch1.enabled = ch2.enabled = noise_enabled = false; }
            break;
        default:
            break;
        }
    }

    uint8_t read(uint16_t reg) const {
        if (reg == 0xFF26) {
            return static_cast<uint8_t>((master_on ? 0x80 : 0) | (ch1.enabled ? 1 : 0) |
                                        (ch2.enabled ? 2 : 0) | (noise_enabled ? 8 : 0));
        }
        return 0xFF;
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        static constexpr double kDuty[4] = {0.125, 0.25, 0.5, 0.75};
        int32_t acc = 0;
        if (master_on) {
            auto run_pulse = [&](PulseCh &c) {
                if (!c.enabled || c.vol == 0) return;
                double hz = 131072.0 / static_cast<double>(2048u - (c.freq & 0x7FFu));
                int32_t amp = static_cast<int32_t>(c.vol) * 145;
                acc += (c.phase < kDuty[c.duty]) ? amp : -amp;
                c.phase += hz / sample_rate;
                c.phase -= std::floor(c.phase);
            };
            run_pulse(ch1);
            run_pulse(ch2);
            if (noise_enabled && noise_vol > 0) {
                uint32_t div = 1u + ((noise_poly >> 4) & 0x0Fu);
                if (++noise_acc >= div) {
                    noise_acc = 0;
                    uint16_t bit = static_cast<uint16_t>((lfsr ^ (lfsr >> 1)) & 1u);
                    lfsr = static_cast<uint16_t>((lfsr >> 1) | (bit << 14));
                }
                int32_t amp = static_cast<int32_t>(noise_vol) * 110;
                acc += (lfsr & 1u) ? amp : -amp;
            }
        }
        if (muted) return 0;
        return static_cast<int16_t>(acc);
    }

    void tick(unsigned cpu_cycles, uint64_t clock_hz = 4194304, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cpu_cycles) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            int16_t s = step_sample(static_cast<double>(out_rate));
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(s);
        }
    }
};

} // namespace boothush::board
