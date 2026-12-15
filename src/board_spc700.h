#pragma once

#include "board_memory.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace boothush::board {

// Standalone Sony S-DSP (8-voice 32 kHz BRR/PCM synthesizer with FIR echo) backed by board ARAM.
class SnesDsp {
public:
    // Keep DSP traffic separate from the SPC700's existing CPU counters.
    ByteFootprint *activity = nullptr;
    uint64_t aram_reads = 0, aram_writes = 0;

    void observe_read(uint16_t address, unsigned length) {
        if (!activity) return;
        ++aram_reads;
        const auto first = std::min(length, 65536u - address);
        activity->read(address, first);
        if (length > first) activity->read(0, length - first);
    }

    static constexpr uint32_t kNativeRate = 32000;

    std::array<uint8_t, 128> regs{};
    struct Voice {
        bool active = false;
        uint16_t brr_addr = 0;
        uint32_t pitch_acc = 0;
        uint8_t sample_idx = 0;
        int16_t prev1 = 0;
        int16_t prev2 = 0;
        std::array<int16_t, 16> block{};
        bool block_end = false;
        bool block_loop = false;
        int32_t env = 0; // 0..2047
    };
    std::array<Voice, 8> voices{};
    uint32_t echo_pos = 0;
    uint64_t reg_writes = 0;
    uint64_t kon_events = 0;
    bool muted = false;
    uint64_t dsp_acc = 0;
    uint64_t pcm_acc = 0;
    int16_t last_sample = 0;
    std::vector<int16_t> stem_pcm;
    uint32_t stem_limit = 44100 * 15;

    void reset() {
        regs.fill(0);
        for (auto &v : voices) v = Voice{};
        echo_pos = 0;
        reg_writes = 0;
        kon_events = 0;
        dsp_acc = 0;
        pcm_acc = 0;
        last_sample = 0;
        stem_pcm.clear();
    }

    static int16_t clamp16(int32_t v) {
        if (v > 32767) return 32767;
        if (v < -32768) return -32768;
        return static_cast<int16_t>(v);
    }

    void decode_brr_block(Voice &v, const uint8_t *aram) {
        observe_read(v.brr_addr, 9);
        uint8_t hdr = aram[v.brr_addr & 0xFFFF];
        uint8_t shift = static_cast<uint8_t>(hdr >> 4);
        uint8_t filter = static_cast<uint8_t>((hdr >> 2) & 3);
        v.block_loop = (hdr & 2) != 0;
        v.block_end = (hdr & 1) != 0;
        for (int i = 0; i < 16; ++i) {
            uint8_t b = aram[(v.brr_addr + 1 + (i >> 1)) & 0xFFFF];
            int32_t nib = (i & 1) ? (b & 0x0F) : (b >> 4);
            if (nib >= 8) nib -= 16;
            int32_t s = (shift <= 12) ? ((nib * (1 << shift)) >> 1) : ((nib < 0) ? -2048 : 0);
            int32_t p1 = v.prev1;
            int32_t p2 = v.prev2;
            switch (filter) {
            case 0: break;
            case 1: s += p1 + ((-p1) >> 4); break;
            case 2: s += (p1 * 2) + ((-3 * p1) >> 5) - p2 + (p2 >> 4); break;
            case 3: s += (p1 * 2) + ((-13 * p1) >> 6) - p2 + ((3 * p2) >> 4); break;
            }
            s = clamp16(s);
            v.block[static_cast<size_t>(i)] = static_cast<int16_t>(s);
            v.prev2 = v.prev1;
            v.prev1 = static_cast<int16_t>(s);
        }
        v.sample_idx = 0;
    }

