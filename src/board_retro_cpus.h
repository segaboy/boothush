#pragma once

#include <array>
#include <cstdint>
#include <functional>

namespace boothush::board {

// Standalone NEC V30MZ (16-bit x86-186 compatible) core for WonderSwan Color (wsc.cpu_v30mz).
class CpuV30mz {
public:
    using MemReadFn = std::function<uint8_t(uint32_t)>;
    using MemWriteFn = std::function<void(uint32_t, uint8_t)>;
    using IoReadFn = std::function<uint8_t(uint16_t)>;
    using IoWriteFn = std::function<void(uint16_t, uint8_t)>;

    uint16_t ax = 0, bx = 0, cx = 0, dx = 0, si = 0, di = 0, sp = 0x3FF0, ip = 0;
    uint32_t instruction_pc = 0;
    bool zf = false, cf = false, halted = false;
    uint64_t instructions = 0, cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;

    MemReadFn mem_read;
    MemWriteFn mem_write;
    IoReadFn io_read;
    IoWriteFn io_write;

    void reset(uint16_t entry_ip = 0, uint16_t init_sp = 0x3FF0) {
        ax = bx = cx = dx = si = di = 0;
        sp = init_sp;
        ip = entry_ip;
        instruction_pc = entry_ip;
        zf = cf = halted = false;
        instructions = cycles = 0;
        faulted = false;
        fault_reason = nullptr;
    }

    unsigned step() {
        if (faulted) return 0;
        if (halted) { cycles += 16; return 16; }
        instruction_pc = ip;
        uint8_t op = fetch8();
        if (faulted) return 0;
        unsigned cyc = 4;
        switch (op) {
        case 0x90: break; // NOP
        case 0xF4: halted = true; break; // HLT
        case 0xB0: ax = static_cast<uint16_t>((ax & 0xFF00u) | fetch8()); break; // MOV AL,imm8
        case 0xB4: ax = static_cast<uint16_t>((ax & 0x00FFu) | (static_cast<uint16_t>(fetch8()) << 8)); break; // MOV AH,imm8
        case 0xB8: ax = fetch16(); break; // MOV AX,imm16
        case 0xBB: bx = fetch16(); break; // MOV BX,imm16
        case 0xB9: cx = fetch16(); break; // MOV CX,imm16
        case 0xBA: dx = fetch16(); break; // MOV DX,imm16
        case 0xA0: { uint16_t a = fetch16(); ax = static_cast<uint16_t>((ax & 0xFF00u) | mem_read(a)); cyc = 8; break; } // MOV AL,[a16]
        case 0xA2: { uint16_t a = fetch16(); mem_write(a, static_cast<uint8_t>(ax & 0xFF)); cyc = 8; break; } // MOV [a16],AL
        case 0x3C: { uint8_t im = fetch8(); uint8_t al = static_cast<uint8_t>(ax & 0xFF); zf = (al == im); cf = (al < im); break; } // CMP AL,imm8
        case 0xE4: { uint8_t p = fetch8(); ax = static_cast<uint16_t>((ax & 0xFF00u) | (io_read ? io_read(p) : mem_read(0xFF00u | p))); cyc = 8; break; } // IN AL,imm8
        case 0xE6: { uint8_t p = fetch8(); if (io_write) io_write(p, static_cast<uint8_t>(ax & 0xFF)); else mem_write(0xFF00u | p, static_cast<uint8_t>(ax & 0xFF)); cyc = 8; break; } // OUT imm8,AL
        case 0x74: { int8_t rel = static_cast<int8_t>(fetch8()); if (zf) ip = static_cast<uint16_t>(ip + rel); break; } // JZ
        case 0x75: { int8_t rel = static_cast<int8_t>(fetch8()); if (!zf) ip = static_cast<uint16_t>(ip + rel); break; } // JNZ
        case 0xEB: { int8_t rel = static_cast<int8_t>(fetch8()); ip = static_cast<uint16_t>(ip + rel); break; } // JMP rel8
        case 0xE9: { int16_t rel = static_cast<int16_t>(fetch16()); ip = static_cast<uint16_t>(ip + rel); break; } // JMP rel16
        default:
            faulted = true;
            fault_reason = "unsupported_v30mz_opcode";
            return 0;
        }
        if (faulted) return 0;
        ++instructions;
        cycles += cyc;
        return cyc;
    }

private:
    uint8_t fetch8() { return mem_read(ip++); }
    uint16_t fetch16() { uint8_t lo = fetch8(), hi = fetch8(); return static_cast<uint16_t>(lo | (hi << 8)); }
};

// Standalone Intel MCS-48 (8048) microcontroller core for Magnavox Odyssey 2 (odyssey2.cpu_8048).
class Cpu8048 {
public:
    using MemReadFn = std::function<uint8_t(uint16_t)>;
    using MemWriteFn = std::function<void(uint16_t, uint8_t)>;

