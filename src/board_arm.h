#pragma once

#include <array>
#include <cstdint>
#include <functional>

namespace boothush::board {

// Standalone 32-bit ARMv3/ARMv4 CPU core for 3DO (ARM60) and Dreamcast AICA (ARM7DI).
// Supports conditional execution, Data Processing (MOV/ADD/SUB/AND/ORR/EOR/CMP/TST),
// Single Data Transfer (LDR/LDRB/STR/STRB), Branch (B/BL), and SWI standby wait.
class CpuArm32 {
public:
    using Read8Fn = std::function<uint8_t(uint32_t)>;
    using Read16Fn = std::function<uint16_t(uint32_t)>;
    using Read32Fn = std::function<uint32_t(uint32_t)>;
    using Write8Fn = std::function<void(uint32_t, uint8_t)>;
    using Write16Fn = std::function<void(uint32_t, uint16_t)>;
    using Write32Fn = std::function<void(uint32_t, uint32_t)>;

    std::array<uint32_t, 16> r{}; // r[13]=SP, r[14]=LR, r[15]=PC
    uint32_t instruction_pc = 0;
    uint32_t cpsr = 0x13; // N=bit31, Z=bit30, C=bit29, V=bit28
    bool big_endian = false;
    uint64_t instructions = 0;
    uint64_t cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;
    uint32_t fault_opcode = 0;

    Read8Fn read8;
    Read16Fn read16;
    Read32Fn read32;
    Write8Fn write8;
    Write16Fn write16;
    Write32Fn write32;

    void reset(uint32_t entry_pc = 0, uint32_t init_sp = 0x0000F000, bool is_big_endian = false) {
        r.fill(0);
        r[13] = init_sp;
        r[15] = entry_pc;
        instruction_pc = entry_pc;
        cpsr = 0x13;
        big_endian = is_big_endian;
        instructions = cycles = 0;
        faulted = false;
        fault_reason = nullptr;
        fault_opcode = 0;
    }

    bool cond_passed(uint32_t cond) const {
        bool n = (cpsr & 0x80000000u) != 0;
        bool z = (cpsr & 0x40000000u) != 0;
        bool c = (cpsr & 0x20000000u) != 0;
        bool v = (cpsr & 0x10000000u) != 0;
        switch (cond & 0xFu) {
        case 0x0: return z;                  // EQ
        case 0x1: return !z;                 // NE
        case 0x2: return c;                  // CS/HS
        case 0x3: return !c;                 // CC/LO
        case 0x4: return n;                  // MI
        case 0x5: return !n;                 // PL
        case 0x8: return c && !z;            // HI
        case 0x9: return !c || z;            // LS
        case 0xA: return n == v;             // GE
        case 0xB: return n != v;             // LT
        case 0xC: return !z && (n == v);     // GT
        case 0xD: return z || (n != v);      // LE
        case 0xE: return true;               // AL
        default: return false;
        }
    }

    void set_nz(uint32_t res) {
        cpsr = (cpsr & 0x3FFFFFFFu) | (res & 0x80000000u) | (res == 0 ? 0x40000000u : 0u);
    }