    void write_reg(uint8_t addr, uint8_t val, const uint8_t *aram) {
        addr &= 0x7F;
        regs[addr] = val;
        ++reg_writes;
        if (addr == 0x4C && val != 0 && aram != nullptr) { // KON
            uint16_t dir_base = static_cast<uint16_t>(regs[0x5D]) << 8;
            for (int i = 0; i < 8; ++i) {
                if ((val & (1u << i)) == 0) continue;
                ++kon_events;
                Voice &v = voices[static_cast<size_t>(i)];
                uint8_t srcn = regs[static_cast<size_t>(i * 16 + 4)];
                uint16_t entry = static_cast<uint16_t>(dir_base + static_cast<uint16_t>(srcn) * 4);
                observe_read(entry, 2);
                v.brr_addr = static_cast<uint16_t>(aram[entry & 0xFFFF] | (static_cast<uint16_t>(aram[(entry + 1) & 0xFFFF]) << 8));
                v.pitch_acc = 0;
                v.prev1 = v.prev2 = 0;
                v.active = true;
                v.env = 2047;
                decode_brr_block(v, aram);
            }
        } else if (addr == 0x5C && val != 0) { // KOF
            for (int i = 0; i < 8; ++i) {
                if (val & (1u << i)) voices[static_cast<size_t>(i)].active = false;
            }
        }
    }

    uint8_t read_reg(uint8_t addr) const {
        return regs[addr & 0x7F];
    }

    int16_t step_native_sample(uint8_t *aram) {
        if (!aram) return 0;
        int32_t mix = 0;
        int32_t echo_in = 0;
        uint16_t dir_base = static_cast<uint16_t>(regs[0x5D]) << 8;
        uint8_t eon = regs[0x4D];
        for (int i = 0; i < 8; ++i) {
            Voice &v = voices[static_cast<size_t>(i)];
            if (!v.active) continue;
            int16_t s = v.block[v.sample_idx];
            int8_t voll = static_cast<int8_t>(regs[static_cast<size_t>(i * 16 + 0)]);
            int8_t volr = static_cast<int8_t>(regs[static_cast<size_t>(i * 16 + 1)]);
            int32_t vol = (static_cast<int32_t>(voll) + static_cast<int32_t>(volr)) / 2;
            // A full-scale sample at -128 volume and full envelope can exceed int32.
            int32_t voice_out = static_cast<int32_t>((static_cast<int64_t>(s) * vol * v.env) >> 18);
            mix += voice_out;
            if (eon & (1u << i)) echo_in += voice_out;

            // Advance pitch
            uint16_t pitch = static_cast<uint16_t>(regs[static_cast<size_t>(i * 16 + 2)] |
                                                   ((regs[static_cast<size_t>(i * 16 + 3)] & 0x3F) << 8));
            v.pitch_acc += pitch;
            while (v.pitch_acc >= 0x1000) {
                v.pitch_acc -= 0x1000;
                ++v.sample_idx;
                if (v.sample_idx >= 16) {
                    if (v.block_end) {
                        if (v.block_loop) {
                            uint8_t srcn = regs[static_cast<size_t>(i * 16 + 4)];
                            uint16_t entry = static_cast<uint16_t>(dir_base + static_cast<uint16_t>(srcn) * 4 + 2);
                            observe_read(entry, 2);
                            v.brr_addr = static_cast<uint16_t>(aram[entry & 0xFFFF] |
                                                               (static_cast<uint16_t>(aram[(entry + 1) & 0xFFFF]) << 8));
                            decode_brr_block(v, aram);
                        } else {
                            v.active = false;
                            break;
                        }
                    } else {
                        v.brr_addr = static_cast<uint16_t>(v.brr_addr + 9);
                        decode_brr_block(v, aram);
                    }
                }
            }
            // Gentle exponential decay if GAIN/ADSR active
            if (v.env > 8) v.env -= 1;
        }

        // Main volume scaling
        int8_t mvoll = static_cast<int8_t>(regs[0x0C]);
        int8_t mvolr = static_cast<int8_t>(regs[0x1C]);
        int32_t mvol = (static_cast<int32_t>(mvoll) + static_cast<int32_t>(mvolr)) / 2;
        int32_t out = (mix * mvol) >> 7;

        // Simple ARAM-backed echo ring when EDL > 0 and EVOL != 0
        uint8_t edl = regs[0x7D] & 0x0F;
        int8_t evol = static_cast<int8_t>(regs[0x2C]);
        if (edl > 0 && evol != 0) {
            uint32_t echo_bytes = static_cast<uint32_t>(edl) * 2048;
            uint16_t esa = static_cast<uint16_t>(regs[0x6D]) << 8;
            uint16_t addr = static_cast<uint16_t>(esa + (echo_pos % echo_bytes));
            observe_read(addr, 2);
            int16_t delayed = static_cast<int16_t>(aram[addr] | (static_cast<uint16_t>(aram[(addr + 1) & 0xFFFF]) << 8));
            int8_t efb = static_cast<int8_t>(regs[0x0D]);
            int16_t fb_val = clamp16(echo_in + ((static_cast<int32_t>(delayed) * efb) >> 7));
            if (!(regs[0x6C] & 0x20)) { // FLG echo write disable
                if (activity) {
                    ++aram_writes;
                    activity->mark(addr, 2);
                }
                aram[addr] = static_cast<uint8_t>(fb_val & 0xFF);
                aram[(addr + 1) & 0xFFFF] = static_cast<uint8_t>((fb_val >> 8) & 0xFF);
            }
            echo_pos = (echo_pos + 2) % echo_bytes;
            out += (static_cast<int32_t>(delayed) * evol) >> 7;
        }

        last_sample = (muted || (regs[0x6C] & 0x40)) ? 0 : clamp16(out);
        return last_sample;
    }

