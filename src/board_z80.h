#pragma once

#include <bit>
#include <cstdint>
#include <functional>

namespace boothush::board {

// Clean standalone Zilog Z80A CPU core (reusable across Genesis Z80, SMS, ColecoVision, Neo Geo, Game Gear, NGPC).
class CpuZ80 {
public:
    using MemReadFn = std::function<uint8_t(uint16_t)>;
    using MemWriteFn = std::function<void(uint16_t, uint8_t)>;
    using IoReadFn = std::function<uint8_t(uint16_t)>;
    using IoWriteFn = std::function<void(uint16_t, uint8_t)>;

    static constexpr uint8_t FLAG_C = 0x01;
    static constexpr uint8_t FLAG_N = 0x02;
    static constexpr uint8_t FLAG_PV = 0x04;
    static constexpr uint8_t FLAG_H = 0x10;
    static constexpr uint8_t FLAG_Z = 0x40;
    static constexpr uint8_t FLAG_S = 0x80;

    uint8_t a = 0, f = 0, b = 0, c = 0, d = 0, e = 0, h = 0, l = 0;
    uint16_t sp = 0x1FF0, pc = 0x0000, instruction_pc = 0x0000;
    bool halted = false;
    bool iff1 = false;
    uint64_t instructions = 0;
    uint64_t cycles = 0;
    bool faulted = false;
    const char *fault_reason = nullptr;
    uint8_t fault_opcode = 0;

    MemReadFn mem_read;
    MemWriteFn mem_write;
    IoReadFn io_read;
    IoWriteFn io_write;

    void reset(uint16_t start_pc = 0x0000, uint16_t init_sp = 0x1FF0) {
        a = f = b = c = d = e = h = l = 0;
        pc = instruction_pc = start_pc;
        sp = init_sp;
        halted = false;
        iff1 = false;
        instructions = cycles = 0;
        faulted = false;
        fault_reason = nullptr;
        fault_opcode = 0;
    }

    uint16_t bc() const { return static_cast<uint16_t>((b << 8) | c); }
    uint16_t de() const { return static_cast<uint16_t>((d << 8) | e); }
    uint16_t hl() const { return static_cast<uint16_t>((h << 8) | l); }
    void set_bc(uint16_t v) { b = static_cast<uint8_t>(v >> 8); c = static_cast<uint8_t>(v); }
    void set_de(uint16_t v) { d = static_cast<uint8_t>(v >> 8); e = static_cast<uint8_t>(v); }
    void set_hl(uint16_t v) { h = static_cast<uint8_t>(v >> 8); l = static_cast<uint8_t>(v); }

