#pragma once

#include "board_ps1_gte.h"

#include <array>
#include <cstdint>
#include <functional>

namespace boothush::board {

// Standalone MIPS I / VR4300 32-bit RISC CPU core for PlayStation 1 (R3000A, LE) and Nintendo 64 (VR4300, BE).
// Supports branch delay slots, hardwired R0=0, selectable endianness, and modeled WAIT standby.
class CpuMips {
public:
    using Read8Fn = std::function<uint8_t(uint32_t)>;
    using Read16Fn = std::function<uint16_t(uint32_t)>;
    using Read32Fn = std::function<uint32_t(uint32_t)>;
    using Write8Fn = std::function<void(uint32_t, uint8_t)>;
    using Write16Fn = std::function<void(uint32_t, uint16_t)>;
    using Write32Fn = std::function<void(uint32_t, uint32_t)>;

    std::array<uint32_t, 32> r{};
    uint32_t pc = 0;
    uint32_t instruction_pc = 0;
    uint32_t hi = 0;
    uint32_t lo = 0;
    bool big_endian = false;
    bool in_delay_slot = false;
    uint32_t delay_target = 0;
    unsigned standby_cycles = 64; // board-programmed sleep interval
    uint64_t instructions = 0;
    uint64_t cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;
    uint32_t fault_opcode = 0;
    bool gte_enabled = false;
    Ps1Gte gte;
    unsigned cop2_pending = 0;
    uint32_t cop2_value = 0;

    Read8Fn read8;
    Read16Fn read16;
    Read32Fn read32;
    Write8Fn write8;
    Write16Fn write16;
    Write32Fn write32;

    void reset(uint32_t entry_pc, uint32_t init_sp, bool is_big_endian = false) {
        r.fill(0);
        r[29] = init_sp; // $sp
        pc = instruction_pc = entry_pc;
        hi = lo = 0;
        big_endian = is_big_endian;
        in_delay_slot = false;
        delay_target = 0;
        instructions = cycles = 0;
        faulted = false;
        fault_reason = nullptr;
        fault_opcode = 0;
        gte_enabled = false;
        gte = {};
        cop2_pending = cop2_value = 0;
    }

