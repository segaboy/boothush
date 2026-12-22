#pragma once

#include "board_raster_blit.h"
#include <algorithm>
#include <cassert>
#include <cstdlib>

namespace boothush::board {
inline void test_raster_blit() {
    MemoryBank ram;
    ram.data.resize(512, 0x55);
    ram.capacity_bytes = ram.usable_bytes = ram.data.size();
    ram.activity.capacity = ram.usable_bytes;
    RasterIO io;
    io.bank = &ram;
    const auto check = [](bool ok) {
        assert(ok);
        if (!ok) std::abort(); // Also exercise the vectors under -DNDEBUG.
    };
    const auto rejects = [&](unsigned slot, std::array<uint32_t, 8> args) {
        io.a = args;
        const auto bytes = ram.data;
        const auto pixels = io.out;
        const auto reads = ram.read_count, writes = ram.write_count;
        check(!raster_blit(slot, io));
        check(io.out == pixels && ram.data == bytes);
        check(ram.read_count == reads && ram.write_count == writes);
    };
    constexpr uint32_t src = 256, dst = 384;

    // MADAM. Test P-mode removal, transparency, paired-row addressing
    // and blue MSB replication separately from the direct source path.
    ram.data[src] = 0x80;
    ram.data[src + 1] = 0;
    ram.data[src + 2] = 0x7c;
    ram.data[src + 3] = 0x10;
    io.a = {src, dst, 1, 2};
    check(raster_blit(0, io) && io.out[0] == 0x5555 && io.out[1] == 0x7c11);
    check(ram.data[dst + 4] == 0x55 && ram.data[dst + 6] == 0x7c && ram.data[dst + 7] == 0x11);
    io.a = {src, dst, 2};
    check(raster_blit(0, io) && io.out[0] == 0 && io.out[1] == 0x7c10);
    check(ram.data[dst] == 0 && ram.data[dst + 7] == 0x11);
    rejects(0, {src, 484}); // Enough space for row zero only.
    rejects(0, {src, dst, 4});

    // TOM. Four distinct quartets in one pixel exercise every minterm.
    for (uint32_t lfu = 0; lfu <= 15; ++lfu) {
        ram.data[src] = 0x00;
        ram.data[src + 1] = 0xff;
        ram.data[dst] = ram.data[dst + 1] = 0x0f;
        io.a = {src, dst, lfu};
        const uint32_t expected = ((lfu & 1) ? 0xf000u : 0u) | ((lfu & 2) ? 0x0f00u : 0u) |
                                  ((lfu & 4) ? 0x00f0u : 0u) | ((lfu & 8) ? 0x000fu : 0u);
        check(raster_blit(9, io) && io.out[0] == expected);
        check(ram.data[dst] == (expected >> 8) && ram.data[dst + 1] == (expected & 255));
    }
    rejects(9, {src, dst, 16});
    rejects(9, {src, UINT32_MAX - 7, 12});

    // Suzy. Preserve both outside nibbles when destination X is odd.
    ram.data[src] = 0x01;
    ram.data[src + 1] = 0x23;
    ram.data[src + 2] = 0x45;
    ram.data[src + 3] = 0x67;
    std::fill_n(ram.data.begin() + dst, 5, 0xab);
    io.a = {src, dst, 8};
    check(raster_blit(10, io) && io.out[0] == 11 && io.out[7] == 7);
    check(ram.data[dst] == 0xab && ram.data[dst + 1] == 0x12 && ram.data[dst + 4] == 0x7b);
    ram.data[16] = 0xfc;
    io.a = {src, dst, 3, 16};
    check(raster_blit(10, io) && io.out[7] == 15 && io.out[6] == 12 && ram.data[dst + 3] == 0xcf);
    io.a = {src, dst, 4};
    check(raster_blit(10, io) && io.out[6] == (12 ^ 6) && io.out[7] == (15 ^ 7));
    rejects(10, {src, 508, 8});
    rejects(10, {src, dst, 0, 505});

    // RDP and VI share the same bytes. A half-step scan repeats each
    // color twice. A phase of one source pixel swaps the starting color.
    io.a = {src, 0xf80107c1u};
    check(raster_blit(11, io) && io.out[0] == 0xf801 && io.out[7] == 0x07c1);
    check(ram.data[src] == 0xf8 && ram.data[src + 15] == 0xc1);
    const auto write_count = ram.write_count;
    const auto read_count = ram.read_count;
    io.a = {src, 0, 512, 1024};
    check(raster_blit(12, io));
    for (unsigned i = 0; i < 8; ++i)
        check(io.out[i] == ((i & 2) ? 0xff0000u : 0x00ff00u));
    check(ram.write_count == write_count && ram.read_count == read_count + 16);
    io.a = {480, 0x123456abu, 1};
    check(raster_blit(11, io) && io.out[7] == 0x123456ab && ram.data[511] == 0xab);
    io.a = {480, 1};
    check(raster_blit(12, io) && io.out[7] == 0x123456);
    rejects(11, {488, 0, 1});
    rejects(11, {src, 0, 2});
    rejects(12, {480, 1, 1025, 1024});
    rejects(12, {src, 1, 4096});
    rejects(12, {UINT32_MAX - 7});

    // Mega-CD stamp. Traverse columns, reverse, wrap across cells,
    // sample the last nibble, then halve the step to duplicate pixels.
    std::fill_n(ram.data.begin() + src, 128, 0x55);
    ram.data[src] = 0x01;
    ram.data[src + 1] = 0x23;
    ram.data[src + 2] = 0x45;
    ram.data[src + 3] = 0x67;
    ram.data[src + 32] = 0xab;
    ram.data[src + 64] = 0xcd;
    ram.data[src + 127] = 0xef;
    io.a = {src, dst, 8 * 8, 0, 0xf800, 0};
    check(raster_blit(20, io) && io.out[0] == 12 && io.out[1] == 7 && io.out[7] == 1);
    check(ram.data[dst] == 0xc7 && ram.data[dst + 3] == 0x21);
    io.a = {src, dst, 0, 8 * 8, 0x400};
    check(raster_blit(20, io) && ram.data[dst] == 0xaa && ram.data[dst + 1] == 0xbb);
    io.a = {src, dst, 15 * 8, 15 * 8, 0x800, 0x800};
    check(raster_blit(20, io) && io.out[0] == 15 && io.out[1] == 0 && io.out[2] == 5);
    rejects(20, {src + 1, dst});
    rejects(20, {src, dst, 65536});
    rejects(20, {src, 510});
    rejects(19, {src});
    check(ram.activity.written > 0 && ram.activity.read_bytes > 0);
    ram.read_only = true;
    rejects(11, {src, 0});
    io.bank = nullptr;
    rejects(12, {src});
}
} // namespace boothush::board