    uint8_t a = 0;
    std::array<uint8_t, 8> r{};
    uint16_t pc = 0, instruction_pc = 0;
    uint64_t instructions = 0, cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;

    MemReadFn mem_read;
    MemWriteFn mem_write;

    void reset(uint16_t entry_pc = 0) {
        a = 0;
        r.fill(0);
        pc = instruction_pc = entry_pc;
        instructions = cycles = 0;
        faulted = false;
        fault_reason = nullptr;
    }

    unsigned step() {
        if (faulted) return 0;
        instruction_pc = pc;
        uint8_t op = mem_read(pc++);
        if (faulted) return 0;
        // The immediate loads, immediate XRL, jumps and MOVX forms below
        // all take two MCS-48 machine cycles of 15 oscillator clocks each.
        unsigned cyc = 30;
        switch (op) {
        case 0x00: cyc = 15; break; // NOP
        case 0x23: a = mem_read(pc++); break; // MOV A,#data
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF:
            r[op & 7] = mem_read(pc++); break; // MOV Rn,#data
        case 0x80: a = mem_read(0x0100u | r[0]); cyc = 30; break; // MOVX A,@R0 (external VDC/mailbox)
        case 0x81: a = mem_read(0x0100u | r[1]); cyc = 30; break; // MOVX A,@R1
        case 0x90: mem_write(0x0100u | r[0], a); cyc = 30; break; // MOVX @R0,A
        case 0x91: mem_write(0x0100u | r[1], a); cyc = 30; break; // MOVX @R1,A
        case 0xD3: a ^= mem_read(pc++); break; // XRL A,#data
        case 0xC6: { uint8_t dst = mem_read(pc++); if (a == 0) pc = static_cast<uint16_t>((pc & 0x0F00u) | dst); break; } // JZ
        case 0x96: { uint8_t dst = mem_read(pc++); if (a != 0) pc = static_cast<uint16_t>((pc & 0x0F00u) | dst); break; } // JNZ
        case 0x04: { uint8_t dst = mem_read(pc++); pc = dst; break; } // JMP page0
        default:
            faulted = true;
            fault_reason = "unsupported_8048_opcode";
            return 0;
        }
        if (faulted) return 0;
        ++instructions;
        cycles += cyc;
        return cyc;
    }
};

// Standalone General Instrument CP1610 16-bit CPU core for Intellivision (intellivision.cpu_cp1610).
class CpuCp1610 {
public:
    using Read16Fn = std::function<uint16_t(uint16_t)>;
    using Write16Fn = std::function<void(uint16_t, uint16_t)>;

    std::array<uint16_t, 8> r{}; // r[7]=PC, r[6]=SP
    uint16_t instruction_pc = 0;
    bool zf = false;
    uint64_t instructions = 0, cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;

    Read16Fn read16;
    Write16Fn write16;

    void reset(uint16_t entry_pc = 0) {
        r.fill(0);
        r[7] = entry_pc;
        instruction_pc = entry_pc;
        zf = false;
        instructions = cycles = 0;
        faulted = false;
        fault_reason = nullptr;
    }

