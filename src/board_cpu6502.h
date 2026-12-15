#pragma once

#include <cstdint>
#include <functional>

namespace boothush::board {

// Clean, reusable 151-opcode MOS 6502 / Ricoh 2A03 / MOS 6507 CPU core.
// Uses pluggable bus read/write callbacks and configurable address width mask
// (0xFFFF for 6502/2A03, 0x1FFF for Atari 2600 6507).
class Cpu6502 {
public:
    using ReadFn = std::function<uint8_t(uint16_t)>;
    using WriteFn = std::function<void(uint16_t, uint8_t)>;

    static constexpr uint8_t FLAG_C = 0x01;
    static constexpr uint8_t FLAG_Z = 0x02;
    static constexpr uint8_t FLAG_I = 0x04;
    static constexpr uint8_t FLAG_D = 0x08;
    static constexpr uint8_t FLAG_B = 0x10;
    static constexpr uint8_t FLAG_U = 0x20;
    static constexpr uint8_t FLAG_V = 0x40;
    static constexpr uint8_t FLAG_N = 0x80;

    uint16_t pc = 0;
    uint16_t instruction_pc = 0;
    uint8_t a = 0, x = 0, y = 0, sp = 0xFD, p = 0x24;
    uint16_t addr_mask = 0xFFFF;
    // Additional 8-bit instructions only. This is not a native-mode 65C816.
    enum class Variant { Nmos, Cmos, Emulation816 };
    Variant variant = Variant::Nmos;
    bool waiting = false;
    uint64_t instructions = 0;
    uint64_t cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;
    uint16_t fault_address = 0;
    uint8_t fault_opcode = 0;

    ReadFn bus_read;
    WriteFn bus_write;

    void reset_at(uint16_t entry) {
        a = x = y = 0;
        sp = 0xFD;
        p = 0x24;
        instructions = 0;
        cycles = 0;
        faulted = false;
        fault_reason = nullptr;
        waiting = false;
        pc = instruction_pc = entry;
    }

    void reset() {
        reset_at(0);
        uint16_t vec = static_cast<uint16_t>(0xFFFC & addr_mask);
        uint8_t lo = rd(vec);
        uint8_t hi = rd(static_cast<uint16_t>((vec + 1) & addr_mask));
        pc = instruction_pc = static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }

    // Executes one instruction; returns elapsed CPU cycles (0 on fault).
    unsigned step() {
        if (faulted) return 0;
        if (waiting) { ++cycles; return 1; } // No external interrupt source wired yet.
        static constexpr uint8_t kCycles[256] = {
            7,6,0,0,0,3,5,0,3,2,2,0,0,4,6,0, 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
            6,6,0,0,3,3,5,0,4,2,2,0,4,4,6,0, 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
            6,6,0,0,0,3,5,0,3,2,2,0,3,4,6,0, 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
            6,6,0,0,0,3,5,0,4,2,2,0,5,4,6,0, 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
            0,6,0,0,3,3,3,0,2,0,2,0,4,4,4,0, 2,6,0,0,4,4,4,0,2,5,2,0,0,5,0,0,
            2,6,2,0,3,3,3,0,2,2,2,0,4,4,4,0, 2,5,0,0,4,4,4,0,2,4,2,0,4,4,4,0,
            2,6,0,0,3,3,5,0,2,2,2,0,4,4,6,0, 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
            2,6,0,0,3,3,5,0,2,2,2,0,4,4,6,0, 2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0
        };

        instruction_pc = pc;
        uint8_t old_a = a, old_x = x, old_y = y, old_p = p, old_sp = sp;
        extra_ = 0;
        uint8_t op = fetch8();
        fault_opcode = op;
        if (faulted) {
            pc = instruction_pc;
            return 0;
        }
        // A zero table entry is not a documented NMOS instruction. Never run
        // CMOS opcodes on the 2A03/6507 or count a zero-cycle instruction.
        if (!kCycles[op] && (variant == Variant::Nmos ||
                            (op == 0xCB && variant != Variant::Emulation816))) {
            faulted = true;
            fault_reason = "unsupported_6502_opcode";
            fault_address = pc = instruction_pc;
            return 0;
        }

        switch (op) {
        // LDA
        case 0xA9: a = fetch8(); nz(a); break;
        case 0xA5: a = rd(zp()); nz(a); break;
        case 0xB5: a = rd(zpx()); nz(a); break;
        case 0xAD: a = rd(abs16()); nz(a); break;
        case 0xBD: a = rd(absx(true)); nz(a); break;
        case 0xB9: a = rd(absy(true)); nz(a); break;
        case 0xA1: a = rd(indx()); nz(a); break;
        case 0xB1: a = rd(indy(true)); nz(a); break;
        // LDX
        case 0xA2: x = fetch8(); nz(x); break;
        case 0xA6: x = rd(zp()); nz(x); break;
        case 0xB6: x = rd(zpy()); nz(x); break;
        case 0xAE: x = rd(abs16()); nz(x); break;
        case 0xBE: x = rd(absy(true)); nz(x); break;
        // LDY
        case 0xA0: y = fetch8(); nz(y); break;
        case 0xA4: y = rd(zp()); nz(y); break;
        case 0xB4: y = rd(zpx()); nz(y); break;
        case 0xAC: y = rd(abs16()); nz(y); break;
        case 0xBC: y = rd(absx(true)); nz(y); break;
        // STA
        case 0x85: wr(zp(), a); break;
        case 0x95: wr(zpx(), a); break;
        case 0x8D: wr(abs16(), a); break;
        case 0x9D: wr(absx(false), a); break;
        case 0x99: wr(absy(false), a); break;
        case 0x81: wr(indx(), a); break;
        case 0x91: wr(indy(false), a); break;
        // STX
        case 0x86: wr(zp(), x); break;
        case 0x96: wr(zpy(), x); break;
        case 0x8E: wr(abs16(), x); break;
        // STY
        case 0x84: wr(zp(), y); break;
        case 0x94: wr(zpx(), y); break;
        case 0x8C: wr(abs16(), y); break;
        // Transfers
        case 0xAA: x = a; nz(x); break;
        case 0xA8: y = a; nz(y); break;
        case 0x8A: a = x; nz(a); break;
        case 0x98: a = y; nz(a); break;
        case 0xBA: x = sp; nz(x); break;
        case 0x9A: sp = x; break;
        // ALU: ORA, AND, EOR, ADC, SBC
        case 0x09: a |= fetch8(); nz(a); break;
        case 0x05: a |= rd(zp()); nz(a); break;
        case 0x15: a |= rd(zpx()); nz(a); break;
        case 0x0D: a |= rd(abs16()); nz(a); break;
        case 0x1D: a |= rd(absx(true)); nz(a); break;
        case 0x19: a |= rd(absy(true)); nz(a); break;
        case 0x01: a |= rd(indx()); nz(a); break;
        case 0x11: a |= rd(indy(true)); nz(a); break;

        case 0x29: a &= fetch8(); nz(a); break;
        case 0x25: a &= rd(zp()); nz(a); break;
        case 0x35: a &= rd(zpx()); nz(a); break;
        case 0x2D: a &= rd(abs16()); nz(a); break;
        case 0x3D: a &= rd(absx(true)); nz(a); break;
        case 0x39: a &= rd(absy(true)); nz(a); break;
        case 0x21: a &= rd(indx()); nz(a); break;
        case 0x31: a &= rd(indy(true)); nz(a); break;

        case 0x49: a ^= fetch8(); nz(a); break;
        case 0x45: a ^= rd(zp()); nz(a); break;
        case 0x55: a ^= rd(zpx()); nz(a); break;
        case 0x4D: a ^= rd(abs16()); nz(a); break;
        case 0x5D: a ^= rd(absx(true)); nz(a); break;
        case 0x59: a ^= rd(absy(true)); nz(a); break;
        case 0x41: a ^= rd(indx()); nz(a); break;
        case 0x51: a ^= rd(indy(true)); nz(a); break;

        case 0x69: adc(fetch8()); break;
        case 0x65: adc(rd(zp())); break;
        case 0x75: adc(rd(zpx())); break;
        case 0x6D: adc(rd(abs16())); break;
        case 0x7D: adc(rd(absx(true))); break;
        case 0x79: adc(rd(absy(true))); break;
        case 0x61: adc(rd(indx())); break;
        case 0x71: adc(rd(indy(true))); break;

        case 0xE9: adc(static_cast<uint8_t>(~fetch8())); break;
        case 0xE5: adc(static_cast<uint8_t>(~rd(zp()))); break;
        case 0xF5: adc(static_cast<uint8_t>(~rd(zpx()))); break;
        case 0xED: adc(static_cast<uint8_t>(~rd(abs16()))); break;
        case 0xFD: adc(static_cast<uint8_t>(~rd(absx(true)))); break;
        case 0xF9: adc(static_cast<uint8_t>(~rd(absy(true)))); break;
        case 0xE1: adc(static_cast<uint8_t>(~rd(indx()))); break;
        case 0xF1: adc(static_cast<uint8_t>(~rd(indy(true)))); break;

        // CMP, CPX, CPY, BIT
        case 0xC9: cmp(a, fetch8()); break;
        case 0xC5: cmp(a, rd(zp())); break;
        case 0xD5: cmp(a, rd(zpx())); break;
        case 0xCD: cmp(a, rd(abs16())); break;
        case 0xDD: cmp(a, rd(absx(true))); break;
        case 0xD9: cmp(a, rd(absy(true))); break;
        case 0xC1: cmp(a, rd(indx())); break;
        case 0xD1: cmp(a, rd(indy(true))); break;
        case 0xE0: cmp(x, fetch8()); break;
        case 0xE4: cmp(x, rd(zp())); break;
        case 0xEC: cmp(x, rd(abs16())); break;
        case 0xC0: cmp(y, fetch8()); break;
        case 0xC4: cmp(y, rd(zp())); break;
        case 0xCC: cmp(y, rd(abs16())); break;
        case 0x24: bit_op(rd(zp())); break;
        case 0x2C: bit_op(rd(abs16())); break;

        // Shifts/rotates
        case 0x0A: a = asl(a); break;
        case 0x06: rmw(zp(), [this](uint8_t v) { return asl(v); }); break;
        case 0x16: rmw(zpx(), [this](uint8_t v) { return asl(v); }); break;
        case 0x0E: rmw(abs16(), [this](uint8_t v) { return asl(v); }); break;
        case 0x1E: rmw(absx(false), [this](uint8_t v) { return asl(v); }); break;
        case 0x4A: a = lsr(a); break;
        case 0x46: rmw(zp(), [this](uint8_t v) { return lsr(v); }); break;
        case 0x56: rmw(zpx(), [this](uint8_t v) { return lsr(v); }); break;
        case 0x4E: rmw(abs16(), [this](uint8_t v) { return lsr(v); }); break;
        case 0x5E: rmw(absx(false), [this](uint8_t v) { return lsr(v); }); break;
        case 0x2A: a = rol(a); break;
        case 0x26: rmw(zp(), [this](uint8_t v) { return rol(v); }); break;
        case 0x36: rmw(zpx(), [this](uint8_t v) { return rol(v); }); break;
        case 0x2E: rmw(abs16(), [this](uint8_t v) { return rol(v); }); break;
        case 0x3E: rmw(absx(false), [this](uint8_t v) { return rol(v); }); break;
        case 0x6A: a = ror(a); break;
        case 0x66: rmw(zp(), [this](uint8_t v) { return ror(v); }); break;
        case 0x76: rmw(zpx(), [this](uint8_t v) { return ror(v); }); break;
        case 0x6E: rmw(abs16(), [this](uint8_t v) { return ror(v); }); break;
        case 0x7E: rmw(absx(false), [this](uint8_t v) { return ror(v); }); break;

        // INC/DEC
        case 0xE8: nz(++x); break;
        case 0xCA: nz(--x); break;
        case 0xC8: nz(++y); break;
        case 0x88: nz(--y); break;
        case 0xE6: rmw(zp(), [this](uint8_t v) { ++v; nz(v); return v; }); break;
        case 0xF6: rmw(zpx(), [this](uint8_t v) { ++v; nz(v); return v; }); break;
        case 0xEE: rmw(abs16(), [this](uint8_t v) { ++v; nz(v); return v; }); break;
        case 0xFE: rmw(absx(false), [this](uint8_t v) { ++v; nz(v); return v; }); break;
        case 0xC6: rmw(zp(), [this](uint8_t v) { --v; nz(v); return v; }); break;
        case 0xD6: rmw(zpx(), [this](uint8_t v) { --v; nz(v); return v; }); break;
        case 0xCE: rmw(abs16(), [this](uint8_t v) { --v; nz(v); return v; }); break;
        case 0xDE: rmw(absx(false), [this](uint8_t v) { --v; nz(v); return v; }); break;

        // Flags
        case 0x18: p &= static_cast<uint8_t>(~FLAG_C); break;
        case 0x38: p |= FLAG_C; break;
        case 0x58: p &= static_cast<uint8_t>(~FLAG_I); break;
        case 0x78: p |= FLAG_I; break;
        case 0xD8: p &= static_cast<uint8_t>(~FLAG_D); break;
        case 0xF8: p |= FLAG_D; break;
        case 0xB8: p &= static_cast<uint8_t>(~FLAG_V); break;

        // Jumps/calls/stack
        case 0x4C: pc = abs16(); break;
        case 0x6C: {
            uint16_t ptr = abs16();
            uint8_t lo = rd(ptr);
            uint16_t next = variant == Variant::Nmos
                ? static_cast<uint16_t>((ptr & 0xFF00) | static_cast<uint8_t>(ptr + 1))
                : static_cast<uint16_t>(ptr + 1);
            uint8_t hi = rd(next);
            pc = static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
            if (variant == Variant::Cmos) ++extra_;
            break;
        }
        case 0x20: {
            uint16_t dst = abs16();
            uint16_t ret = static_cast<uint16_t>(pc - 1);
            push(static_cast<uint8_t>(ret >> 8));
            push(static_cast<uint8_t>(ret & 0xFF));
            pc = dst;
            break;
        }
        case 0x60: {
            uint8_t lo = pop(), hi = pop();
            pc = static_cast<uint16_t>(((static_cast<uint16_t>(hi) << 8) | lo) + 1);
            break;
        }
        case 0x40: {
            p = static_cast<uint8_t>((pop() & ~FLAG_B) | FLAG_U);
            uint8_t lo = pop(), hi = pop();
            pc = static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
            break;
        }
        case 0x48: push(a); break;
        case 0x08: push(static_cast<uint8_t>(p | FLAG_B | FLAG_U)); break;
        case 0x68: a = pop(); nz(a); break;
        case 0x28: p = static_cast<uint8_t>((pop() & ~FLAG_B) | FLAG_U); break;
        case 0x00: {
            fetch8();
            push(static_cast<uint8_t>(pc >> 8));
            push(static_cast<uint8_t>(pc & 0xFF));
            push(static_cast<uint8_t>(p | FLAG_B | FLAG_U));
            p |= FLAG_I;
            uint16_t vec = static_cast<uint16_t>(0xFFFE & addr_mask);
            uint8_t lo = rd(vec);
            uint8_t hi = rd(static_cast<uint16_t>((vec + 1) & addr_mask));
            pc = static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
            break;
        }

        // Branches
        case 0xF0: branch((p & FLAG_Z) != 0); break;
        case 0xD0: branch((p & FLAG_Z) == 0); break;
        case 0x90: branch((p & FLAG_C) == 0); break;
        case 0xB0: branch((p & FLAG_C) != 0); break;
        case 0x30: branch((p & FLAG_N) != 0); break;
        case 0x10: branch((p & FLAG_N) == 0); break;
        case 0x50: branch((p & FLAG_V) == 0); break;
        case 0x70: branch((p & FLAG_V) != 0); break;
        case 0x80: extra_ = 2; branch(true); break; // BRA, plus taken/page penalties
        case 0x64: wr(zp(), 0); extra_ = 3; break;   // STZ zp
        case 0x74: wr(zpx(), 0); extra_ = 4; break;  // STZ zp,X
        case 0x9C: wr(abs16(), 0); extra_ = 4; break; // STZ abs
        case 0x9E: wr(absx(false), 0); extra_ = 5; break; // STZ abs,X
        case 0xDA: push(x); extra_ = 3; break;      // PHX
        case 0xFA: x = pop(); nz(x); extra_ = 4; break; // PLX
        case 0x5A: push(y); extra_ = 3; break;      // PHY
        case 0x7A: y = pop(); nz(y); extra_ = 4; break; // PLY
        case 0xCB: waiting = true; extra_ = 3; break; // WAI
        case 0xEA: break; // NOP
        default:
            faulted = true;
            fault_reason = "unsupported_6502_opcode";
            fault_address = instruction_pc;
            break;
        }

        if (faulted) {
            pc = instruction_pc;
            a = old_a; x = old_x; y = old_y; p = old_p; sp = old_sp;
            return 0;
        }
        ++instructions;
        unsigned elapsed = kCycles[op] + extra_;
        cycles += elapsed;
        return elapsed;
    }

private:
    unsigned extra_ = 0;