    unsigned step() {
        if (faulted) return 0;
        instruction_pc = pc;
        if (pc & 3u) {
            faulted = true;
            fault_reason = "mips_unaligned_fetch";
            return 0;
        }
        uint32_t op = read32(pc);
        fault_opcode = op;
        if (faulted) return 0;

        bool was_delay = in_delay_slot;
        uint32_t next_pc = pc + 4;
        uint32_t taken_target = delay_target;
        bool schedule_delay = false;
        uint32_t new_delay_target = 0;
        bool is_wait = false;
        unsigned cost = 2;
        unsigned next_cop2 = 0;
        uint32_t cop2_read = 0;

        uint32_t opcode = (op >> 26) & 0x3Fu;
        uint32_t rs = (op >> 21) & 0x1Fu;
        uint32_t rt = (op >> 16) & 0x1Fu;
        uint32_t rd = (op >> 11) & 0x1Fu;
        uint32_t shamt = (op >> 6) & 0x1Fu;
        uint32_t funct = op & 0x3Fu;
        uint32_t imm = op & 0xFFFFu;
        int32_t simm = static_cast<int16_t>(imm);
        uint32_t target = op & 0x03FFFFFFu;

        // Stop before any bus callback or register write for trapping instructions.
        // This board subset reports faults rather than dispatching a CP0 handler.
        uint32_t ea = r[rs] + static_cast<uint32_t>(simm);
        if (((opcode == 0x21 || opcode == 0x25 || opcode == 0x29) && (ea & 1u)) ||
            ((opcode == 0x23 || opcode == 0x2b) && (ea & 3u))) {
            faulted = true;
            fault_reason = opcode >= 0x28 ? "mips_unaligned_store" : "mips_unaligned_load";
            return 0;
        }
        auto checked_arithmetic = [&](uint32_t dest, uint32_t a, uint32_t b, bool subtract) {
            uint32_t v = subtract ? a - b : a + b;
            uint32_t signs = subtract ? (a ^ b) : ~(a ^ b);
            if (signs & (a ^ v) & 0x80000000u) {
                faulted = true;
                fault_reason = "mips_integer_overflow";
            } else {
                r[dest] = v;
            }
        };

        switch (opcode) {
        case 0x00: // SPECIAL
            switch (funct) {
            case 0x00: if (op != 0) r[rd] = r[rt] << shamt; break; // SLL / NOP
            case 0x02: r[rd] = r[rt] >> shamt; break;              // SRL
            case 0x03: r[rd] = static_cast<uint32_t>(static_cast<int32_t>(r[rt]) >> shamt); break; // SRA
            case 0x04: r[rd] = r[rt] << (r[rs] & 31); break;       // SLLV
            case 0x06: r[rd] = r[rt] >> (r[rs] & 31); break;       // SRLV
            case 0x07: r[rd] = static_cast<uint32_t>(static_cast<int32_t>(r[rt]) >> (r[rs] & 31)); break; // SRAV
            case 0x08: schedule_delay = true; new_delay_target = r[rs]; break; // JR
            case 0x09: new_delay_target = r[rs]; r[rd] = pc + 8; schedule_delay = true; break; // JALR
            case 0x0C: is_wait = true; break; // SYSCALL (used as deterministic standby wait)
            case 0x10: r[rd] = hi; break; // MFHI
            case 0x12: r[rd] = lo; break; // MFLO
            case 0x18: { int64_t p = static_cast<int64_t>(static_cast<int32_t>(r[rs])) * static_cast<int32_t>(r[rt]); hi = static_cast<uint32_t>(p >> 32); lo = static_cast<uint32_t>(p); break; }
            case 0x19: { uint64_t p = static_cast<uint64_t>(r[rs]) * r[rt]; hi = static_cast<uint32_t>(p >> 32); lo = static_cast<uint32_t>(p); break; }
            case 0x20: checked_arithmetic(rd, r[rs], r[rt], false); break; // ADD
            case 0x21: r[rd] = r[rs] + r[rt]; break; // ADDU
            case 0x22: checked_arithmetic(rd, r[rs], r[rt], true); break; // SUB
            case 0x23: r[rd] = r[rs] - r[rt]; break; // SUBU
            case 0x24: r[rd] = r[rs] & r[rt]; break;            // AND
            case 0x25: r[rd] = r[rs] | r[rt]; break;            // OR
            case 0x26: r[rd] = r[rs] ^ r[rt]; break;            // XOR
            case 0x27: r[rd] = ~(r[rs] | r[rt]); break;         // NOR
            case 0x2A: r[rd] = (static_cast<int32_t>(r[rs]) < static_cast<int32_t>(r[rt])) ? 1u : 0u; break; // SLT
            case 0x2B: r[rd] = (r[rs] < r[rt]) ? 1u : 0u; break; // SLTU
            default: faulted = true; fault_reason = "unsupported_mips_special"; break;
            }
            break;

        case 0x01: // REGIMM (BLTZ/BGEZ)
            if (rt > 1) {
                faulted = true;
                fault_reason = "unsupported_mips_regimm";
            } else if ((rt == 0 && static_cast<int32_t>(r[rs]) < 0) ||
                (rt == 1 && static_cast<int32_t>(r[rs]) >= 0)) {
                schedule_delay = true;
                new_delay_target = next_pc + static_cast<uint32_t>(simm << 2);
            }
            break;

        case 0x02: // J
            schedule_delay = true;
            new_delay_target = (next_pc & 0xF0000000u) | (target << 2);
            break;
        case 0x03: // JAL
            r[31] = pc + 8;
            schedule_delay = true;
            new_delay_target = (next_pc & 0xF0000000u) | (target << 2);
            break;
        case 0x04: // BEQ
            if (r[rs] == r[rt]) { schedule_delay = true; new_delay_target = next_pc + static_cast<uint32_t>(simm << 2); }
            break;
        case 0x05: // BNE
            if (r[rs] != r[rt]) { schedule_delay = true; new_delay_target = next_pc + static_cast<uint32_t>(simm << 2); }
            break;
        case 0x06: // BLEZ
            if (static_cast<int32_t>(r[rs]) <= 0) { schedule_delay = true; new_delay_target = next_pc + static_cast<uint32_t>(simm << 2); }
            break;
        case 0x07: // BGTZ
            if (static_cast<int32_t>(r[rs]) > 0) { schedule_delay = true; new_delay_target = next_pc + static_cast<uint32_t>(simm << 2); }
            break;

        case 0x08: checked_arithmetic(rt, r[rs], static_cast<uint32_t>(simm), false); break; // ADDI
        case 0x09: r[rt] = ea; break; // ADDIU
        case 0x0A: r[rt] = (static_cast<int32_t>(r[rs]) < simm) ? 1u : 0u; break; // SLTI
        case 0x0B: r[rt] = (r[rs] < static_cast<uint32_t>(simm)) ? 1u : 0u; break; // SLTIU
        case 0x0C: r[rt] = r[rs] & imm; break;                                    // ANDI
        case 0x0D: r[rt] = r[rs] | imm; break;                                    // ORI
        case 0x0E: r[rt] = r[rs] ^ imm; break;                                    // XORI
        case 0x0F: r[rt] = imm << 16; break;                                      // LUI

        case 0x10: // COP0 WAIT (0x42000020)
            if (op == 0x42000020u) { is_wait = true; }
            else { faulted = true; fault_reason = "unsupported_mips_cop0"; }
            break;

        case 0x12: // R3000A COP2. Only the wired profile enables a GTE.
            if (!gte_enabled || big_endian) {
                faulted = true;
                fault_reason = "unsupported_mips_opcode";
                break;
            }
            if (rs & 16) {
                if (gte.command(op)) { cost = Ps1Gte::gpf_cycles; break; }
            } else if (rs == 4) {
                if (gte.write(rd, r[rt])) break; // MTC2
            } else if ((rs == 0 || rs == 2) && gte.read(rd, cop2_read, rs == 2)) {
                next_cop2 = rt; // MFC2 or CFC2, one instruction of load delay
                break;
            }
            faulted = true;
            fault_reason = "unsupported_mips_cop2";
            break;

        case 0x20: r[rt] = static_cast<uint32_t>(static_cast<int8_t>(read8(ea))); break; // LB
        case 0x21: r[rt] = static_cast<uint32_t>(static_cast<int16_t>(read16(ea))); break; // LH
        case 0x23: r[rt] = read32(ea); break;    // LW
        case 0x24: r[rt] = read8(ea); break;     // LBU
        case 0x25: r[rt] = read16(ea); break;    // LHU
        case 0x28: write8(ea, static_cast<uint8_t>(r[rt])); break;  // SB
        case 0x29: write16(ea, static_cast<uint16_t>(r[rt])); break; // SH
        case 0x2B: write32(ea, r[rt]); break;    // SW

        default:
            faulted = true;
            fault_reason = "unsupported_mips_opcode";
            break;
        }

        r[0] = 0; // $zero is always hardwired to 0
        if (faulted) return 0;

        if (cop2_pending) {
            // The intervening instruction saw the old value. Its own GPR
            // write, if to the same register, wins over a delayed transfer.
            const unsigned dest =
                opcode == 0 && funct != 8 && funct != 12 && funct != 24 && funct != 25 ? rd :
                opcode == 3 ? 31u :
                (opcode >= 8 && opcode <= 15) || (opcode >= 0x20 && opcode <= 0x25) ? rt : next_cop2;
            if (dest != cop2_pending) r[cop2_pending] = cop2_value;
        }
        cop2_pending = next_cop2;
        cop2_value = cop2_read;

        if (was_delay) {
            in_delay_slot = false;
            pc = taken_target;
        } else if (schedule_delay) {
            in_delay_slot = true;
            delay_target = new_delay_target;
            pc = next_pc;
        } else {
            pc = next_pc;
        }

        ++instructions;
        unsigned elapsed = is_wait ? standby_cycles : cost;
        cycles += elapsed;
        return elapsed;
    }
};

} // namespace boothush::board
