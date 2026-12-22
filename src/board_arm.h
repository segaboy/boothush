#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <functional>

namespace boothush::board {

// Standalone 32-bit ARMv3/ARMv4 CPU core for 3DO (ARM60) and Dreamcast AICA (ARM7DI).
// Supports conditional execution, integer data processing and short/long multiply,
// Single and block transfers, Branch (B/BL), and SWI standby wait.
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
    unsigned standby_cycles = 64; // board-programmed sleep interval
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
        case 0x6: return v;                  // VS
        case 0x7: return !v;                 // VC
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

    // ARM7TDMI data sheet, 4.5.2. Zero in the immediate shift field is
    // different from a register containing zero. Avoid host shifts by 32.
    static uint32_t shift(uint32_t x, uint32_t type, uint32_t amount, bool reg, bool &carry) {
        if (amount == 0) {
            if (reg || type == 0) return x;
            if (type == 3) { // RRX
                uint32_t top = carry ? 0x80000000u : 0;
                carry = (x & 1) != 0;
                return top | (x >> 1);
            }
            amount = 32;
        }
        switch (type) {
        case 0: // LSL
            carry = amount <= 32 && ((x >> (32 - amount)) & 1u);
            return amount < 32 ? x << amount : 0;
        case 1: // LSR
            carry = amount <= 32 && ((x >> (amount - 1)) & 1u);
            return amount < 32 ? x >> amount : 0;
        case 2: // ASR
            if (amount >= 32) {
                carry = (x >> 31) != 0;
                return carry ? 0xffffffffu : 0;
            }
            carry = (x >> (amount - 1)) & 1u;
            return static_cast<uint32_t>(static_cast<int32_t>(x) >> amount);
        default: // ROR
            x = std::rotr(x, static_cast<int>(amount));
            carry = (x >> 31) != 0;
            return x;
        }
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
        unsigned block_words = 0;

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
            } else if (cls == 0x4) {
                // ARM7TDMI data sheet section 4.11. In every mode the lowest
                // register maps to the lowest address. No banked registers,
                // exception returns or implicit base-in-list writeback.
                bool pre = (op & (1u << 24)) != 0;
                bool up = (op & (1u << 23)) != 0;
                bool wb = (op & (1u << 21)) != 0;
                bool load = (op & (1u << 20)) != 0;
                uint32_t rn = (op >> 16) & 15u;
                uint32_t list = op & 0xffffu;
                uint32_t base = r[rn];
                if (!list || rn == 15 || (base & 3u) || (op & (1u << 22)) ||
                    (wb && (list & (1u << rn)))) {
                    faulted = true;
                    fault_reason = "unsupported_arm_block_transfer";
                    return 0;
                }
                block_words = std::popcount(list);
                uint32_t size = 4u * block_words;
                uint32_t address = up ? base + (pre ? 4u : 0u) : base - size + (pre ? 0u : 4u);
                // Consume only selected registers, still in ascending bus order.
                for (; list; list &= list - 1) {
                    const unsigned reg = std::countr_zero(list);
                    if (load) {
                        uint32_t word = read32(address);
                        if (faulted) return 0;
                        r[reg] = reg == 15 ? (word & ~3u) : word;
                        if (reg == 15) pc_written = true;
                    } else {
                        write32(address, reg == 15 ? pc + 12u : r[reg]);
                        if (faulted) return 0;
                    }
                    address += 4;
                }
                if (wb) r[rn] = up ? base + size : base - size;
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
                if (is_reg && ((op & 0x10u) || (op & 0xFu) == 15)) {
                    faulted = true;
                    fault_reason = "unsupported_arm_address_shift";
                    return 0;
                }
                bool carry = (cpsr & 0x20000000u) != 0;
                uint32_t off = is_reg ? shift(r[op & 15u], (op >> 5) & 3u, (op >> 7) & 31u, false, carry)
                                      : (op & 0xFFFu);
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
            } else if ((op & 0x0fc000f0u) == 0x00000090u) { // MUL, MLA
                uint32_t rd = (op >> 16) & 15u, rn = (op >> 12) & 15u;
                uint32_t rs = (op >> 8) & 15u, rm = op & 15u;
                bool accumulate = (op & (1u << 21)) != 0;
                if (rd == 15 || rn == 15 || rs == 15 || rm == 15 || rd == rm || (!accumulate && rn)) {
                    faulted = true;
                    fault_reason = "unsupported_arm_multiply_operands";
                    return 0;
                }
                r[rd] = r[rm] * r[rs] + (accumulate ? r[rn] : 0u);
                if (op & (1u << 20)) set_nz(r[rd]);
            } else if ((op & 0x0f8000f0u) == 0x00800090u) {
                // ARM long multiply. Read all operands before writing the pair.
                unsigned hi = op >> 16 & 15, lo = op >> 12 & 15;
                unsigned rs = op >> 8 & 15, rm = op & 15;
                if (hi == 15 || lo == 15 || rs == 15 || rm == 15 ||
                    hi == lo || hi == rm || lo == rm) {
                    faulted = true;
                    fault_reason = "unsupported_arm_long_multiply_operands";
                    return 0;
                }
                uint64_t product = (op & (1u << 22))
                    ? uint64_t(int64_t(int32_t(r[rm])) * int32_t(r[rs]))
                    : uint64_t(r[rm]) * r[rs];
                if (op & (1u << 21)) product += (uint64_t(r[hi]) << 32) | r[lo];
                r[lo] = uint32_t(product);
                r[hi] = uint32_t(product >> 32);
                if (op & (1u << 20))
                    cpsr = (cpsr & 0x3fffffffu) | (r[hi] & 0x80000000u) |
                           (product ? 0u : 0x40000000u);
            } else if ((op & 0x0e000090u) == 0x90u && (op & 0x60u)) {
                // ARMv4 extra transfers via the usual routed, width-aware bus.
                const unsigned rn = op >> 16 & 15, rd = op >> 12 & 15;
                const unsigned kind = op >> 5 & 3, rm = op & 15;
                const bool load = op & (1u << 20), imm = op & (1u << 22);
                const bool pre = op & (1u << 24), write = op & (1u << 21);
                if ((!pre && write) || (rn == 15 && (!pre || write)) || rd == 15 ||
                    ((!pre || write) && rd == rn) || (!load && kind != 1) ||
                    (!imm && (rm == 15 || (op & 0xf00)))) {
                    faulted = true;
                    fault_reason = "unsupported_arm_extra_transfer";
                    return 0;
                }
                const uint32_t off = imm ? ((op >> 4 & 0xf0) | rm) : r[rm];
                const uint32_t base = rn == 15 ? pc + 8 : r[rn];
                const uint32_t next = (op & (1u << 23)) ? base + off : base - off;
                const uint32_t addr = pre ? next : base;
                if (kind != 2 && (addr & 1)) {
                    faulted = true;
                    fault_reason = "unaligned_arm_halfword";
                    return 0;
                }
                if (load) {
                    uint32_t value = kind == 2 ? uint32_t(int8_t(read8(addr))) : read16(addr);
                    if (faulted) return 0;
                    r[rd] = kind == 3 ? uint32_t(int16_t(value)) : value;
                } else {
                    write16(addr, uint16_t(r[rd]));
                    if (faulted) return 0;
                }
                if (!pre || write) r[rn] = next;
            } else if (cls == 0x0 || cls == 0x1) {
                // Data Processing
                bool imm_flag = (cls == 0x1);
                uint32_t opcode = (op >> 21) & 0xFu;
                bool set_flags = (op & (1u << 20)) != 0;
                uint32_t rn = (op >> 16) & 0xFu;
                uint32_t rd = (op >> 12) & 0xFu;
                bool test = opcode >= 8 && opcode <= 11;
                bool reg_shift = !imm_flag && (op & 0x10);
                // Reject overlapping status-register, swap and extended transfer
                // encodings instead of treating them as arithmetic instructions.
                if ((test && !set_flags) || (!test && set_flags && rd == 15) ||
                    (reg_shift && ((op & 0x80) || ((op >> 8) & 15u) == 15))) {
                    faulted = true;
                    fault_reason = "unsupported_arm_dp";
                    return 0;
                }
                uint32_t visible_pc = pc + (reg_shift ? 12u : 8u);
                uint32_t lhs = rn == 15 ? visible_pc : r[rn];
                uint32_t rhs = 0;
                bool carry_in = (cpsr & 0x20000000u) != 0;
                bool carry = carry_in;
                bool overflow = (cpsr & 0x10000000u) != 0;
                if (imm_flag) {
                    uint32_t rot = ((op >> 8) & 0xFu) * 2;
                    uint32_t v = op & 0xFFu;
                    rhs = std::rotr(v, static_cast<int>(rot));
                    if (rot) carry = (rhs >> 31) != 0;
                } else {
                    uint32_t rm = op & 0xFu;
                    uint32_t sh = reg_shift ? (r[(op >> 8) & 15u] & 255u) : ((op >> 7) & 31u);
                    uint32_t stype = (op >> 5) & 3u;
                    rhs = shift(rm == 15 ? visible_pc : r[rm], stype, sh, reg_shift, carry);
                }
                auto add = [&](uint32_t a, uint32_t b, bool cin) {
                    uint64_t sum = static_cast<uint64_t>(a) + b + cin;
                    uint32_t word = static_cast<uint32_t>(sum);
                    carry = (sum >> 32) != 0;
                    overflow = (~(a ^ b) & (a ^ word) & 0x80000000u) != 0;
                    return word;
                };
                uint32_t res = 0;
                switch (opcode) {
                case 0x0: case 0x8: res = lhs & rhs; break;       // AND, TST
                case 0x1: case 0x9: res = lhs ^ rhs; break;       // EOR, TEQ
                case 0x2: case 0xA: res = add(lhs, ~rhs, true); break; // SUB, CMP
                case 0x3: res = add(rhs, ~lhs, true); break;       // RSB
                case 0x4: case 0xB: res = add(lhs, rhs, false); break; // ADD, CMN
                case 0x5: res = add(lhs, rhs, carry_in); break;    // ADC
                case 0x6: res = add(lhs, ~rhs, carry_in); break;   // SBC
                case 0x7: res = add(rhs, ~lhs, carry_in); break;   // RSC
                case 0xC: res = lhs | rhs; break;                 // ORR
                case 0xD: res = rhs; break;                       // MOV
                case 0xE: res = lhs & ~rhs; break;                // BIC
                case 0xF: res = ~rhs; break;                      // MVN
                }
                if (set_flags) {
                    set_nz(res);
                    cpsr = (cpsr & 0xcfffffffu) | (carry ? 0x20000000u : 0) | (overflow ? 0x10000000u : 0);
                }
                if (!test) {
                    r[rd] = res;
                    if (rd == 15) pc_written = true;
                }
            } else {
                faulted = true;
                fault_reason = "unsupported_arm_opcode";
            }
        }

        if (faulted) return 0;
        if (!pc_written) r[15] = next_pc;
        ++instructions;
        unsigned elapsed = is_wait ? standby_cycles : 2u + block_words;
        cycles += elapsed;
        return elapsed;
    }
};

} // namespace boothush::board
