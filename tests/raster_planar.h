#pragma once
#include "board_raster_planar.h"
#include <cstdlib>

namespace boothush::board {

inline void test_raster_planar() {
    MemoryBank memory;
    memory.data.resize(0x4000);
    memory.activity.capacity = memory.data.size();
    auto &m = memory.data;
    RasterIO io;
    io.bank = &memory;
    auto &a = io.a;
    const auto check = [](bool ok) { if (!ok) std::abort(); };
    const auto expect = [&](unsigned slot, std::array<uint32_t, 8> pixels, unsigned reads) {
        const auto before = memory.read_count;
        check(raster_planar(slot, io));
        check(io.out == pixels && memory.read_count == before + reads);
    };
    const auto reject = [&](unsigned slot) {
        const auto before = memory.read_count;
        const auto pixels = io.out;
        check(!raster_planar(slot, io));
        check(memory.read_count == before && io.out == pixels);
    };

    // Graphics II color byte and backdrop replacement on either side.
    a = {0x100, 2, 0, 0, 12};
    m[0x102] = 0xa3;
    m[0x10a] = 0x70;
    expect(4, {7, 12, 7, 12, 12, 12, 7, 7}, 2);
    a[2] = 1;
    a[3] = 0x200;
    m[0x202] = 0x06;
    expect(4, {12, 6, 12, 6, 6, 6, 12, 12}, 2);
    a[3] = 0x3ff9;
    reject(4);

    // DMG BGP can also select shade zero for all four indices.
    a = {0x100, 3};
    m[0x106] = 0x55;
    m[0x107] = 0x33;
    expect(5, {0, 1, 2, 3, 0, 1, 2, 3}, 2);
    a[2] = 0x11b;
    expect(5, {3, 2, 1, 0, 3, 2, 1, 0}, 2);
    a[2] = 0x100;
    expect(5, {}, 2);
    a[2] = 0xff;
    reject(5);

    // CGB bank 1, both flips, background palette 3.
    a = {0x100, 2, 0x6b};
    m[0x210a] = 0x05;
    m[0x210b] = 0x06;
    expect(7, {13, 14, 15, 12, 12, 12, 12, 12}, 2);
    a[0] = 0x1ff1;
    reject(7);

    // NES plane separation, attribute quadrant and universal backdrop.
    a = {0x100, 6, 0xe4, 2};
    m[0x106] = 0xa4;
    m[0x10e] = 0x62;
    expect(14, {9, 10, 11, 0, 0, 9, 10, 0}, 2);
    a[3] = 4;
    reject(14);

    // Swapping only the socket changes how the same CRAM bytes are read.
    a = {0x300, 4, 0xe00};
    m[0x30c] = 0x80;
    m[0x30d] = 0x40;
    m[0x30e] = 0x20;
    m[0x30f] = 0x10;
    expect(21, {16, 16, 16, 16, 24, 20, 18, 17}, 4);
    expect(6, {16, 16, 16, 16, 24, 20, 18, 17}, 4);
    a[3] = 0x400;
    a[4] = 1;
    for (unsigned i = 0; i < 64; ++i) m[0x400 + i] = uint8_t(0xc0 + i);
    expect(21, {16, 16, 16, 16, 24, 20, 18, 17}, 12);
    expect(6, {0x1e0, 0x1e0, 0x1e0, 0x1e0, 0x1f0, 0x9e8, 0x5e4, 0x3e2}, 20);
    a[3] = 0x3fe0;
    reject(6);
    a[3] = 0x3fe1;
    reject(21);

    // Sphinx in planar and packed color modes. Packed uses high nibble first.
    a = {0x300, 3};
    expect(24, {1, 2, 4, 8, 0, 0, 0, 0}, 4);
    a = {0x300, 4, 0xc600, 1};
    expect(24, {48, 49, 48, 50, 48, 52, 48, 56}, 4);
    a[3] = 2;
    reject(24);

    for (const unsigned slot : {4u, 5u, 6u, 7u, 14u, 21u, 24u}) {
        a = {0xfffffffcu};
        reject(slot);
        a = {0, 8};
        reject(slot);
        a = {};
        a[6] = 1;
        reject(slot);
        a = {};
        io.bank = nullptr;
        reject(slot);
        io.bank = &memory;
    }
    reject(99);
    check(memory.activity.read_bytes == memory.read_count && !memory.any_written);
}

} // namespace boothush::board
