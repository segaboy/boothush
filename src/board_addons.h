#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <vector>

namespace boothush::board {

// 1. SNES Super FX / GSU-2 (Argonaut/Nintendo MARIO 16-bit RISC @ 21.477 MHz).
// Authentic 16-register GSU ISA with SREG/DREG prefixing, hardware multiply, LOOP, and PLOT into Super FX RAM.
class CpuSuperFx {
public:
    using Read8Fn = std::function<uint8_t(uint32_t)>;
    using Write8Fn = std::function<void(uint32_t, uint8_t)>;

    std::array<uint16_t, 16> r{}; // r[15] = PC, r[1] = X, r[2] = Y, r[12] = loop count, r[13] = loop addr
    uint32_t instruction_pc = 0;
    uint8_t sreg = 0, dreg = 0;
    bool alt1 = false, alt2 = false;
    bool byte_transfers = false; // v11 ALT1 LDB/STB, older board contracts keep word traffic
    bool zf = false, sf = false, cf = false;
    bool stopped = false;
    uint8_t color = 0;
    uint64_t instructions = 0, cycles = 0, plots = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;

    Read8Fn read8;
    Write8Fn write8;

    void reset(uint16_t entry_pc = 0) {
        r.fill(0);
        r[15] = entry_pc;
        instruction_pc = entry_pc;
        sreg = dreg = 0;
        alt1 = alt2 = false;
        zf = sf = cf = stopped = false;
        color = 0;
        instructions = cycles = plots = 0;
        faulted = false;
        fault_reason = nullptr;
    }