    void tick(unsigned spc_cycles, uint8_t *aram, uint64_t spc_clock_hz = 1024000, uint64_t out_rate = 44100) {
        dsp_acc += static_cast<uint64_t>(spc_cycles) * kNativeRate;
        while (dsp_acc >= spc_clock_hz) {
            dsp_acc -= spc_clock_hz;
            step_native_sample(aram);
        }
        pcm_acc += static_cast<uint64_t>(spc_cycles) * out_rate;
        while (pcm_acc >= spc_clock_hz) {
            pcm_acc -= spc_clock_hz;
            if (stem_pcm.size() < stem_limit) {
                stem_pcm.push_back(muted ? 0 : last_sample);
            }
        }
    }
};

// Standalone Sony SPC700 audio CPU backed by board's 64 KiB ARAM + opposite-direction CPUIO0..3 latches.
class Spc700Cpu {
public:
    static constexpr uint8_t FLAG_C = 0x01;
    static constexpr uint8_t FLAG_Z = 0x02;
    static constexpr uint8_t FLAG_I = 0x04;
    static constexpr uint8_t FLAG_H = 0x08;
    static constexpr uint8_t FLAG_B = 0x10;
    static constexpr uint8_t FLAG_P = 0x20;
    static constexpr uint8_t FLAG_V = 0x40;
    static constexpr uint8_t FLAG_N = 0x80;

    uint16_t pc = 0x0200;
    uint16_t instruction_pc = 0x0200;
    uint8_t a = 0, x = 0, y = 0, sp = 0xEF, psw = 0x02;
    uint8_t dsp_addr = 0;
    // Genuine opposite-direction port latches: host writes host_to_spc, SPC reads it; SPC writes spc_to_host, host reads it!
    std::array<uint8_t, 4> host_to_spc{};
    std::array<uint8_t, 4> spc_to_host{};
    uint64_t host_port_writes = 0;
    uint64_t host_port_reads = 0;
    uint64_t spc_port_reads = 0;
    uint64_t spc_port_writes = 0;
    uint64_t instructions = 0;
    uint64_t cycles = 0;
    bool sleeping = false;
    bool faulted = false;
    const char *fault_reason = nullptr;
    uint8_t fault_opcode = 0;

    uint64_t store_count = 0;
    uint64_t aram_reads = 0;
    uint64_t aram_writes = 0;
    uint16_t aram_max_written = 0;
    uint8_t *aram = nullptr; // Points directly to board's snes.aram_64k (no duplicate store!)
    SnesDsp dsp;

    void reset(uint8_t *aram_ptr, uint16_t entry_pc = 0x0200) {
        aram = aram_ptr;
        a = x = y = 0;
        sp = 0xEF;
        psw = 0x02;
        dsp_addr = 0;
        host_to_spc.fill(0);
        spc_to_host.fill(0);
        host_port_writes = host_port_reads = spc_port_reads = spc_port_writes = 0;
        store_count = aram_reads = aram_writes = 0;
        aram_max_written = 0;
        instructions = cycles = 0;
        sleeping = false;
        faulted = false;
        fault_reason = nullptr;
        fault_opcode = 0;
        dsp.reset();
        if (aram) {
            if (dsp.activity) dsp.activity->read(0xfffe, 2);
            uint16_t vec = static_cast<uint16_t>(aram[0xFFFE] | (static_cast<uint16_t>(aram[0xFFFF]) << 8));
            pc = vec != 0 ? vec : entry_pc;
        } else {
            pc = entry_pc;
        }
    }

