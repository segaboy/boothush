#include "board_vdp1.h"

#include <algorithm>
#include <cstdio>

using namespace boothush::board;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "VDP1 check failed at %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    MemoryBank bank;
    bank.activity.capacity = bank.capacity_bytes = bank.usable_bytes = Vdp1::bank_bytes;
    bank.data.resize(Vdp1::bank_bytes);
    Vdp1 v;
    std::vector<uint8_t> rgb(640 * 480 * 3, 80);
    const auto background = rgb;
    auto pixel = [&](unsigned x, unsigned y, unsigned r, unsigned g, unsigned b) {
        unsigned i = (y * 640 + x) * 3;
        return rgb.at(i) == r && rgb.at(i + 1) == g && rgb.at(i + 2) == b;
    };
    auto word = [&](unsigned offset, unsigned value) {
        bank.data.at(offset) = uint8_t(value);
        bank.data.at(offset + 1) = uint8_t(value >> 8);
    };
    auto cmd = [&](unsigned index, unsigned field, unsigned value) {
        word(index * 32 + 2 * field, value);
    };
    auto sprite = [&](unsigned index, unsigned address, unsigned mode, int x, int y) {
        cmd(index, 0, 0);
        cmd(index, 2, mode);
        cmd(index, 4, address >> 3);
        cmd(index, 5, 0x101);
        cmd(index, 6, x);
        cmd(index, 7, y);
    };
    auto write = [&](unsigned reg, unsigned value) { return v.write(reg, value, bank); };
    auto plot = [&] { return write(4, 1); };
    auto render = [&] {
        rgb = background;
        return plot() && v.publish(rgb);
    };
    uint32_t data = 0;
    CHECK(v.publish(rgb) && !v.frames && !v.swaps && rgb == background);
    CHECK(v.read(0x10, data) && data == 0);
    CHECK(v.read(0x20, data) && data == 64 && v.read(0x22, data) && data == 224);
    CHECK(v.read(0x24, data) && !data);
    CHECK(!write(0x20, 129) && !write(0x22, 225) && !write(0x24, 2));
    CHECK(!write(0x21, 1) && !write(0x10, 1) && !write(0, 1) && !write(2, 1));
    CHECK(!write(4, 2) && !write(4, 0x10001) && !v.read(4, data) && !v.read(0x11, data));
    CHECK(!v.register_writes && !v.starts && write(0, 0) && write(2, 0) && write(4, 0));
    CHECK(v.register_writes == 3 && !v.starts);

    // Transparent, opaque black, primaries, white, end code off.
    sprite(0, 512, 0xa8, 504, 255);
    cmd(1, 0, 0x8000);
    word(512, 0);
    word(514, 0x8000);
    word(516, 0x801f);
    word(518, 0x83e0);
    word(520, 0xfc00);
    word(522, 0xffff);
    word(526, 0xffff);
    CHECK(write(0x20, 128) && plot() && !v.error && rgb == background);
    CHECK(v.starts == 1 && v.commands == 2 && v.sprites == 1 && v.pixels_written == 6);
    CHECK(v.command_reads == 32 && v.texture_reads == 8 && !v.shading_reads);
    CHECK(bank.read_count == 40 && bank.any_read && bank.activity.read_bytes == 80);
    CHECK(bank.activity.read_end == 528 && !bank.any_written);
    CHECK(v.read(0x10, data) && data == 2 && v.read(0x14, data) && data == 4);
    CHECK(v.read(0x12, data) && !data);
    // A bad destination cannot latch or drop the finished page. VRAM is
    // consumed at plot time, never sampled directly from the scanout.
    word(516, 0x83e0);
    rgb.pop_back();
    CHECK(!v.publish(rgb) && !v.swaps && !v.frames);
    rgb = background;
    CHECK(v.publish(rgb) && v.swaps == 1 && v.frames == 1 && v.visible_pixels == 6);
    CHECK(v.read(0x10, data) && data == 1 && v.read(0x12, data) && data == 4);
    CHECK(pixel(632, 479, 80, 80, 80) && pixel(633, 479, 0, 0, 0));
    CHECK(pixel(634, 479, 255, 0, 0) && pixel(635, 479, 0, 255, 0));
    CHECK(pixel(636, 479, 0, 0, 255) && pixel(639, 479, 255, 255, 255));
    rgb = background;
    CHECK(v.publish(rgb) && v.swaps == 1 && v.frames == 2 && bank.read_count == 40);
    CHECK(pixel(634, 479, 255, 0, 0));
    cmd(0, 0, 0x8000);
    CHECK(render() && rgb == background && v.swaps == 2);
    CHECK(render() && rgb == background && v.swaps == 3);

    // A second end code stops the row, even for flipped source reads.
    CHECK(write(0x20, 0) && write(0x22, 0));
    sprite(0, 512, 0x28, 0, 0);
    word(512, 0xffff);
    word(514, 0x7fff);
    word(518, 0x7fff);
    auto reads = v.texture_reads;
    CHECK(render() && v.texture_reads == reads + 4);
    CHECK(pixel(0, 0, 255, 255, 255) && pixel(1, 0, 80, 80, 80));
    CHECK(pixel(2, 0, 0, 255, 0) && pixel(4, 0, 80, 80, 80));
    cmd(0, 0, 16);
    CHECK(render() && pixel(3, 0, 0, 0, 255) && pixel(7, 0, 80, 80, 80));

    // Clip in page space, translate by local coordinates, scale 8x2 to
    // 16x4, flip vertically, and make the user clip invertible.
    cmd(0, 0, 9); cmd(0, 10, 14); cmd(0, 11, 3);
    cmd(1, 0, 8); cmd(1, 6, 2); cmd(1, 7, 1); cmd(1, 10, 15); cmd(1, 11, 2);
    cmd(2, 0, 10); cmd(2, 6, 1); cmd(2, 7, 0);
    sprite(3, 512, 0x4a8, -1, 0);
    cmd(3, 0, 0x21); cmd(3, 5, 0x102); cmd(3, 10, 14); cmd(3, 11, 3);
    cmd(4, 0, 0x8000);
    for (unsigned i = 0; i < 8; ++i) {
        word(512 + 2 * i, 0x801f);
        word(528 + 2 * i, 0xfc00);
    }
    CHECK(render() && pixel(1, 1, 80, 80, 80) && pixel(2, 1, 0, 0, 255));
    CHECK(pixel(14, 2, 255, 0, 0) && pixel(15, 2, 80, 80, 80));
    cmd(3, 2, 0x6a8);
    CHECK(render() && pixel(1, 1, 0, 0, 255) && pixel(2, 1, 80, 80, 80));
    CHECK(pixel(14, 3, 255, 0, 0) && pixel(15, 3, 80, 80, 80));

    // Test unshaded, flat-shaded and four-corner interpolation endpoints.
    sprite(0, 512, 0xac, 0, 0);
    cmd(0, 14, 65535);
    cmd(0, 5, 0x102);
    cmd(1, 0, 0x8000);
    for (unsigned i = 0; i < 4; ++i) word(524280 + 2 * i, 0x4210);
    CHECK(render() && pixel(0, 0, 255, 0, 0) && pixel(7, 1, 0, 0, 255));
    CHECK(v.shading_reads == 4 && bank.activity.read_end == 524288);
    for (unsigned i = 0; i < 4; ++i) word(524280 + 2 * i, 0x43e0);
    CHECK(render() && pixel(0, 0, 123, 123, 0) && pixel(7, 1, 0, 123, 255));
    word(524282, 0x4210);
    word(524286, 0x4210);
    CHECK(render() && pixel(0, 0, 123, 123, 0) && pixel(7, 0, 255, 0, 0));
    CHECK(pixel(0, 1, 0, 0, 255) && pixel(7, 1, 0, 123, 255));
    CHECK(pixel(3, 0, 173, 66, 0));

    // The normal VDP path only darkens an existing RGB555 destination.
    sprite(0, 512, 0xa9, 0, 0);
    CHECK(render() && rgb == background);
    cmd(0, 2, 0xab);
    CHECK(render() && pixel(0, 0, 255, 0, 0));
    cmd(0, 2, 0xaa);
    CHECK(render() && pixel(0, 0, 123, 0, 0));
    cmd(0, 2, 0xa8);
    sprite(1, 528, 0xab, 1, 0);
    cmd(2, 0, 0x8000);
    CHECK(render() && pixel(1, 0, 123, 0, 123) && pixel(8, 0, 0, 0, 255));
    cmd(1, 2, 0xa9);
    CHECK(render() && pixel(1, 0, 123, 0, 0) && pixel(8, 0, 80, 80, 80));
    // The external tap also permits attenuating the earlier RGB24 layer.
    CHECK(write(0x24, 1) && render() && pixel(8, 0, 40, 40, 40));
    cmd(1, 2, 0xab);
    CHECK(render() && pixel(8, 0, 40, 40, 163));
    sprite(2, 512, 0xa9, 8, 0);
    cmd(3, 0, 0x8000);
    CHECK(render() && pixel(8, 0, 20, 20, 77));
    cmd(2, 2, 0xa8);
    CHECK(render() && pixel(8, 0, 255, 0, 0));

    // Skip-call, return, assign. Invalid lists never publish partial pages.
    cmd(0, 0, 0x600f); cmd(0, 1, 12);
    cmd(1, 0, 0x5000); cmd(1, 1, 16);
    sprite(3, 512, 0xa8, 0, 0); cmd(3, 0, 0x3000);
    cmd(4, 0, 0x8000);
    CHECK(render() && pixel(0, 0, 255, 0, 0) && v.lopr == 16);
    cmd(1, 1, 17);
    auto swaps = v.swaps;
    CHECK(!plot() && v.error && !(v.edsr & 2));
    CHECK(v.publish(rgb) && swaps == v.swaps);
    cmd(0, 0, 0x7000);
    CHECK(!plot());
    cmd(0, 0, 0x6000); cmd(0, 1, 0);
    CHECK(!plot());
    cmd(0, 0, 0x5000);
    auto count = v.commands;
    CHECK(!plot() && v.commands == count + Vdp1::max_commands);
    sprite(0, 512, 0xa8, 0, 0);
    cmd(0, 0, 0x1000); cmd(0, 5, 0x3fff);
    count = v.commands;
    CHECK(!plot() && v.commands - count < Vdp1::max_commands);
    cmd(0, 0, 0); cmd(0, 5, 0x101); cmd(0, 4, 0xffff);
    CHECK(!plot());
    cmd(0, 4, 64); cmd(0, 5, 0);
    CHECK(!plot());
    cmd(0, 5, 0x101); cmd(0, 2, 0);
    CHECK(!plot());
    cmd(0, 0, 2);
    CHECK(!plot());
    bank.data.pop_back();
    CHECK(!plot());
    CHECK(bank.read_count == v.command_reads + v.texture_reads + v.shading_reads);
    CHECK(bank.activity.read_bytes == 2 * bank.read_count && !bank.write_count);
    std::puts("VDP1 sprite command, scanout and fault checks passed");
    return 0;
}