    unsigned step() {
        if (faulted) return 0;
        if (stopped) { cycles += 32; return 32; }
        instruction_pc = r[15];
        uint8_t op = read8(r[15]++);
        if (faulted) return 0;

        unsigned cyc = 2;
        bool reset_prefix = true;
        auto set_zs = [&](uint16_t v) { zf = (v == 0); sf = (v & 0x8000u) != 0; };

        if (op >= 0x10 && op <= 0x1F) { // TO Rn
            dreg = op & 0x0Fu;
            reset_prefix = false;
        } else if (op >= 0x20 && op <= 0x2F) { // WITH Rn
            sreg = dreg = op & 0x0Fu;
            reset_prefix = false;
        } else if (op >= 0xB0 && op <= 0xBF) { // FROM Rn
            sreg = op & 0x0Fu;
            reset_prefix = false;
        } else if (op >= 0xA0 && op <= 0xAF) { // IBT Rn,#imm8 (sign-extended)
            int8_t v = static_cast<int8_t>(read8(r[15]++));
            r[op & 0x0Fu] = static_cast<uint16_t>(static_cast<int16_t>(v));
        } else if (op >= 0xF0 && op <= 0xFF) { // IWT Rn,#imm16
            uint8_t lo = read8(r[15]++);
            uint8_t hi = read8(r[15]++);
            r[op & 0x0Fu] = static_cast<uint16_t>(lo | (hi << 8));
            cyc = 3;
        } else if (op >= 0x30 && op <= 0x3B) { // STW (Rn)
            uint16_t a = r[op & 0x0Fu];
            write8(a, static_cast<uint8_t>(r[sreg] & 0xFF));
            if (!(byte_transfers && alt1)) write8(a + 1u, static_cast<uint8_t>(r[sreg] >> 8));
            cyc = 4;
        } else if (op >= 0x40 && op <= 0x4B) { // LDW (Rn)
            uint16_t a = r[op & 0x0Fu];
            uint8_t lo = read8(a);
            uint8_t hi = byte_transfers && alt1 ? 0 : read8(a + 1u);
            r[dreg] = static_cast<uint16_t>(lo | (hi << 8));
            set_zs(r[dreg]);
            cyc = 4;
        } else if (op >= 0x50 && op <= 0x5F) { // ADD Rn
            uint32_t s = static_cast<uint32_t>(r[sreg]) + r[op & 0x0Fu];
            r[dreg] = static_cast<uint16_t>(s);
            cf = (s > 0xFFFFu);
            set_zs(r[dreg]);
        } else if (op >= 0x60 && op <= 0x6F) { // SUB Rn
            uint16_t b = r[op & 0x0Fu];
            cf = (r[sreg] >= b);
            r[dreg] = static_cast<uint16_t>(r[sreg] - b);
            set_zs(r[dreg]);
        } else if (op >= 0x80 && op <= 0x8F) { // MULT Rn (signed 8x8 -> 16)
            int16_t res = static_cast<int16_t>(static_cast<int8_t>(r[sreg] & 0xFF)) *
                          static_cast<int16_t>(static_cast<int8_t>(r[op & 0x0Fu] & 0xFF));
            r[dreg] = static_cast<uint16_t>(res);
            set_zs(r[dreg]);
        } else if (op >= 0xD0 && op <= 0xDF) { // INC Rn
            r[op & 0x0Fu] = static_cast<uint16_t>(r[op & 0x0Fu] + 1u);
            set_zs(r[op & 0x0Fu]);
        } else if (op >= 0xE0 && op <= 0xEF) { // DEC Rn
            r[op & 0x0Fu] = static_cast<uint16_t>(r[op & 0x0Fu] - 1u);
            set_zs(r[op & 0x0Fu]);
        } else {
            switch (op) {
            case 0x00: stopped = true; break; // STOP
            case 0x01: break; // NOP
            case 0x05: { int8_t e = static_cast<int8_t>(read8(r[15]++)); r[15] = static_cast<uint16_t>(r[15] + e); break; } // BRA
            case 0x08: { int8_t e = static_cast<int8_t>(read8(r[15]++)); if (!zf) r[15] = static_cast<uint16_t>(r[15] + e); break; } // BNE
            case 0x09: { int8_t e = static_cast<int8_t>(read8(r[15]++)); if (zf) r[15] = static_cast<uint16_t>(r[15] + e); break; } // BEQ
            case 0x3C: // LOOP (dec R12; if != 0 jump to R13)
                r[12] = static_cast<uint16_t>(r[12] - 1u);
                set_zs(r[12]);
                if (!zf) r[15] = r[13];
                break;
            case 0x3D: alt1 = true; reset_prefix = false; break;
            case 0x3E: alt2 = true; reset_prefix = false; break;
            case 0x4E: color = static_cast<uint8_t>(r[sreg] & 0xFF); break; // COLOR
            case 0x4C: { // PLOT (write color to (R1, R2) inside Super FX 64x64 tile buffer at 0x1000, R1++)
                uint32_t off = 0x1000u + ((r[2] & 63u) * 64u) + (r[1] & 63u);
                write8(off, color);
                r[1] = static_cast<uint16_t>(r[1] + 1u);
                ++plots;
                break;
            }
            default:
                faulted = true;
                fault_reason = "unsupported_superfx_opcode";
                return 0;
            }
        }
        if (reset_prefix) { sreg = dreg = 0; alt1 = alt2 = false; }
        if (faulted) return 0;
        ++instructions;
        cycles += cyc;
        return cyc;
    }
};

// 2. Board-defined cartridge command interface. These operations cover the
// Sluice fixture only. They do not execute the original coprocessor firmware.
class CartridgeCoprocUnit {
public:
    enum class Kind { Svp, Dsp1, Cx4, Sdd1, Spc7110 };
    Kind kind = Kind::Svp;
    std::array<uint32_t, 16> regs{};
    uint64_t ops_executed = 0;
    uint64_t reg_writes = 0;

    void reset(Kind k) {
        kind = k;
        regs.fill(0);
        ops_executed = reg_writes = 0;
    }