    // Host (e.g. 68000 across odd-byte-lane bridge) interface
    void host_write_port(unsigned port, uint8_t val) {
        host_to_spc[port & 3] = val;
        ++host_port_writes;
    }
    uint8_t host_read_port(unsigned port) {
        ++host_port_reads;
        return spc_to_host[port & 3];
    }

    uint8_t rd(uint16_t addr) {
        if (addr == 0x00F2) return dsp_addr;
        if (addr == 0x00F3) return dsp.read_reg(dsp_addr);
        if (addr >= 0x00F4 && addr <= 0x00F7) {
            ++spc_port_reads;
            return host_to_spc[addr - 0x00F4];
        }
        if (aram) {
            ++aram_reads;
            if (dsp.activity) dsp.activity->read(addr, 1);
        }
        return aram ? aram[addr] : 0;
    }

    void wr(uint16_t addr, uint8_t val) {
        ++store_count;
        if (addr == 0x00F2) {
            dsp_addr = val;
            return;
        }
        if (addr == 0x00F3) {
            dsp.write_reg(dsp_addr, val, aram);
            return;
        }
        if (addr >= 0x00F4 && addr <= 0x00F7) {
            ++spc_port_writes;
            spc_to_host[addr - 0x00F4] = val;
            return;
        }
        if (aram) {
            aram[addr] = val;
            ++aram_writes;
            if (dsp.activity) dsp.activity->mark(addr, 1);
            if (addr > aram_max_written) aram_max_written = addr;
        }
    }