    unsigned step() {
        if (faulted) return 0;
        if (halted) {
            cycles += 4;
            return 4;
        }
        instruction_pc = pc;
        uint8_t op = fetch8();
        fault_opcode = op;
        if (faulted) return 0;

        unsigned cyc = 4;
        auto get_r = [&](unsigned idx) -> uint8_t {
            switch (idx & 7) {
            case 0: return b;
            case 1: return c;
            case 2: return d;
            case 3: return e;
            case 4: return h;
            case 5: return l;
            case 6: cyc += 3; return mem_read(hl());
            default: return a;
            }
        };
        auto set_r = [&](unsigned idx, uint8_t v) {
            switch (idx & 7) {
            case 0: b = v; break;
            case 1: c = v; break;
            case 2: d = v; break;
            case 3: e = v; break;
            case 4: h = v; break;
            case 5: l = v; break;
            case 6: cyc += 3; mem_write(hl(), v); break;
            default: a = v; break;
            }
        };
        auto sz = [&](uint8_t v, uint8_t extra = 0) {
            f = static_cast<uint8_t>((v & 0x80 ? FLAG_S : 0) | (v == 0 ? FLAG_Z : 0) | extra);
        };
        auto logical = [&](uint8_t extra = 0) {
            sz(a, extra | (std::popcount(a) % 2 == 0 ? FLAG_PV : 0));
        };
        auto add8 = [&](uint8_t v, unsigned carry = 0) {
            unsigned sum = a + v + carry;
            uint8_t res = static_cast<uint8_t>(sum);
            sz(res, (sum > 0xFF ? FLAG_C : 0) |
                    ((a ^ v ^ res) & 0x10 ? FLAG_H : 0) |
                    (~(a ^ v) & (a ^ res) & 0x80 ? FLAG_PV : 0));
            a = res;
        };
        auto sub8 = [&](uint8_t v, bool store, unsigned borrow = 0) {
            uint8_t res = static_cast<uint8_t>(a - v - borrow);
            sz(res, FLAG_N | (a < v + borrow ? FLAG_C : 0) |
                    ((a ^ v ^ res) & 0x10 ? FLAG_H : 0) |
                    ((a ^ v) & (a ^ res) & 0x80 ? FLAG_PV : 0));
            if (store) a = res;
        };

        if (op >= 0x40 && op <= 0x7F) {
            if (op == 0x76) {
                halted = true;
            } else {
                set_r((op >> 3) & 7, get_r(op & 7));
            }
        } else if (op >= 0x80 && op <= 0xBF) {
            uint8_t v = get_r(op & 7);
            switch ((op >> 3) & 7) {
            case 0: add8(v); break;
            case 1: add8(v, f & FLAG_C); break;
            case 2: sub8(v, true); break;
            case 3: sub8(v, true, f & FLAG_C); break;
            case 4: a &= v; logical(FLAG_H); break;
            case 5: a ^= v; logical(); break;
            case 6: a |= v; logical(); break;
            case 7: sub8(v, false); break;
            }
        } else {
            switch (op) {
            case 0x00: break; // NOP
            case 0x01: set_bc(fetch16()); cyc = 10; break;
            case 0x11: set_de(fetch16()); cyc = 10; break;
            case 0x21: set_hl(fetch16()); cyc = 10; break;
            case 0x31: sp = fetch16(); cyc = 10; break;
            case 0x02: mem_write(bc(), a); cyc = 7; break;
            case 0x12: mem_write(de(), a); cyc = 7; break;
            case 0x0A: a = mem_read(bc()); cyc = 7; break;
            case 0x1A: a = mem_read(de()); cyc = 7; break;
            case 0x32: mem_write(fetch16(), a); cyc = 13; break;
            case 0x3A: a = mem_read(fetch16()); cyc = 13; break;
            case 0x03: set_bc(static_cast<uint16_t>(bc() + 1)); cyc = 6; break;
            case 0x13: set_de(static_cast<uint16_t>(de() + 1)); cyc = 6; break;
            case 0x23: set_hl(static_cast<uint16_t>(hl() + 1)); cyc = 6; break;
            case 0x0B: set_bc(static_cast<uint16_t>(bc() - 1)); cyc = 6; break;
            case 0x1B: set_de(static_cast<uint16_t>(de() - 1)); cyc = 6; break;
            case 0x2B: set_hl(static_cast<uint16_t>(hl() - 1)); cyc = 6; break;
            case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C: case 0x34: case 0x3C: {
                unsigned idx = (op >> 3) & 7;
                uint8_t v = static_cast<uint8_t>(get_r(idx) + 1);
                set_r(idx, v);
                if (idx == 6) ++cyc;  // INC (HL) takes 11 T-states.
                sz(v, (f & FLAG_C) | ((v & 15) == 0 ? FLAG_H : 0) | (v == 0x80 ? FLAG_PV : 0));
                break;
            }
            case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D: case 0x35: case 0x3D: {
                unsigned idx = (op >> 3) & 7;
                uint8_t v = static_cast<uint8_t>(get_r(idx) - 1);
                set_r(idx, v);
                if (idx == 6) ++cyc;
                sz(v, (f & FLAG_C) | FLAG_N | ((v & 15) == 15 ? FLAG_H : 0) | (v == 0x7F ? FLAG_PV : 0));
                break;
            }
            case 0x06: case 0x0E: case 0x16: case 0x1E: case 0x26: case 0x2E: case 0x36: case 0x3E:
                set_r((op >> 3) & 7, fetch8()); cyc += 3; break;
            case 0x10: { // DJNZ
                int8_t rel = static_cast<int8_t>(fetch8());
                if (--b != 0) { pc = static_cast<uint16_t>(pc + rel); cyc = 13; } else cyc = 8;
                break;
            }
            case 0x18: { int8_t rel = static_cast<int8_t>(fetch8()); pc = static_cast<uint16_t>(pc + rel); cyc = 12; break; }
            case 0x20: { int8_t rel = static_cast<int8_t>(fetch8()); if (!(f & FLAG_Z)) { pc = static_cast<uint16_t>(pc + rel); cyc = 12; } else cyc = 7; break; }
            case 0x28: { int8_t rel = static_cast<int8_t>(fetch8()); if (f & FLAG_Z) { pc = static_cast<uint16_t>(pc + rel); cyc = 12; } else cyc = 7; break; }
            case 0x30: { int8_t rel = static_cast<int8_t>(fetch8()); if (!(f & FLAG_C)) { pc = static_cast<uint16_t>(pc + rel); cyc = 12; } else cyc = 7; break; }
            case 0x38: { int8_t rel = static_cast<int8_t>(fetch8()); if (f & FLAG_C) { pc = static_cast<uint16_t>(pc + rel); cyc = 12; } else cyc = 7; break; }
            case 0xC3: pc = fetch16(); cyc = 10; break;
            case 0xC2: { uint16_t dst = fetch16(); if (!(f & FLAG_Z)) pc = dst; cyc = 10; break; }
            case 0xCA: { uint16_t dst = fetch16(); if (f & FLAG_Z) pc = dst; cyc = 10; break; }
            case 0xCD: { uint16_t dst = fetch16(); push16(pc); pc = dst; cyc = 17; break; }
            case 0xC9: pc = pop16(); cyc = 10; break;
            case 0xC5: push16(bc()); cyc = 11; break;
            case 0xD5: push16(de()); cyc = 11; break;
            case 0xE5: push16(hl()); cyc = 11; break;
            case 0xF5: push16(static_cast<uint16_t>((a << 8) | f)); cyc = 11; break;
            case 0xC1: set_bc(pop16()); cyc = 10; break;
            case 0xD1: set_de(pop16()); cyc = 10; break;
            case 0xE1: set_hl(pop16()); cyc = 10; break;
            case 0xF1: { uint16_t v = pop16(); a = static_cast<uint8_t>(v >> 8); f = static_cast<uint8_t>(v); cyc = 10; break; }
            case 0xC6: add8(fetch8()); cyc = 7; break;
            case 0xCE: add8(fetch8(), f & FLAG_C); cyc = 7; break;
            case 0xD6: sub8(fetch8(), true); cyc = 7; break;
            case 0xDE: sub8(fetch8(), true, f & FLAG_C); cyc = 7; break;
            case 0xE6: a &= fetch8(); logical(FLAG_H); cyc = 7; break;
            case 0xEE: a ^= fetch8(); logical(); cyc = 7; break;
            case 0xF6: a |= fetch8(); logical(); cyc = 7; break;
            case 0xFE: sub8(fetch8(), false); cyc = 7; break;
            case 0xD3: { uint8_t port = fetch8(); if (io_write) io_write(port, a); cyc = 11; break; }
            case 0xDB: { uint8_t port = fetch8(); a = io_read ? io_read(port) : 0xFF; cyc = 11; break; }
            case 0xEB: { uint16_t t = de(); set_de(hl()); set_hl(t); cyc = 4; break; }
            case 0xF3: iff1 = false; break; // DI
            case 0xFB: iff1 = true; break;  // EI
            default:
                faulted = true;
                fault_reason = "unsupported_z80_opcode";
                pc = instruction_pc;
                return 0;
            }
        }
        if (faulted) return 0;
        ++instructions;
        cycles += cyc;
        return cyc;
    }

private:
    uint8_t fetch8() { return mem_read(pc++); }
    uint16_t fetch16() {
        uint8_t lo = fetch8();
        uint8_t hi = fetch8();
        return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }
    void push16(uint16_t v) {
        mem_write(--sp, static_cast<uint8_t>(v >> 8));
        mem_write(--sp, static_cast<uint8_t>(v));
    }
    uint16_t pop16() {
        uint8_t lo = mem_read(sp++);
        uint8_t hi = mem_read(sp++);
        return static_cast<uint16_t>((static_cast<uint16_t>(hi) << 8) | lo);
    }
};

} // namespace boothush::board
