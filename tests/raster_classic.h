#pragma once
#include "board_raster_classic.h"
#include <cstdlib>

namespace boothush::board {

inline void test_raster_classic() {
    MemoryBank ram;
    ram.data.resize(512);
    ram.activity.capacity = ram.data.size();
    auto &m = ram.data;
    RasterIO io;
    io.bank = &ram;
    auto &a = io.a;
    const auto check = [](bool condition) { if (!condition) std::abort(); };
    const auto row = [&](unsigned slot, std::array<uint32_t, 8> expected, unsigned reads) {
        const uint64_t before = ram.read_count;
        check(raster_classic(slot, io));
        check(io.out == expected && ram.read_count == before + reads);
    };
    const auto reject = [&](unsigned slot) {
        const auto before = ram.read_count;
        const auto old = io.out;
        check(!raster_classic(slot, io));
        check(io.out == old && ram.read_count == before);
    };

    m[510] = 0x1b;
    m[511] = 0xe4;
    a = {510};
    row(1, {0, 1, 2, 3, 3, 2, 1, 0}, 2);
    uint32_t pins = 0;
    for (unsigned x = 0; x < 8; ++x) pins |= io.out[x] << (4*x);
    a = {511};
    reject(1);

    // ANTIC playfield selectors become input to GTIA with four distinct
    // register values. Odd color codes lose their low luminance bit.
    m[24] = 1;
    m[25] = 0x37;
    m[26] = 0x9b;
    m[27] = 0xcf;
    a = {24, pins};
    row(2, {0, 0x36, 0x9a, 0xce, 0xce, 0x9a, 0x36, 0}, 4);
    a[1] |= 0x40000000u;
    reject(2);

    a = {510, 2, 19};
    row(3, {19, 9, 10, 11, 11, 10, 9, 19}, 2);
    a[3] = 1;
    row(3, {0, 9, 10, 11, 11, 10, 9, 0}, 2);
    a[1] = 8;
    reject(3);

    m[511] = 0xd0;
    a = {504, 6, 13, 7};
    row(8, {6, 6, 13, 6, 13, 13, 13, 13}, 1);
    a[1] = 8;
    reject(8);

    m[16+3] = 0x21;
    m[24+3] = 0x43;
    m[0+3] = 0x65;
    m[8+3] = 0x07;
    a = {0, 2, 3};
    row(13, {33, 34, 35, 36, 37, 38, 39, 0}, 4);
    a[0] = 481;
    reject(13);

    m[128+12] = 0xe4;
    m[128+13] = 0xa7;
    a = {128, 3, 6};
    row(15, {14, 14, 13, 15, 15, 14, 13, 0}, 2);
    a = {128, 3, 1, 3};
    row(15, {0, 13, 14, 15, 15, 13, 14, 14}, 2);
    a[2] = 8;
    reject(15);

    m[120] = 0x09;
    m[127] = 0x50;
    a = {120, 0x38};
    row(16, {15, 0, 0, 15, 0, 0, 0, 0}, 1);
    a = {120, 0x0c, 15, 1, 4};
    row(16, {9, 9, 4, 4, 9, 9, 4, 4}, 1);
    a[2] = 16;
    reject(16);

    for (unsigned slot : {1u, 2u, 3u, 8u, 13u, 15u, 16u}) {
        a = {0xffffffffu};
        reject(slot);
        a = {};
        io.bank = nullptr;
        reject(slot);
        io.bank = &ram;
    }
    reject(9);
    check(ram.write_count == 0 && ram.activity.read_bytes == ram.read_count);
}

} // namespace boothush::board