    unsigned step() {
        if (faulted) return 0;
        uint32_t pc = r[15];
        instruction_pc = pc;
        uint32_t op = read32(pc);
        fault_opcode = op;
        if (faulted) return 0;

        uint32_t next_pc = pc + 4;
        bool pc_written = false;
        bool is_wait = false;

        if (cond_passed(op >> 28)) {
            uint32_t cls = (op >> 25) & 7u;
            if (cls == 0x7 && ((op >> 24) & 1u)) {
                // SWI (used as deterministic low-power standby wait)
                is_wait = true;
            } else if (cls == 0x5) {
                // Branch B / BL
                int32_t off = static_cast<int32_t>(op << 8) >> 6; // sign-extended 24-bit * 4
                if (op & (1u << 24)) r[14] = next_pc;
                r[15] = pc + 8 + static_cast<uint32_t>(off);
                pc_written = true;
            } else if (cls == 0x2 || cls == 0x3) {
                // Single Data Transfer (LDR/LDRB/STR/STRB)
                bool is_reg = (cls == 0x3);
                bool pre = (op & (1u << 24)) != 0;
                bool up = (op & (1u << 23)) != 0;
                bool byte = (op & (1u << 22)) != 0;
                bool wb = (op & (1u << 21)) != 0;
                bool load = (op & (1u << 20)) != 0;
                uint32_t rn = (op >> 16) & 0xFu;
                uint32_t rd = (op >> 12) & 0xFu;
                uint32_t base = (rn == 15) ? (pc + 8) : r[rn];
                uint32_t off = is_reg ? r[op & 0xFu] : (op & 0xFFFu);
                uint32_t ea = pre ? (up ? base + off : base - off) : base;
                if (load) {
                    r[rd] = byte ? static_cast<uint32_t>(read8(ea)) : read32(ea);
                    if (rd == 15) pc_written = true;
                } else {
                    uint32_t val = (rd == 15) ? (pc + 8) : r[rd];
                    if (byte) write8(ea, static_cast<uint8_t>(val & 0xFF));
                    else write32(ea, val);
                }
                if (!pre || wb) {
                    r[rn] = up ? base + off : base - off;
                }
            } else if (cls == 0x0 || cls == 0x1) {
                // Data Processing
                bool imm_flag = (cls == 0x1);
                uint32_t opcode = (op >> 21) & 0xFu;
                bool set_flags = (op & (1u << 20)) != 0;
                uint32_t rn = (op >> 16) & 0xFu;
                uint32_t rd = (op >> 12) & 0xFu;
                uint32_t lhs = (rn == 15) ? (pc + 8) : r[rn];
                uint32_t rhs = 0;
                if (imm_flag) {
                    uint32_t rot = ((op >> 8) & 0xFu) * 2;
                    uint32_t v = op & 0xFFu;
                    rhs = rot ? ((v >> rot) | (v << (32 - rot))) : v;
                } else {
                    uint32_t rm = op & 0xFu;
                    uint32_t sh = (op >> 7) & 0x1Fu;
                    uint32_t stype = (op >> 5) & 3u;
                    rhs = (rm == 15) ? (pc + 8) : r[rm];
                    if (stype == 0) rhs <<= sh;
                    else if (stype == 1) rhs >>= sh;
                    else if (stype == 2) rhs = static_cast<uint32_t>(static_cast<int32_t>(rhs) >> sh);
                }
                uint32_t res = 0;
                bool write_rd = true;
                switch (opcode) {
                case 0x0: res = lhs & rhs; break;                 // AND
                case 0x1: res = lhs ^ rhs; break;                 // EOR
                case 0x2: res = lhs - rhs; break;                 // SUB
                case 0x4: res = lhs + rhs; break;                 // ADD
                case 0x8: res = lhs & rhs; write_rd = false; break; // TST
                case 0xA: res = lhs - rhs; write_rd = false; break; // CMP
                case 0xC: res = lhs | rhs; break;                 // ORR
                case 0xD: res = rhs; break;                       // MOV
                case 0xE: res = lhs & ~rhs; break;                // BIC
                case 0xF: res = ~rhs; break;                      // MVN
                default: faulted = true; fault_reason = "unsupported_arm_dp"; break;
                }
                if (!faulted) {
                    if (set_flags) {
                        set_nz(res);
                        if (opcode == 0x2 || opcode == 0xA) {
                            if (lhs >= rhs) cpsr |= 0x20000000u; else cpsr &= ~0x20000000u;
                        }
                    }
                    if (write_rd) {
                        r[rd] = res;
                        if (rd == 15) pc_written = true;
                    }
                }
            } else {
                faulted = true;
                fault_reason = "unsupported_arm_opcode";
            }
        }

        if (faulted) return 0;
        if (!pc_written) r[15] = next_pc;
        ++instructions;
        unsigned elapsed = is_wait ? 64u : 2u;
        cycles += elapsed;
        return elapsed;
    }
};

} // namespace boothush::board