    uint32_t read(uint32_t offset, uint8_t width) const {
        unsigned idx = (offset >> 2) & 0x0Fu;
        uint32_t v = regs[idx];
        if (width == 1) return (v >> ((offset & 3u) * 8u)) & 0xFFu;
        if (width == 2) return (v >> ((offset & 2u) * 8u)) & 0xFFFFu;
        return v;
    }

    bool write(uint32_t offset, uint32_t val, uint8_t width) {
        unsigned idx = (offset >> 2) & 0x0Fu;
        // Only a transfer that includes the opcode lane can strobe a command.
        // A big-endian bridge sends the high half of MOVE.L first.
        uint32_t cmd = offset == 0 ? (val & 0xFFu) : 0;
        if (cmd > 1 && !(cmd == 2 && kind == Kind::Dsp1)) return false;
        ++reg_writes;
        if (width == 1) {
            unsigned sh = (offset & 3u) * 8u;
            regs[idx] = (regs[idx] & ~(0xFFu << sh)) | ((val & 0xFFu) << sh);
        } else if (width == 2) {
            unsigned sh = (offset & 2u) * 8u;
            regs[idx] = (regs[idx] & ~(0xFFFFu << sh)) | ((val & 0xFFFFu) << sh);
        } else {
            regs[idx] = val;
        }
        if (cmd != 0) {
            execute_op(cmd);
            regs[0] = 0; // Ready
        }
        return true;
    }

    void execute_op(uint32_t cmd) {
        ++ops_executed;
        int32_t a = static_cast<int32_t>(regs[1]);
        int32_t b = static_cast<int32_t>(regs[2]);
        int32_t c = static_cast<int32_t>(regs[3]);
        switch (kind) {
        case Kind::Svp:
            // SVP SSP1601 3D polygon vertex rotation & perspective projection:
            // cmd=1: (x=regs[1], z=regs[2], cos=regs[3] Q12, sin=regs[4] Q12) -> x'=(x*cos-z*sin)>>12, z'=(x*sin+z*cos)>>12
            if (cmd == 1) {
                int32_t cs = c, sn = static_cast<int32_t>(regs[4]);
                // Both products fit int64_t. Combine their bit patterns modulo
                // 2^64 so even INT32_MIN * INT32_MIN twice is well-defined.
                auto product = [](int32_t x, int32_t y) {
                    return static_cast<uint64_t>(static_cast<int64_t>(x) * y);
                };
                regs[8] = static_cast<uint32_t>((product(a, cs) - product(b, sn)) >> 12);
                regs[9] = static_cast<uint32_t>((product(a, sn) + product(b, cs)) >> 12);
                regs[10] = 0x53565021u; // 'SVP!'
            }
            break;
        case Kind::Dsp1:
            // SNES NEC DSP-1: cmd=1 -> 16-bit Q15 SIN/COS from angle (0..65535); cmd=2 -> 3D Mode-7 dot product
            if (cmd == 1) {
                double rad = static_cast<double>(a & 0xFFFF) * (6.28318530717958647692 / 65536.0);
                regs[8] = static_cast<uint32_t>(static_cast<int32_t>(std::round(std::sin(rad) * 32767.0)));
                regs[9] = static_cast<uint32_t>(static_cast<int32_t>(std::round(std::cos(rad) * 32767.0)));
                regs[10] = 0x44535031u; // 'DSP1'
            } else {
                regs[8] = regs[1] * regs[2] + regs[3];
                regs[10] = 0x44535031u;
            }
            break;
        case Kind::Cx4:
            // SNES Capcom Cx4: 24-bit wireframe vector distance sqrt(x^2 + y^2 + z^2)
            regs[8] = static_cast<uint32_t>(std::round(std::sqrt(
                static_cast<double>(a) * a + static_cast<double>(b) * b + static_cast<double>(c) * c)));
            regs[10] = 0x43583421u; // 'CX4!'
            break;
        case Kind::Sdd1:
            // Legacy fixture seed transform. This is not S-DD1 decompression.
            regs[8] = ((regs[1] & 0xFFFFu) << 16) ^ ((regs[1] & 0xFFFFu) * 0x1001u);
            regs[10] = 0x53444431u; // 'SDD1'
            break;
        case Kind::Spc7110:
            // SNES Sharp SPC7110: 32-bit hardware multiply & divide
            regs[8] = regs[1] * regs[2];
            regs[9] = (b != 0) ? static_cast<uint32_t>(static_cast<int64_t>(a) / b) : 0u;
            regs[10] = 0x37313130u; // '7110'
            break;
        }
    }
};

// 3. Konami VRC6 NES Expansion Audio (2 variable-duty Pulse channels + iconic 14-step Sawtooth channel).
class Vrc6Audio {
public:
    struct Pulse { uint8_t ctrl = 0; uint16_t period = 0; bool on = false; double phase = 0.0; };
    Pulse p1, p2;
    uint8_t saw_rate = 0;
    uint16_t saw_period = 0;
    bool saw_on = false;
    double saw_phase = 0.0;
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        p1 = Pulse{}; p2 = Pulse{};
        saw_rate = 0; saw_period = 0; saw_on = false; saw_phase = 0.0;
        reg_writes = 0; pcm_acc = 0; stem_pcm.clear();
    }

