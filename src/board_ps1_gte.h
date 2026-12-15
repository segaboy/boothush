#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace boothush::board {

// R3000A-local COP2 subset. No address window or independent dispatch.
// See docs/idea0002-ps1-gte.md for represented registers and timing.
struct Ps1Gte {
    uint32_t rgbc = 0, flag = 0;
    std::array<int16_t, 4> ir{};
    std::array<int32_t, 3> mac{};
    std::array<uint32_t, 3> rgb{};
    uint64_t commands = 0, cycles = 0, reads = 0, writes = 0;
    static constexpr unsigned gpf_cycles = 5;

    bool write(unsigned reg, uint32_t value) {
        if (reg == 6) rgbc = value;
        else if (reg >= 8 && reg <= 11) ir[reg-8] = int16_t(value);
        else if (reg >= 20 && reg <= 22) rgb[reg-20] = value;
        else if (reg >= 25 && reg <= 27) mac[reg-25] = int32_t(value);
        else return false;
        ++writes;
        return true;
    }

    bool read(unsigned reg, uint32_t &value, bool control) {
        if (control) {
            if (reg != 31) return false;
            value = flag;
        } else if (reg == 6) value = rgbc;
        else if (reg >= 8 && reg <= 11) value = uint32_t(int32_t(ir[reg-8]));
        else if (reg >= 20 && reg <= 22) value = rgb[reg-20];
        else if (reg >= 25 && reg <= 27) value = uint32_t(mac[reg-25]);
        else return false;
        ++reads;
        return true;
    }

    // GPF uses signed 16 x 16 products, so no 44-bit MAC overflow is
    // possible. Each FIFO channel is derived from the unclamped MAC.
    bool command(uint32_t op) {
        if ((op & 63u) != 0x3du) return false;
        const unsigned shift = (op & (1u << 19)) ? 12 : 0;
        const int low = (op & (1u << 10)) ? 0 : -32768;
        flag = 0;
        uint32_t color = rgbc & 0xff000000u;
        for (unsigned i = 0; i < 3; ++i) {
            mac[i] = (int32_t(ir[0]) * ir[1+i]) >> shift;
            const int level = mac[i] >> 4;
            if (level < 0 || level > 255) flag |= 1u << (21-i);
            if (mac[i] < low || mac[i] > 32767) flag |= 1u << (24-i);
            ir[1+i] = int16_t(std::clamp(mac[i], low, 32767));
            color |= uint32_t(std::clamp(level, 0, 255)) << (8*i);
        }
        if (flag & 0x7f87e000u) flag |= 0x80000000u;
        rgb[0] = rgb[1];
        rgb[1] = rgb[2];
        rgb[2] = color;
        ++commands;
        cycles += gpf_cycles;
        return true;
    }
};

} // namespace boothush::board
