#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>

namespace boothush::board {

// TOM scalar local-RAM profile. The board supplies big-endian bus callbacks.
// An M68000 programs G_PC then GPUGO. Only a GPU STORE may stop the core.
// See docs/idea0002-jag-gpu.md for supported operations and timing.
class JaguarGpu {
public:
    static constexpr uint32_t local_base = 0xf03000;
    static constexpr uint32_t local_limit = local_base + 4096;
    static constexpr uint32_t control_base = 0xf02100;
    static constexpr uint32_t g_flags = 0, g_end = 12, g_pc = 16, g_ctrl = 20;
    static constexpr unsigned standby_cost = 64;
    std::array<uint32_t, 32> r{};
    uint32_t pc = local_base, instruction_pc = local_base;
    uint64_t instructions = 0, cycles = 0, standby_cycles = 0, starts = 0, halts = 0;
    bool running = false, faulted = false;
    const char *fault_reason = nullptr;
    uint16_t fault_opcode = 0;
    std::function<uint16_t(uint32_t)> read16;
    std::function<uint32_t(uint32_t)> read32;
    std::function<void(uint32_t, uint32_t)> write32;

    void reset(uint32_t entry_pc = local_base) {
        pc = instruction_pc = entry_pc;
        r.fill(0);
        instructions = cycles = standby_cycles = starts = halts = 0;
        running = faulted = pc_armed = false;
        fault_reason = nullptr;
        fault_opcode = flags = 0;
        pending_offset = no_offset;
        pending_high = 0;
    }

    bool read_control(uint32_t offset, unsigned width, uint32_t &value) const {
        if (!valid_access(offset, width)) return false;
        uint32_t word;
        switch (offset & ~3u) {
        case g_flags: word = flags; break;
        case g_pc: word = pc; break;
        case g_ctrl: word = 0x2000u | uint32_t(running); break; // production version 2
        default: return false;
        }
        value = width == 4 ? word : (offset & 2u) ? word & 0xffffu : word >> 16;
        return true;
    }

    // Board 68000 callbacks can split a MOVE.L into two big-endian bus cycles.
    // Do not expose a partially updated PC or issue two GPUGO transitions.
    bool write_control(uint32_t offset, unsigned width, uint32_t value) {
        if (!valid_access(offset, width) || faulted || running) return false;
        const uint32_t reg = offset & ~3u;
        if (reg != g_end && reg != g_pc && reg != g_ctrl) return false;
        if (width == 2 && !(offset & 2u)) {
            pending_offset = reg;
            pending_high = value << 16;
            return true;
        }
        if (width == 2) {
            const bool paired = pending_offset == reg;
            pending_offset = no_offset;
            if (!paired) return false;
            value = pending_high | (value & 0xffffu);
        }
        pending_offset = no_offset;
        if (reg == g_end) return value == 7 || value == 0x00070007;
        if (reg == g_pc) {
            if (!local(value, 2)) return false;
            pc = value;
            pc_armed = true;
            return true;
        }
        if (value == 0) return true;
        if (value != 1 || !pc_armed) return false;
        pc_armed = false;
        running = true;
        ++starts;
        return true;
    }

    unsigned step() {
        if (faulted) return 0;
        if (!running) {
            standby_cycles += standby_cost;
            return standby_cost;
        }
        instruction_pc = pc;
        fault_opcode = 0;
        if (!local(pc, 2) || !read16) return fail("jag_gpu_bad_fetch");
        const uint16_t op = fault_opcode = read16(pc);
        if (faulted) return 0;
        const unsigned a = (op >> 5) & 31u, b = op & 31u;
        const unsigned quick = a ? a : 32;
        const uint32_t src = r[a];
        uint32_t &dst = r[b];
        uint32_t next_pc = pc + 2;
        unsigned cost = 1;
        switch (op >> 10) {
        case 0x00: // ADD
        case 0x02: { // ADDQ
            const uint32_t addend = (op >> 10) == 0 ? src : quick;
            dst += addend;
            carry(dst < addend);
            zn(dst);
            break;
        }
        case 0x06: // SUBQ
            carry(dst < quick);
            dst -= quick;
            zn(dst);
            break;
        case 0x09: dst &= src; zn(dst); break; // AND
        case 0x0a: dst |= src; zn(dst); break; // OR
        case 0x0c: dst = ~dst; zn(dst); break; // NOT
        case 0x10: dst = uint32_t(uint16_t(src)) * uint16_t(dst); zn(dst); break; // MULT
        case 0x18: // SHLQ encodes 32 - count
            carry((dst >> 31) != 0);
            dst = a ? dst << (32 - a) : 0;
            zn(dst);
            break;
        case 0x19: // SHRQ
            carry((dst & 1u) != 0);
            dst = a ? dst >> a : 0;
            zn(dst);
            break;
        case 0x20: // SAT8
            dst = uint32_t(std::clamp(int32_t(dst), 0, 255));
            zn(dst);
            break;
        case 0x22: dst = src; break; // MOVE
        case 0x23: dst = a; break; // MOVEQ
        case 0x26: { // MOVEI, low halfword first even with BIG_INST set
            if (pc > local_limit - 6) return fail("jag_gpu_short_immediate");
            const uint32_t low = read16(pc + 2);
            if (faulted) return 0;
            const uint32_t high = read16(pc + 4);
            if (faulted) return 0;
            dst = low | high << 16;
            next_pc += 4;
            cost = 3;
            break;
        }
        case 0x29: { // LOAD (Ra),Rb
            if (!local(src, 4) || !read32) return fail("jag_gpu_bad_load");
            const uint32_t value = read32(src);
            if (faulted) return 0;
            dst = value;
            cost = 3;
            break;
        }
        case 0x2f: // STORE Rb,(Ra)
            if (src == control_base + g_ctrl) {
                if (dst != 0) return fail("jag_gpu_bad_self_stop");
                running = false;
                ++halts;
            } else {
                if (!local(src, 4) || !write32) return fail("jag_gpu_bad_store");
                write32(src, dst);
                if (faulted) return 0;
            }
            break;
        case 0x39: break; // NOP
        default: return fail("unsupported_jag_gpu_opcode");
        }
        pc = next_pc;
        cycles += cost;
        ++instructions;
        return cost;
    }

private:
    static constexpr uint32_t no_offset = 0xffffffffu;
    uint32_t pending_offset = no_offset, pending_high = 0;
    uint16_t flags = 0;
    bool pc_armed = false;
    static bool valid_access(uint32_t offset, unsigned width) {
        return offset < 32 && ((width == 4 && !(offset & 3u)) ||
                               (width == 2 && !(offset & 1u)));
    }
    static bool local(uint32_t address, unsigned width) {
        return address >= local_base && address < local_limit && !(address & (width - 1));
    }
    void zn(uint32_t value) {
        flags = (flags & 2u) | (value == 0 ? 1u : 0u) | ((value >> 29) & 4u);
    }
    void carry(bool bit) { flags = (flags & 5u) | (bit ? 2u : 0u); }
    unsigned fail(const char *reason) {
        faulted = true;
        fault_reason = reason;
        running = false;
        return 0;
    }
};

} // namespace boothush::board