    void write(uint16_t reg, uint8_t val) {
        ++reg_writes;
        switch (reg & 0x0Fu) {
        case 0: p1.ctrl = val; break;
        case 1: p1.period = static_cast<uint16_t>((p1.period & 0xF00u) | val); break;
        case 2: p1.period = static_cast<uint16_t>((p1.period & 0x0FFu) | ((val & 0x0Fu) << 8)); p1.on = (val & 0x80) != 0; break;
        case 4: p2.ctrl = val; break;
        case 5: p2.period = static_cast<uint16_t>((p2.period & 0xF00u) | val); break;
        case 6: p2.period = static_cast<uint16_t>((p2.period & 0x0FFu) | ((val & 0x0Fu) << 8)); p2.on = (val & 0x80) != 0; break;
        case 8: saw_rate = val & 0x3Fu; break;
        case 9: saw_period = static_cast<uint16_t>((saw_period & 0xF00u) | val); break;
        case 10: saw_period = static_cast<uint16_t>((saw_period & 0x0FFu) | ((val & 0x0Fu) << 8)); saw_on = (val & 0x80) != 0; break;
        default: break;
        }
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        int32_t acc = 0;
        auto run_p = [&](Pulse &p) {
            if (!p.on || (p.ctrl & 0x0F) == 0) return;
            double hz = 111860.0 / static_cast<double>(p.period + 1u);
            double duty = static_cast<double>(((p.ctrl >> 4) & 7u) + 1u) / 16.0;
            int32_t amp = static_cast<int32_t>(p.ctrl & 0x0F) * 95;
            acc += (p.phase < duty) ? amp : -amp;
            p.phase += hz / sample_rate;
            p.phase -= std::floor(p.phase);
        };
        run_p(p1);
        run_p(p2);
        if (saw_on && saw_rate > 0) {
            double hz = 127840.0 / static_cast<double>(saw_period + 1u);
            double amp = static_cast<double>(saw_rate) * 32.0;
            acc += static_cast<int32_t>((saw_phase * 2.0 - 1.0) * amp);
            saw_phase += hz / sample_rate;
            saw_phase -= std::floor(saw_phase);
        }
        return muted ? 0 : static_cast<int16_t>(acc);
    }

    void tick(unsigned cyc, uint64_t clock_hz = 1789773, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cyc) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(step_sample(static_cast<double>(out_rate)));
        }
    }
};

