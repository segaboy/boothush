#pragma once

#include <array>
#include <cstdint>
#include <functional>

namespace boothush::board {

// Standalone Hitachi SH-4 (HD6417750) 32-bit RISC CPU core for Dreamcast on IDEA-0002 custom boards.
// Supports 32-bit bus callbacks, branch delay slots, hardware reset hold/release
// by the 68000 boot coordinator, and a modeled TMU0 free-running cycle counter for Sys_FloatTime.
class CpuSh4 {
public:
    using Read8Fn = std::function<uint8_t(uint32_t)>;
    using Read16Fn = std::function<uint16_t(uint32_t)>;
    using Read32Fn = std::function<uint32_t(uint32_t)>;
    using Write8Fn = std::function<void(uint32_t, uint8_t)>;
    using Write16Fn = std::function<void(uint32_t, uint16_t)>;
    using Write32Fn = std::function<void(uint32_t, uint32_t)>;

    std::array<uint32_t, 16> r{};
    uint32_t pc = 0x0C000000;
    uint32_t instruction_pc = 0x0C000000;
    uint32_t pr = 0;
    uint32_t gbr = 0;
    uint32_t mach = 0;
    uint32_t macl = 0;
    uint32_t sr = 0x700000F0; // bit0 = T flag
    bool reset_held = true;   // Held in reset until boot coordinator releases SH-4!
    bool in_delay_slot = false;
    bool sh2_mode = false;
    uint32_t delay_target = 0;
    unsigned standby_cycles = 64; // board-programmed sleep interval
    uint64_t instructions = 0;
    uint64_t cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;
    uint16_t fault_opcode = 0;

    Read8Fn read8;
    Read16Fn read16;
    Read32Fn read32;
    Write8Fn write8;
    Write16Fn write16;
    Write32Fn write32;

    void reset(uint32_t entry_pc = 0x0C000000, uint32_t init_sp = 0x0CFFF000,
               bool hold_in_reset = true, bool sh2 = false) {
        r.fill(0);
        r[15] = init_sp;
        pc = entry_pc;
        instruction_pc = entry_pc;
        pr = gbr = mach = macl = 0;
        sr = 0x700000F0;
        reset_held = hold_in_reset;
        sh2_mode = sh2;
        in_delay_slot = false;
        delay_target = 0;
        instructions = 0;
        cycles = 0;
        faulted = false;
        fault_reason = nullptr;
        fault_opcode = 0;
    }

    void release_reset(uint32_t entry_pc, uint32_t init_sp) {
        if (entry_pc != 0) pc = entry_pc;
        if (init_sp != 0) r[15] = init_sp;
        reset_held = false;
    }

    bool get_t() const { return (sr & 1u) != 0; }
    void set_t(bool t) { sr = t ? (sr | 1u) : (sr & ~1u); }