    unsigned step() {
        if (faulted) return 0;
        instruction_pc = r[7];
        uint16_t op = read16(r[7]++);
        if (faulted) return 0;
        unsigned cyc = 6;
        uint16_t grp = op & 0x03F8u;
        uint16_t reg = op & 7u;
        if (op == 0x0034) { /* NOP */ }
        else if (grp == 0x02B8) { r[reg] = read16(r[7]++); zf = (r[reg] == 0); cyc = 8; } // MVII #imm,Rr
        else if (grp == 0x0280) { uint16_t a = read16(r[7]++); r[reg] = read16(a); zf = (r[reg] == 0); cyc = 10; } // MVI addr,Rr
        else if (grp == 0x0240) { uint16_t a = read16(r[7]++); write16(a, r[reg]); cyc = 11; } // MVO Rr,addr
        else if (grp == 0x03B8) { uint16_t im = read16(r[7]++); zf = (r[reg] == im); cyc = 8; } // CMPI #imm,Rr
        else if (op == 0x0200) { uint16_t dst = read16(r[7]++); r[7] = dst; cyc = 7; } // B addr (direct target)
        else if (op == 0x0204) { uint16_t dst = read16(r[7]++); if (zf) r[7] = dst; cyc = 7; } // BEQ addr
        else if (op == 0x020C) { uint16_t dst = read16(r[7]++); if (!zf) r[7] = dst; cyc = 7; } // BNEQ addr
        else {
            faulted = true;
            fault_reason = "unsupported_cp1610_opcode";
            return 0;
        }
        if (faulted) return 0;
        ++instructions;
        cycles += cyc;
        return cyc;
    }
};

// Standalone Toshiba TLCS-900/H 32-bit CISC core for Neo Geo Pocket Color (ngpc.cpu_tlcs900h).
class CpuTlcs900h {
public:
    using Read8Fn = std::function<uint8_t(uint32_t)>;
    using Write8Fn = std::function<void(uint32_t, uint8_t)>;

    std::array<uint32_t, 4> x{}; // XWA=0, XBC=1, XDE=2, XHL=3
    uint32_t pc = 0, instruction_pc = 0;
    bool zf = false;
    uint64_t instructions = 0, cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;

    Read8Fn read8;
    Write8Fn write8;

    void reset(uint32_t entry_pc = 0) {
        x.fill(0);
        pc = instruction_pc = entry_pc;
        zf = false;
        instructions = cycles = 0;
        faulted = false;
        fault_reason = nullptr;
    }

    unsigned step() {
        if (faulted) return 0;
        instruction_pc = pc;
        uint8_t op = read8(pc++);
        if (faulted) return 0;
        unsigned cyc = 4;
        switch (op) {
        case 0x00: break; // NOP
        case 0x20: case 0x21: case 0x22: case 0x23: { // LD r8,imm8 (A=0, B=1, C=2, D=3)
            uint8_t v = read8(pc++);
            x[op & 3] = (x[op & 3] & 0xFFFFFF00u) | v;
            break;
        }
        case 0xC1: { // LD A,(a16)
            uint16_t a = fetch16();
            x[0] = (x[0] & 0xFFFFFF00u) | read8(a);
            cyc = 8;
            break;
        }
        case 0xF1: { // LD (a16),A
            uint16_t a = fetch16();
            write8(a, static_cast<uint8_t>(x[0] & 0xFF));
            cyc = 8;
            break;
        }
        case 0xCF: { // CP A,imm8
            uint8_t im = read8(pc++);
            zf = ((x[0] & 0xFFu) == im);
            break;
        }
        case 0x66: { int8_t rel = static_cast<int8_t>(read8(pc++)); if (zf) pc = static_cast<uint32_t>(static_cast<int32_t>(pc) + rel); break; } // JR Z
        case 0x6E: { int8_t rel = static_cast<int8_t>(read8(pc++)); if (!zf) pc = static_cast<uint32_t>(static_cast<int32_t>(pc) + rel); break; } // JR NZ
        case 0x68: { int8_t rel = static_cast<int8_t>(read8(pc++)); pc = static_cast<uint32_t>(static_cast<int32_t>(pc) + rel); break; } // JR
        case 0x1A: { pc = fetch16(); cyc = 6; break; } // JP a16
        default:
            faulted = true;
            fault_reason = "unsupported_tlcs900h_opcode";
            return 0;
        }
        if (faulted) return 0;
        ++instructions;
        cycles += cyc;
        return cyc;
    }

private:
    uint16_t fetch16() {
        uint8_t lo = read8(pc++);
        uint8_t hi = read8(pc++);
        return static_cast<uint16_t>(lo | (hi << 8));
    }
};

} // namespace boothush::board
