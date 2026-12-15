#pragma once

#include <array>
#include <cstdint>
#include <functional>

namespace boothush::board {

// Scalar RSP subset for custom boards. Fetches come from IMEM, scalar data
// transfers wrap bytewise in DMEM. Addresses below are local to this master.
// No vector unit, DMA, MI interrupt line, exception vectors or timing model.
class CpuRsp {
public:
    std::function<uint32_t(uint32_t)> read32;  // big-endian instruction
    std::function<uint8_t(uint32_t)> read8;
    std::function<void(uint32_t, uint8_t)> write8;
    std::array<uint32_t, 32> r{};
    uint32_t pc = 0, instruction_pc = 0, delay_target = 0;
    bool in_delay_slot = false;
    bool halted = true, broke = false;
    unsigned standby_cycles = 64;
    uint64_t instructions = 0, cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;
    uint32_t fault_opcode = 0;

    void set_pc(uint32_t address) {
        pc = address & 0xffcu;
        in_delay_slot = false;
        delay_target = 0;
    }

    void reset(uint32_t entry_pc = 0) {
        set_pc(entry_pc);
        instruction_pc = pc;
        r.fill(0);
        halted = true;
        broke = false;
        instructions = cycles = 0;
        faulted = false;
        fault_reason = nullptr;
        fault_opcode = 0;
    }

    uint32_t status() const { return (halted ? 1u : 0u) | (broke ? 2u : 0u); }

    void write_status(uint32_t commands) {
        // Command pairs cancel. HALT release is independent of the BROKE latch.
        if (commands & ~7u) {
            fault("unsupported_rsp_status_command");
            return;
        }
        if ((commands & 3u) == 1u) halted = false;
        if ((commands & 3u) == 2u) halted = true;
        if (commands & 4u) broke = false;
    }

    unsigned step() {
        if (faulted) return 0;
        if (halted) {
            cycles += standby_cycles;
            return standby_cycles;
        }
        instruction_pc = pc;
        const uint32_t op = read32(pc);
        fault_opcode = op;
        if (faulted) return 0;

        const unsigned opcode = op >> 26;
        const unsigned rs = (op >> 21) & 31u, rt = (op >> 16) & 31u;
        const unsigned rd = (op >> 11) & 31u, sh = (op >> 6) & 31u;
        const uint32_t a = r[rs], b = r[rt], imm = op & 0xffffu;
        const uint32_t ext = (imm ^ 0x8000u) - 0x8000u;
        const uint32_t ea = a + ext;
        uint32_t next = (pc + 4u) & 0xffcu;
        const uint32_t resume = in_delay_slot ? delay_target : next;
        bool delayed = false;
        auto jump = [&](uint32_t target) {
            if (in_delay_slot) return fault("unsupported_rsp_nested_branch");
            delay_target = target & 0xffcu;
            delayed = true;
        };
        auto branch = [&](bool take) { jump(next + (take ? ext << 2 : 4u)); };

        switch (opcode) {
        case 0:
            switch (op & 63u) {
            case 0x00: r[rd] = b << sh; break;                                 // SLL, NOP
            case 0x02: r[rd] = b >> sh; break;                                 // SRL
            case 0x03: r[rd] = uint32_t(int32_t(b) >> sh); break;              // SRA
            case 0x04: r[rd] = b << (a & 31u); break;                          // SLLV
            case 0x06: r[rd] = b >> (a & 31u); break;                          // SRLV
            case 0x07: r[rd] = uint32_t(int32_t(b) >> (a & 31u)); break;       // SRAV
            case 0x08: jump(a); break;                                         // JR
            case 0x0d: halted = broke = true; break;                           // BREAK
            case 0x20: case 0x21: r[rd] = a + b; break;                        // ADD, ADDU
            case 0x22: case 0x23: r[rd] = a - b; break;                        // SUB, SUBU
            case 0x24: r[rd] = a & b; break;
            case 0x25: r[rd] = a | b; break;
            case 0x26: r[rd] = a ^ b; break;
            case 0x27: r[rd] = ~(a | b); break;
            case 0x2a: r[rd] = int32_t(a) < int32_t(b); break;                 // SLT
            case 0x2b: r[rd] = a < b; break;                                   // SLTU
            default: fault("unsupported_rsp_special"); break;
            }
            break;
        case 0x01:
            if (rt > 1u) fault("unsupported_rsp_regimm");
            else branch(rt ? int32_t(a) >= 0 : int32_t(a) < 0);                // BGEZ, BLTZ
            break;
        case 0x02: jump(op << 2); break;                                       // J
        case 0x04: branch(a == b); break;                                      // BEQ
        case 0x05: branch(a != b); break;                                      // BNE
        case 0x06: branch(int32_t(a) <= 0); break;                             // BLEZ
        case 0x07: branch(int32_t(a) > 0); break;                              // BGTZ
        case 0x08: case 0x09: r[rt] = ea; break;                               // ADDI, ADDIU
        case 0x0a: r[rt] = int32_t(a) < int32_t(ext); break;                   // SLTI
        case 0x0b: r[rt] = a < ext; break;                                     // SLTIU
        case 0x0c: r[rt] = a & imm; break;
        case 0x0d: r[rt] = a | imm; break;
        case 0x0e: r[rt] = a ^ imm; break;
        case 0x0f: r[rt] = imm << 16; break;                                   // LUI
        case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: {               // LB/H/W, LBU/HU
            const unsigned bytes = (opcode & 3u) + 1u;
            uint32_t v = 0;
            for (unsigned i = 0; i < bytes && !faulted; ++i)
                v = (v << 8) | read8(0x1000u | ((ea + i) & 0xfffu));
            const uint32_t sign = (opcode & 4u) ? 0u : 1u << (8u * bytes - 1u);
            if (!faulted) r[rt] = (v ^ sign) - sign;
            break;
        }
        case 0x28: case 0x29: case 0x2b: {                                     // SB, SH, SW
            const unsigned bytes = (opcode & 3u) + 1u;
            for (unsigned i = 0; i < bytes && !faulted; ++i)
                write8(0x1000u | ((ea + i) & 0xfffu), uint8_t(b >> (8u * (bytes - 1u - i))));
            break;
        }
        default: fault("unsupported_rsp_opcode"); break;
        }
        r[0] = 0;
        if (faulted) return 0;
        in_delay_slot = delayed;
        pc = resume;
        ++instructions;
        ++cycles;
        return 1;
    }

private:
    void fault(const char *reason) {
        faulted = true;
        fault_reason = reason;
    }
};

} // namespace boothush::board