    unsigned step() {
        if (faulted) return 0;
        if (reset_held) {
            cycles += 4;
            return 4;
        }
        instruction_pc = pc;
        uint16_t op = read16(pc);
        fault_opcode = op;
        if (faulted) return 0;

        bool was_delay = in_delay_slot;
        uint32_t next_pc = pc + 2;
        uint32_t taken_target = delay_target;
        bool schedule_delay = false;
        uint32_t new_delay_target = 0;
        bool direct_branch = false;
        uint32_t direct_target = 0;

        uint32_t n = (op >> 8) & 0x0F;
        uint32_t m = (op >> 4) & 0x0F;
        uint32_t d4 = op & 0x0F;
        uint32_t d8 = op & 0xFF;
        int32_t s8 = static_cast<int8_t>(d8);
        int32_t s12 = (op & 0x800) ? static_cast<int32_t>(op | 0xFFFFF000u) : static_cast<int32_t>(op & 0x0FFFu);

        // Renesas SH-4 Software Manual, Slot Illegal Instruction Exception.
        // Stop before a second control transfer can overwrite PR or touch the bus.
        if (was_delay) {
            const bool branch = (op & 0xe000) == 0xa000 || (op & 0xf900) == 0x8900 ||
                                (op & 0xf0df) == 0x0003 || (op & 0xf0df) == 0x400b ||
                                op == 0x000b || op == 0x002b;
            const bool literal = (op & 0xb000) == 0x9000 || (op & 0xff00) == 0xc700;
            if (branch || (!sh2_mode && literal)) {
                faulted = true;
                fault_reason = sh2_mode ? "sh2_illegal_delay_slot" : "sh4_illegal_delay_slot";
                return 0;
            }
        }

        bool is_sleep = false;
        switch (op >> 12) {
        case 0x0:
            if (op == 0x0009) { /* NOP */ }
            else if (op == 0x001B) { is_sleep = true; } // SLEEP (low-power standby wait)
            else if (op == 0x000B) { schedule_delay = true; new_delay_target = pr; } // RTS
            else if (op == 0x0008) { set_t(false); } // CLRT
            else if (op == 0x0018) { set_t(true); }  // SETT
            else if ((op & 0x00FF) == 0x000A) { r[n] = mach; } // STS MACH,Rn
            else if ((op & 0x00FF) == 0x001A) { r[n] = macl; } // STS MACL,Rn
            else if ((op & 0x00FF) == 0x002A) { r[n] = pr; }   // STS PR,Rn
            else if ((op & 0x00FF) == 0x0029) { r[n] = get_t() ? 1u : 0u; } // MOVT Rn
            else if ((op & 0x00FF) == 0x0003) { pr = pc + 4; schedule_delay = true; new_delay_target = pc + 4 + r[n]; } // BSRF Rn
            else if ((op & 0x00FF) == 0x0023) { schedule_delay = true; new_delay_target = pc + 4 + r[n]; } // BRAF Rn
            else if ((op & 0x000F) == 0x0004) { write8(r[0] + r[n], static_cast<uint8_t>(r[m])); } // MOV.B Rm,@(R0,Rn)
            else if ((op & 0x000F) == 0x0005) { write16(r[0] + r[n], static_cast<uint16_t>(r[m])); } // MOV.W Rm,@(R0,Rn)
            else if ((op & 0x000F) == 0x0006) { write32(r[0] + r[n], r[m]); } // MOV.L Rm,@(R0,Rn)
            else if ((op & 0x000F) == 0x0007) { macl = r[n] * r[m]; } // MUL.L Rm,Rn
            else if ((op & 0x000F) == 0x000C) { r[n] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(read8(r[0] + r[m])))); } // MOV.B @(R0,Rm),Rn
            else if ((op & 0x000F) == 0x000D) { r[n] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(read16(r[0] + r[m])))); } // MOV.W @(R0,Rm),Rn
            else if ((op & 0x000F) == 0x000E) { r[n] = read32(r[0] + r[m]); } // MOV.L @(R0,Rm),Rn
            else { faulted = true; fault_reason = "unsupported_sh4_opcode_0"; }
            break;

        case 0x1: // MOV.L Rm,@(disp*4,Rn)
            write32(r[n] + d4 * 4, r[m]);
            break;

        case 0x2:
            switch (d4) {
            case 0x0: write8(r[n], static_cast<uint8_t>(r[m])); break;
            case 0x1: write16(r[n], static_cast<uint16_t>(r[m])); break;
            case 0x2: write32(r[n], r[m]); break;
            case 0x4: r[n] -= 1; write8(r[n], static_cast<uint8_t>(r[m])); break;
            case 0x5: r[n] -= 2; write16(r[n], static_cast<uint16_t>(r[m])); break;
            case 0x6: r[n] -= 4; write32(r[n], r[m]); break;
            case 0x8: set_t((r[n] & r[m]) == 0); break; // TST Rm,Rn
            case 0x9: r[n] &= r[m]; break;              // AND Rm,Rn
            case 0xA: r[n] ^= r[m]; break;              // XOR Rm,Rn
            case 0xB: r[n] |= r[m]; break;              // OR Rm,Rn
            case 0xE: macl = static_cast<uint32_t>(r[n] & 0xFFFFu) * static_cast<uint32_t>(r[m] & 0xFFFFu); break; // MULU.W
            case 0xF: macl = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(r[n])) * static_cast<int32_t>(static_cast<int16_t>(r[m]))); break; // MULS.W
            default: faulted = true; fault_reason = "unsupported_sh4_opcode_2"; break;
            }
            break;

        case 0x3:
            switch (d4) {
            case 0x0: set_t(r[n] == r[m]); break;                                             // CMP/EQ
            case 0x2: set_t(r[n] >= r[m]); break;                                             // CMP/HS
            case 0x3: set_t(static_cast<int32_t>(r[n]) >= static_cast<int32_t>(r[m])); break; // CMP/GE
            case 0x6: set_t(r[n] > r[m]); break;                                              // CMP/HI
            case 0x7: set_t(static_cast<int32_t>(r[n]) > static_cast<int32_t>(r[m])); break;  // CMP/GT
            case 0x8: r[n] -= r[m]; break;                                                    // SUB
            case 0xC: r[n] += r[m]; break;                                                    // ADD
            case 0x5: { // DMULU.L
                uint64_t prod = static_cast<uint64_t>(r[n]) * r[m];
                mach = static_cast<uint32_t>(prod >> 32);
                macl = static_cast<uint32_t>(prod);
                break;
            }
            case 0xD: { // DMULS.L
                int64_t prod = static_cast<int64_t>(static_cast<int32_t>(r[n])) * static_cast<int32_t>(r[m]);
                mach = static_cast<uint32_t>(prod >> 32);
                macl = static_cast<uint32_t>(prod);
                break;
            }
            default: faulted = true; fault_reason = "unsupported_sh4_opcode_3"; break;
            }
            break;

        case 0x4:
            switch (op & 0xFF) {
            case 0x00: set_t((r[n] & 0x80000000u) != 0); r[n] <<= 1; break; // SHLL
            case 0x01: set_t((r[n] & 1u) != 0); r[n] >>= 1; break;          // SHLR
            case 0x08: r[n] <<= 2; break;                                    // SHLL2
            case 0x09: r[n] >>= 2; break;                                    // SHLR2
            case 0x10: --r[n]; set_t(r[n] == 0); break;                     // DT Rn
            case 0x11: set_t(static_cast<int32_t>(r[n]) >= 0); break;       // CMP/PZ
            case 0x15: set_t(static_cast<int32_t>(r[n]) > 0); break;        // CMP/PL
            case 0x18: r[n] <<= 8; break;                                    // SHLL8
            case 0x19: r[n] >>= 8; break;                                    // SHLR8
            case 0x20: set_t((r[n] & 0x80000000u) != 0); r[n] <<= 1; break; // SHAL
            case 0x21: set_t((r[n] & 1u) != 0); r[n] = static_cast<uint32_t>(static_cast<int32_t>(r[n]) >> 1); break; // SHAR
            case 0x28: r[n] <<= 16; break;                                   // SHLL16
            case 0x29: r[n] >>= 16; break;                                   // SHLR16
            case 0x0B: pr = pc + 4; schedule_delay = true; new_delay_target = r[n]; break; // JSR @Rn
            case 0x2B: schedule_delay = true; new_delay_target = r[n]; break;              // JMP @Rn
            case 0x22: r[n] -= 4; write32(r[n], pr); break;                 // STS.L PR,@-Rn
            case 0x26: pr = read32(r[n]); r[n] += 4; break;                 // LDS.L @Rn+,PR
            case 0x2A: pr = r[n]; break;                                    // LDS Rn,PR
            default:
                if ((op & 0x000F) == 0x000C) { // SHAD Rm,Rn
                    int32_t s = static_cast<int32_t>(r[m]);
                    if (s >= 0) r[n] <<= (s & 31);
                    else if ((s & 31) == 0) r[n] = (static_cast<int32_t>(r[n]) < 0) ? 0xFFFFFFFFu : 0u;
                    else r[n] = static_cast<uint32_t>(static_cast<int32_t>(r[n]) >> (32 - (s & 31)));
                } else if ((op & 0x000F) == 0x000D) { // SHLD Rm,Rn
                    int32_t s = static_cast<int32_t>(r[m]);
                    if (s >= 0) r[n] <<= (s & 31);
                    else if ((s & 31) == 0) r[n] = 0u;
                    else r[n] >>= (32 - (s & 31));
                } else {
                    faulted = true; fault_reason = "unsupported_sh4_opcode_4";
                }
                break;
            }
            break;

        case 0x5: // MOV.L @(disp*4,Rm),Rn
            r[n] = read32(r[m] + d4 * 4);
            break;

        case 0x6:
            switch (d4) {
            case 0x0: r[n] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(read8(r[m])))); break;
            case 0x1: r[n] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(read16(r[m])))); break;
            case 0x2: r[n] = read32(r[m]); break;
            case 0x3: r[n] = r[m]; break;
            case 0x4: r[n] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(read8(r[m])))); if (n != m) r[m] += 1; break;
            case 0x5: r[n] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(read16(r[m])))); if (n != m) r[m] += 2; break;
            case 0x6: r[n] = read32(r[m]); if (n != m) r[m] += 4; break;
            case 0x7: r[n] = ~r[m]; break;
            case 0x8: r[n] = (r[m] & 0xFFFF0000u) | ((r[m] & 0x00FFu) << 8) | ((r[m] >> 8) & 0x00FFu); break; // SWAP.B
            case 0x9: r[n] = (r[m] << 16) | (r[m] >> 16); break; // SWAP.W
            case 0xB: r[n] = 0u - r[m]; break; // NEG wraps even for 0x80000000
            case 0xC: r[n] = r[m] & 0xFFu; break;   // EXTU.B
            case 0xD: r[n] = r[m] & 0xFFFFu; break; // EXTU.W
            case 0xE: r[n] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(r[m]))); break;  // EXTS.B
            case 0xF: r[n] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(r[m]))); break; // EXTS.W
            default: faulted = true; fault_reason = "unsupported_sh4_opcode_6"; break;
            }
            break;

        case 0x7: // ADD #imm,Rn
            r[n] += static_cast<uint32_t>(s8);
            break;

        case 0x8:
            switch (n) {
            case 0x0: write8(r[m] + d4, static_cast<uint8_t>(r[0])); break;       // MOV.B R0,@(disp,Rm)
            case 0x1: write16(r[m] + d4 * 2, static_cast<uint16_t>(r[0])); break; // MOV.W R0,@(disp*2,Rm)
            case 0x4: r[0] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(read8(r[m] + d4)))); break;
            case 0x5: r[0] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(read16(r[m] + d4 * 2)))); break;
            case 0x8: set_t(r[0] == static_cast<uint32_t>(s8)); break; // CMP/EQ #imm,R0
            case 0x9: if (get_t()) { direct_branch = true; direct_target = pc + 4 + static_cast<uint32_t>(s8 * 2); } break; // BT
            case 0xB: if (!get_t()) { direct_branch = true; direct_target = pc + 4 + static_cast<uint32_t>(s8 * 2); } break; // BF
            case 0xD: // BT/S
            case 0xF: // BF/S
                // An untaken delayed branch still has a delay slot on SH-4.
                schedule_delay = true;
                new_delay_target = pc + 4 + (get_t() == (n == 0xD) ? static_cast<uint32_t>(s8 * 2) : 0u);
                break;
            default: faulted = true; fault_reason = "unsupported_sh4_opcode_8"; break;
            }
            break;

        case 0x9: // MOV.W @(disp*2,PC),Rn
            r[n] = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(read16(pc + 4 + d8 * 2))));
            break;

        case 0xA: // BRA disp12
            schedule_delay = true;
            new_delay_target = pc + 4 + static_cast<uint32_t>(s12 * 2);
            break;

        case 0xB: // BSR disp12
            pr = pc + 4;
            schedule_delay = true;
            new_delay_target = pc + 4 + static_cast<uint32_t>(s12 * 2);
            break;

        case 0xC:
            switch (n) {
            case 0x7: r[0] = ((pc + 4) & 0xFFFFFFFCu) + d8 * 4; break; // MOVA @(disp*4,PC),R0
            case 0x8: set_t((r[0] & d8) == 0); break;                  // TST #imm,R0
            case 0x9: r[0] &= d8; break;                               // AND #imm,R0
            case 0xA: r[0] ^= d8; break;                               // XOR #imm,R0
            case 0xB: r[0] |= d8; break;                               // OR #imm,R0
            default: faulted = true; fault_reason = "unsupported_sh4_opcode_C"; break;
            }
            break;

        case 0xD: // MOV.L @(disp*4,PC),Rn
            r[n] = read32(((pc + 4) & 0xFFFFFFFCu) + d8 * 4);
            break;

        case 0xE: // MOV #imm,Rn
            r[n] = static_cast<uint32_t>(s8);
            break;

        default:
            faulted = true;
            fault_reason = "unsupported_sh4_opcode";
            break;
        }

        if (faulted) return 0;

        if (was_delay) {
            in_delay_slot = false;
            pc = taken_target;
        } else if (direct_branch) {
            pc = direct_target;
        } else if (schedule_delay) {
            in_delay_slot = true;
            delay_target = new_delay_target;
            pc = next_pc;
        } else {
            pc = next_pc;
        }

        ++instructions;
        unsigned elapsed = is_sleep ? standby_cycles : 2u; // Deterministic SH-4 step (SLEEP advances 64 standby cycles)
        cycles += elapsed;
        return elapsed;
    }
};

} // namespace boothush::board
