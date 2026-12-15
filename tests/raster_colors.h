#pragma once
#include "board_raster_colors.h"
#include <cstdlib>

namespace boothush::board {
inline void test_raster_colors() {
    MemoryBank source, dest;
    source.data.resize(512);
    source.activity.capacity = source.data.size();
    dest.data.resize(128, 0xa5);
    dest.activity.capacity = dest.data.size();
    RasterIO io;
    io.bank = &source;
    io.second = &dest;
    auto &s = source.data;
    auto &a = io.a;
    const auto check = [](bool ok) { if (!ok) std::abort(); };
    const auto word = [&](unsigned offset, unsigned value) {
        s[offset] = uint8_t(value);
        s[offset + 1] = uint8_t(value >> 8);
    };
    const auto pack = [&]() {
        uint32_t packed = 0;
        for (unsigned i = 0; i < 8; ++i) packed |= (io.out[i] & 15) << (4 * i);
        return packed;
    };
    const auto expect = [&](unsigned slot, std::array<uint32_t, 8> expected, unsigned reads) {
        const auto before = source.read_count;
        check(raster_colors(slot, io));
        check(io.out == expected && source.read_count == before + reads);
    };
    const auto reject = [&](unsigned slot, unsigned reads = 0) {
        const auto before = source.read_count;
        const auto old = io.out;
        const auto writes = dest.write_count;
        const auto image = dest.data;
        check(!raster_colors(slot, io));
        check(io.out == old && source.read_count == before + reads);
        check(dest.data == image && dest.write_count == writes);
    };

    // VDC direct row, and a BAT entry selecting a nonzero subpalette.
    word(0x100, 0x3355);
    word(0x110, 0x000f);
    a = {0x100};
    expect(18, {0, 1, 2, 3, 4, 5, 6, 7}, 4);
    word(0, 0x2008);
    a = {0, 8};
    expect(18, {0, 33, 34, 35, 36, 37, 38, 39}, 6);
    word(0x140, 0xfe13);
    for (unsigned i = 0; i < 8; ++i) word(0x180 + 2 * i, 0x49 * i);
    a = {pack(), 0x140, 2};
    expect(17, {0x13, 0x49, 0x92, 0xdb, 0x124, 0x16d, 0x1b6, 0x1ff}, 16);
    word(0, 0x0fff);
    a = {0, 8};
    reject(18, 2); // valid BAT entry address, invalid pattern
    a = {0xffffffe0u};
    reject(18);
    a = {0x101};
    reject(18);
    a = {0, 0xfffffffeu, 1};
    reject(17);
    a = {0, 0x140, 16};
    reject(17);

    // Flip, depth and mixed-channel half addition across a PPU1 -> PPU2 pair.
    a = {0x100, 8};
    expect(22, {7, 6, 5, 4, 3, 2, 1, 0}, 4);
    for (unsigned i = 0; i < 8; ++i) word(0x140 + 2 * i, 0x1084 * i);
    a = {pack(), 0x140, 0, 0x1f, 3};
    expect(23, {0x39dd, 0x319b, 0x2959, 0x2117, 0x18d5, 0x1093, 0x851, 0xf}, 16);
    word(0x10e, 0x8140);
    a = {0x100, 16, 2};
    expect(22, {2, 1, 0, 0, 0, 0, 0, 2}, 2);
    word(0x120, 0x4040);
    word(0x130, 0x8080);
    a = {0x100, 0, 8};
    expect(22, {192, 49, 2, 3, 4, 5, 6, 7}, 8);
    word(0x140, 0x801f);
    word(0x142, 0x03e0);
    a = {0x10101010, 0x140, 0, 0x0210, 1};
    expect(23, {0x21f, 0x3f0, 0x21f, 0x3f0, 0x21f, 0x3f0, 0x21f, 0x3f0}, 16);
    a[4] = 5;
    expect(23, {15, 480, 15, 480, 15, 480, 15, 480}, 16);
    a[4] = 7;
    expect(23, {7, 224, 7, 224, 7, 224, 7, 224}, 16);
    a[4] = 4;
    reject(23);
    a = {0, 0x1e0, 1};
    reject(23);
    a = {0x100, 0, 3};
    reject(22);
    a = {0x200, 0};
    reject(22);

    // A contiguous DMA ending at the bank boundary, then B-bus stride +4.
    for (unsigned i = 0; i < 32; ++i) s[480 + i] = uint8_t(0x80 + i);
    const std::array<uint32_t, 8> burst = {0x80818283, 0x84858687, 0x88898a8b, 0x8c8d8e8f,
                                          0x90919293, 0x94959697, 0x98999a9b, 0x9c9d9e9f};
    a = {480, 96, 0};
    expect(19, burst, 32);
    check(dest.activity.written == 32 && dest.write_count == 16 && dest.max_offset_written == 128);
    for (unsigned i = 0; i < 32; ++i) check(dest.data[96 + i] == s[480 + i]);
    a = {480, 0, 2};
    expect(19, burst, 32);
    for (unsigned i = 0; i < 16; ++i) {
        check(dest.data[4 * i] == s[480 + 2 * i] && dest.data[4 * i + 1] == s[481 + 2 * i]);
        check(dest.data[4 * i + 2] == 0xa5 && dest.data[4 * i + 3] == 0xa5);
    }
    a = {480, 0xfffffffeu, 1};
    reject(19);
    a = {480, 68, 2};
    reject(19);
    a = {484, 0};
    reject(19);
    a = {13, 0};
    reject(19);
    a = {0, 3};
    reject(19);
    a = {0, 0, 8};
    reject(19);
    a = {};
    dest.read_only = true;
    reject(19);
    io.second = &source;
    reject(19);
    io.second = nullptr;
    reject(19);
    io.bank = nullptr;
    reject(18);
    reject(21);
}
} // namespace boothush::board