    unsigned step() {
        if (faulted || !aram) return 0;
        if (sleeping) {
            cycles += 2;
            dsp.tick(2, aram);
            return 2;
        }
        instruction_pc = pc;
        uint8_t op = fetch8();
        fault_opcode = op;
        unsigned c = 2;

        auto dp_addr = [&](uint8_t d) -> uint16_t { return static_cast<uint16_t>(((psw & FLAG_P) ? 0x0100 : 0) | d); };
        auto nz = [&](uint8_t v) {
            psw = static_cast<uint8_t>((psw & ~(FLAG_N | FLAG_Z)) | (v & 0x80) | (v == 0 ? FLAG_Z : 0));
        };
        auto cmp = [&](uint8_t lhs, uint8_t rhs) {
            psw = static_cast<uint8_t>((psw & ~FLAG_C) | (lhs >= rhs ? FLAG_C : 0));
            nz(static_cast<uint8_t>(lhs - rhs));
        };
        auto adc = [&](uint8_t operand) {
            // SBC uses the complemented operand. C and H then indicate no borrow.
            unsigned sum = a + operand + (psw & FLAG_C);
            psw = static_cast<uint8_t>((psw & ~(FLAG_C | FLAG_H | FLAG_V)) |
                (sum > 0xFF ? FLAG_C : 0) |
                ((a ^ operand ^ sum) & 0x10 ? FLAG_H : 0) |
                (~(a ^ operand) & (a ^ sum) & 0x80 ? FLAG_V : 0));
            a = static_cast<uint8_t>(sum);
            nz(a);
        };
        auto branch = [&](bool cond) {
            int8_t rel = static_cast<int8_t>(fetch8());
            if (cond) {
                pc = static_cast<uint16_t>(pc + rel);
                c += 2;
            }
        };

        switch (op) {
        case 0x00: c = 2; break; // NOP
        case 0xEF: sleeping = true; c = 3; break; // SLEEP
        case 0xFF: sleeping = true; c = 3; break; // STOP
        case 0x20: psw &= static_cast<uint8_t>(~FLAG_P); c = 2; break; // CLRP
        case 0x40: psw |= FLAG_P; c = 2; break; // SETP
        case 0x60: psw &= static_cast<uint8_t>(~FLAG_C); c = 2; break; // CLRC
        case 0x80: psw |= FLAG_C; c = 2; break; // SETC
        // MOV immediate
        case 0xE8: a = fetch8(); nz(a); c = 2; break; // MOV A,#imm
        case 0xCD: x = fetch8(); nz(x); c = 2; break; // MOV X,#imm
        case 0x8D: y = fetch8(); nz(y); c = 2; break; // MOV Y,#imm
        case 0x8F: { uint8_t imm = fetch8(); uint8_t d = fetch8(); wr(dp_addr(d), imm); c = 5; break; } // MOV dp,#imm
        // MOV direct page loads/stores
        case 0xE4: a = rd(dp_addr(fetch8())); nz(a); c = 3; break; // MOV A,dp
        case 0xF4: a = rd(dp_addr(static_cast<uint8_t>(fetch8() + x))); nz(a); c = 4; break; // MOV A,dp+X
        case 0xE5: a = rd(fetch16()); nz(a); c = 4; break; // MOV A,!abs
        case 0xF5: a = rd(static_cast<uint16_t>(fetch16() + x)); nz(a); c = 5; break; // MOV A,!abs+X
        case 0xF6: a = rd(static_cast<uint16_t>(fetch16() + y)); nz(a); c = 5; break; // MOV A,!abs+Y
        case 0xE6: a = rd(dp_addr(x)); nz(a); c = 3; break; // MOV A,(X)
        case 0xBF: a = rd(dp_addr(x++)); nz(a); c = 4; break; // MOV A,(X)+
        case 0xF8: x = rd(dp_addr(fetch8())); nz(x); c = 3; break; // MOV X,dp
        case 0xEB: y = rd(dp_addr(fetch8())); nz(y); c = 3; break; // MOV Y,dp
        case 0xC4: wr(dp_addr(fetch8()), a); c = 4; break; // MOV dp,A
        case 0xD4: wr(dp_addr(static_cast<uint8_t>(fetch8() + x)), a); c = 5; break; // MOV dp+X,A
        case 0xC5: wr(fetch16(), a); c = 5; break; // MOV !abs,A
        case 0xD5: wr(static_cast<uint16_t>(fetch16() + x), a); c = 6; break; // MOV !abs+X,A
        case 0xD6: wr(static_cast<uint16_t>(fetch16() + y), a); c = 6; break; // MOV !abs+Y,A
        case 0xC6: wr(dp_addr(x), a); c = 4; break; // MOV (X),A
        case 0xAF: wr(dp_addr(x++), a); c = 4; break; // MOV (X)+,A
        case 0xD8: wr(dp_addr(fetch8()), x); c = 4; break; // MOV dp,X
        case 0xCB: wr(dp_addr(fetch8()), y); c = 4; break; // MOV dp,Y
        case 0xFA: { uint8_t src = fetch8(); uint8_t dst = fetch8(); wr(dp_addr(dst), rd(dp_addr(src))); c = 5; break; } // MOV dp,dp
        // Register transfers
        case 0x7D: a = x; nz(a); c = 2; break; // MOV A,X
        case 0xDD: a = y; nz(a); c = 2; break; // MOV A,Y
        case 0x5D: x = a; nz(x); c = 2; break; // MOV X,A
        case 0xFD: y = a; nz(y); c = 2; break; // MOV Y,A
        case 0x9D: x = sp; nz(x); c = 2; break; // MOV X,SP
        case 0xBD: sp = x; c = 2; break; // MOV SP,X
        // Arithmetic / Logic
        case 0x88: adc(fetch8()); c = 2; break; // ADC A,#imm
        case 0x84: adc(rd(dp_addr(fetch8()))); c = 3; break; // ADC A,dp
        case 0xA8: adc(static_cast<uint8_t>(~fetch8())); c = 2; break; // SBC A,#imm
        case 0xA4: adc(static_cast<uint8_t>(~rd(dp_addr(fetch8())))); c = 3; break; // SBC A,dp
        case 0x28: a &= fetch8(); nz(a); c = 2; break; // AND A,#imm
        case 0x08: a |= fetch8(); nz(a); c = 2; break; // OR A,#imm
        case 0x48: a ^= fetch8(); nz(a); c = 2; break; // EOR A,#imm
        case 0x68: cmp(a, fetch8()); c = 2; break; // CMP A,#imm
        case 0x64: cmp(a, rd(dp_addr(fetch8()))); c = 3; break; // CMP A,dp
        case 0xC8: cmp(x, fetch8()); c = 2; break; // CMP X,#imm
        case 0xAD: cmp(y, fetch8()); c = 2; break; // CMP Y,#imm
        case 0x78: { uint8_t imm = fetch8(); uint8_t d = fetch8(); cmp(rd(dp_addr(d)), imm); c = 5; break; } // CMP dp,#imm
        // INC/DEC
        case 0xBC: nz(++a); c = 2; break; // INC A
        case 0x9C: nz(--a); c = 2; break; // DEC A
        case 0x3D: nz(++x); c = 2; break; // INC X
        case 0x1D: nz(--x); c = 2; break; // DEC X
        case 0xFC: nz(++y); c = 2; break; // INC Y
        case 0xDC: nz(--y); c = 2; break; // DEC Y
        case 0xAB: { uint16_t ad = dp_addr(fetch8()); uint8_t v = static_cast<uint8_t>(rd(ad) + 1); wr(ad, v); nz(v); c = 4; break; } // INC dp
        case 0x8B: { uint16_t ad = dp_addr(fetch8()); uint8_t v = static_cast<uint8_t>(rd(ad) - 1); wr(ad, v); nz(v); c = 4; break; } // DEC dp
        // Branches & Jumps & Calls
        case 0x2F: c = 2; branch(true); break; // BRA, 4 cycles total
        case 0x70: c = 2; branch((psw & FLAG_V) != 0); break; // BVS
        case 0x50: c = 2; branch((psw & FLAG_V) == 0); break; // BVC
        case 0xF0: c = 2; branch((psw & FLAG_Z) != 0); break; // BEQ
        case 0xD0: c = 2; branch((psw & FLAG_Z) == 0); break; // BNE
        case 0xB0: c = 2; branch((psw & FLAG_C) != 0); break; // BCS
        case 0x90: c = 2; branch((psw & FLAG_C) == 0); break; // BCC
        case 0x30: c = 2; branch((psw & FLAG_N) != 0); break; // BMI
        case 0x10: c = 2; branch((psw & FLAG_N) == 0); break; // BPL
        case 0xFE: c = 4; --y; branch(y != 0); break; // DBNZ Y,rel
        case 0x2E: { uint8_t d = fetch8(); c = 5; branch(a != rd(dp_addr(d))); break; } // CBNE dp,rel
        case 0x5F: pc = fetch16(); c = 3; break; // JMP !abs
        case 0x3F: { uint16_t dst = fetch16(); push(static_cast<uint8_t>(pc >> 8)); push(static_cast<uint8_t>(pc & 0xFF)); pc = dst; c = 8; break; } // CALL !abs
        case 0x6F: { uint8_t lo = pop(), hi = pop(); pc = static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo); c = 5; break; } // RET
        case 0x2D: push(a); c = 4; break;
        case 0x4D: push(x); c = 4; break;
        case 0x6D: push(y); c = 4; break;
        case 0x0D: push(psw); c = 4; break;
        case 0x8E: psw = pop(); c = 4; break;
        case 0xAE: a = pop(); c = 4; break;
        case 0xCE: x = pop(); c = 4; break;
        case 0xEE: y = pop(); c = 4; break;
        default:
            faulted = true;
            fault_reason = "unsupported_spc700_opcode";
            pc = instruction_pc;
            return 0;
        }
        ++instructions;
        cycles += c;
        dsp.tick(c, aram);
        return c;
    }

private:
    uint8_t fetch8() { return rd(pc++); }
    uint16_t fetch16() {
        uint8_t lo = fetch8();
        uint8_t hi = fetch8();
        return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }
    void push(uint8_t v) { wr(static_cast<uint16_t>(0x0100 | sp--), v); }
    uint8_t pop() { return rd(static_cast<uint16_t>(0x0100 | ++sp)); }
};

} // namespace boothush::board