    uint8_t rd(uint16_t addr) {
        if (faulted) return 0;
        return bus_read(static_cast<uint16_t>(addr & addr_mask));
    }
    void wr(uint16_t addr, uint8_t val) {
        if (faulted) return;
        bus_write(static_cast<uint16_t>(addr & addr_mask), val);
    }
    uint8_t fetch8() {
        uint8_t v = rd(pc);
        ++pc; // The 6507 has a full PC even though only 13 address pins reach the bus.
        return v;
    }
    uint16_t abs16() {
        uint8_t lo = fetch8();
        uint8_t hi = fetch8();
        return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }
    uint16_t zp() { return fetch8(); }
    uint16_t zpx() { return static_cast<uint8_t>(fetch8() + x); }
    uint16_t zpy() { return static_cast<uint8_t>(fetch8() + y); }
    uint16_t absx(bool page_penalty) {
        uint16_t base = abs16();
        uint16_t eff = static_cast<uint16_t>(base + x);
        if (page_penalty && ((base ^ eff) & 0xFF00)) ++extra_;
        return eff;
    }
    uint16_t absy(bool page_penalty) {
        uint16_t base = abs16();
        uint16_t eff = static_cast<uint16_t>(base + y);
        if (page_penalty && ((base ^ eff) & 0xFF00)) ++extra_;
        return eff;
    }
    uint16_t indx() {
        uint8_t ptr = static_cast<uint8_t>(fetch8() + x);
        uint8_t lo = rd(ptr);
        uint8_t hi = rd(static_cast<uint8_t>(ptr + 1));
        return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }
    uint16_t indy(bool page_penalty) {
        uint8_t ptr = fetch8();
        uint8_t lo = rd(ptr);
        uint8_t hi = rd(static_cast<uint8_t>(ptr + 1));
        uint16_t base = static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
        uint16_t eff = static_cast<uint16_t>(base + y);
        if (page_penalty && ((base ^ eff) & 0xFF00)) ++extra_;
        return eff;
    }
    void nz(uint8_t v) {
        p = static_cast<uint8_t>((p & ~(FLAG_N | FLAG_Z)) | (v & 0x80) | (v == 0 ? FLAG_Z : 0));
    }
    void adc(uint8_t v) {
        uint16_t sum = static_cast<uint16_t>(a) + v + (p & FLAG_C);
        uint8_t res = static_cast<uint8_t>(sum);
        p = static_cast<uint8_t>((p & ~(FLAG_C | FLAG_V)) | (sum > 0xFF ? FLAG_C : 0) |
                                 ((~(a ^ v) & (a ^ res) & 0x80) ? FLAG_V : 0));
        a = res;
        nz(a);
    }
    void cmp(uint8_t reg, uint8_t v) {
        p = static_cast<uint8_t>((p & ~FLAG_C) | (reg >= v ? FLAG_C : 0));
        nz(static_cast<uint8_t>(reg - v));
    }
    void bit_op(uint8_t v) {
        p = static_cast<uint8_t>((p & ~(FLAG_N | FLAG_V | FLAG_Z)) | (v & 0xC0) | ((a & v) == 0 ? FLAG_Z : 0));
    }
    uint8_t asl(uint8_t v) {
        p = static_cast<uint8_t>((p & ~FLAG_C) | ((v & 0x80) ? FLAG_C : 0));
        v = static_cast<uint8_t>(v << 1);
        nz(v);
        return v;
    }
    uint8_t lsr(uint8_t v) {
        p = static_cast<uint8_t>((p & ~FLAG_C) | (v & 1));
        v = static_cast<uint8_t>(v >> 1);
        nz(v);
        return v;
    }
    uint8_t rol(uint8_t v) {
        uint8_t c = p & FLAG_C;
        p = static_cast<uint8_t>((p & ~FLAG_C) | ((v & 0x80) ? FLAG_C : 0));
        v = static_cast<uint8_t>((v << 1) | c);
        nz(v);
        return v;
    }
    uint8_t ror(uint8_t v) {
        uint8_t c = static_cast<uint8_t>((p & FLAG_C) << 7);
        p = static_cast<uint8_t>((p & ~FLAG_C) | (v & 1));
        v = static_cast<uint8_t>((v >> 1) | c);
        nz(v);
        return v;
    }
    template <typename F>
    void rmw(uint16_t addr, F fn) {
        uint8_t v = rd(addr);
        if (!faulted) wr(addr, fn(v));
    }
    void push(uint8_t v) { wr(static_cast<uint16_t>(0x0100 | sp--), v); }
    uint8_t pop() { return rd(static_cast<uint16_t>(0x0100 | ++sp)); }
    void branch(bool cond) {
        int8_t off = static_cast<int8_t>(fetch8());
        if (cond) {
            uint16_t next = static_cast<uint16_t>(pc + off);
            extra_ += ((pc ^ next) & 0xFF00) ? 2 : 1;
            pc = next;
        }
    }
};

} // namespace boothush::board