// 4. Yamaha YM2413 OPLL FM Expansion Synth (powers BOTH NES Konami VRC7 6-ch FM & Master System FM Sound Unit 9-ch FM!).
class OpllYm2413Audio {
public:
    struct Ch { uint16_t fnum = 0; uint8_t block = 0; uint8_t inst = 0; uint8_t vol = 15; bool key_on = false; double phase = 0.0; };
    std::array<Ch, 9> ch{};
    uint8_t addr_latch = 0;
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() { for (auto &c : ch) c = Ch{}; addr_latch = 0; reg_writes = 0; pcm_acc = 0; stem_pcm.clear(); }

    void write(uint8_t port, uint8_t val) {
        if ((port & 1) == 0) { addr_latch = val; return; }
        ++reg_writes;
        uint8_t r = addr_latch;
        if (r >= 0x10 && r <= 0x18) {
            unsigned ci = r - 0x10;
            ch[ci].fnum = static_cast<uint16_t>((ch[ci].fnum & 0x100u) | val);
        } else if (r >= 0x20 && r <= 0x28) {
            unsigned ci = r - 0x20;
            ch[ci].fnum = static_cast<uint16_t>((ch[ci].fnum & 0x0FFu) | ((val & 1u) << 8));
            ch[ci].block = (val >> 1) & 7u;
            ch[ci].key_on = (val & 0x10) != 0;
        } else if (r >= 0x30 && r <= 0x38) {
            unsigned ci = r - 0x30;
            ch[ci].inst = (val >> 4) & 0x0Fu;
            ch[ci].vol = val & 0x0Fu; // 0=loudest, 15=silent
        }
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        constexpr double kTwoPi = 6.28318530717958647692;
        double acc = 0.0;
        for (auto &c : ch) {
            if (!c.key_on || c.vol >= 15) continue;
            // OPLL frequency: f = fnum * 49716 / 2^(19 - block)
            double hz = static_cast<double>(c.fnum ? c.fnum : 256) * 49716.0 / static_cast<double>(1u << (19 - (c.block & 7)));
            double amp = static_cast<double>(15 - c.vol) * 120.0;
            double mod_idx = 0.8 + 0.12 * static_cast<double>(c.inst);
            acc += std::sin(c.phase + mod_idx * std::sin(c.phase * 2.0)) * amp;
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

// 5. Atari 2600 Pitfall II DPC (David Crane Display Processor Chip) 3-channel square music synth.
class DpcPitfallAudio {
public:
    std::array<uint8_t, 3> freq{};
    std::array<double, 3> phase{};
    uint8_t enable_mask = 0;
    uint64_t reg_writes = 0;
    bool muted = false;
    uint64_t pcm_acc = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() { freq.fill(0); phase.fill(0.0); enable_mask = 0; reg_writes = 0; pcm_acc = 0; stem_pcm.clear(); }

    void write(uint8_t reg, uint8_t val) {
        ++reg_writes;
        reg &= 7u;
        if (reg < 3) freq[reg] = val;
        else if (reg == 3) enable_mask = val & 7u;
    }

    int16_t step_sample(double sample_rate = 44100.0) {
        int32_t acc = 0;
        for (int i = 0; i < 3; ++i) {
            if (!(enable_mask & (1u << i))) continue;
            double hz = 20000.0 / static_cast<double>(freq[static_cast<size_t>(i)] + 1u);
            acc += (phase[static_cast<size_t>(i)] < 0.5) ? 620 : -620;
            phase[static_cast<size_t>(i)] += hz / sample_rate;
            if (phase[static_cast<size_t>(i)] >= 1.0) phase[static_cast<size_t>(i)] -= 1.0;
        }
        return muted ? 0 : static_cast<int16_t>(acc);
    }

    void tick(unsigned cyc, uint64_t clock_hz = 1193182, uint64_t out_rate = 44100) {
        pcm_acc += static_cast<uint64_t>(cyc) * out_rate;
        while (pcm_acc >= clock_hz) {
            pcm_acc -= clock_hz;
            if (stem_pcm.size() < stem_limit) stem_pcm.push_back(step_sample(static_cast<double>(out_rate)));
        }
    }
};

} // namespace boothush::board
