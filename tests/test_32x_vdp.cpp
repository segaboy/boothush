#include "board_32x_vdp.h"

#include <algorithm>
#include <array>
#include <cstdio>

using namespace boothush::board;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "VDP check failed at %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main() {
    Vdp32x v;
    uint32_t value = 0;
    CHECK(v.read(0, value) && value == 0x8000);
    CHECK(v.read(10, value) && value == 0x2000);
    for (unsigned reg = 0; reg < 0x24; ++reg) {
        if (reg == 0 || reg == 10 || reg == 16 || reg == 18 || reg == 20) continue;
        CHECK(!v.write(reg, 0) && !v.read(reg, value));
    }
    // Unsupported packed pixel, RLE, PAL line height, read-only and reserved fields.
    for (unsigned mode : {1u, 3u, 4u, 0x40u, 0x8002u, 0x10002u})
        CHECK(!v.write(0, mode));
    CHECK(!v.write(10, 2) && !v.write(10, 0x2001));
    CHECK(!v.write(16, 0x8000) && !v.write(18, 385) && !v.write(20, 425));
    CHECK(!v.register_writes && !v.mode && !v.requested && !v.x && !v.y && !v.key);

    using Bytes = std::vector<uint8_t>;
    Bytes a(131072), b(131072), rgb(640 * 480 * 3, 71);
    ByteFootprint sa, sb;
    sa.capacity = sb.capacity = 131072;
    auto publish = [&] { return v.publish(a, b, &sa, &sb, rgb); };
    auto pixel = [&](unsigned x, unsigned y, unsigned r, unsigned g, unsigned b) {
        auto i = (y * 640 + x) * 3;
        return rgb.at(i) == r && rgb.at(i+1) == g && rgb.at(i+2) == b;
    };
    auto put = [](Bytes &bank, unsigned i, uint16_t word) {
        bank.at(i*2) = uint8_t(word);
        bank.at(i*2+1) = uint8_t(word >> 8);
    };
    CHECK(publish() && !v.frames && !v.line_reads && !v.pixels_read);
    CHECK(v.write(0, 2) && v.write(18, 192) && v.write(20, 68));
    CHECK(v.read(18, value) && value == 192 && v.read(20, value) && value == 68);
    CHECK(v.write(10, 1) && v.read(10, value) && value == 0x2000 && !v.fs);
    CHECK(v.requested == 1 && !v.swaps && v.register_writes == 4);
    // The entire line table must resolve before a failed scan can touch RGB,
    // bank state or read accounting. Aliased lines are legal.
    for (unsigned i = 0; i < 28; ++i) {
        put(a, i, 256);
        put(b, i, uint16_t(256 + 320*i));
    }
    put(b, 256, 0x801f);
    put(b, 257, 0x83e0);
    put(b, 258, 0xfc00);
    put(b, 259, 0x8000); // foreground, keyed
    put(b, 260, 0x7fff); // behind
    put(b, 261, 0xc641); // RGB 1,18,17
    put(b, 256+128, 0xffff); // first pixel beyond crop
    put(b, 256+320*27+127, 0xffff);
    const auto background = rgb;
    for (unsigned bad : {0u, 255u, 65217u, 65535u}) {
        put(b, 27, uint16_t(bad));
        CHECK(!publish() && !v.swaps && !v.fs && !v.frames && rgb == background);
        CHECK(!sa.read_bytes && !sb.read_bytes && !v.bank_reads[1]);
    }
    put(b, 27, 256+320*27);
    b.pop_back();
    CHECK(!publish());
    b.push_back(0);
    rgb.pop_back();
    CHECK(!publish());
    rgb.push_back(71);
    CHECK(publish() && v.read(10, value) && value == 0x2001);
    CHECK(v.frames == 1 && v.swaps == 1 && v.line_reads == 28 && v.pixels_read == 3584);
    CHECK(v.visible_pixels == 5 && v.output_pixels == 20 && v.bank_reads[1] == 3612);
    CHECK(!v.bank_reads[0] && !sa.read_bytes && sb.read_bytes == 7224);
    CHECK(sb.read_end == 2*(256+320*27+128));
    for (unsigned dy = 0; dy < 2; ++dy) for (unsigned dx = 0; dx < 2; ++dx) {
        CHECK(pixel(192+dx, 68+dy, 255, 0, 0));
        CHECK(pixel(194+dx, 68+dy, 0, 255, 0));
        CHECK(pixel(196+dx, 68+dy, 0, 0, 255));
        CHECK(pixel(198+dx, 68+dy, 71, 71, 71));
        CHECK(pixel(200+dx, 68+dy, 71, 71, 71));
        CHECK(pixel(202+dx, 68+dy, 8, 148, 140));
        CHECK(pixel(446+dx, 122+dy, 255, 255, 255));
    }
    CHECK(pixel(191, 68, 71, 71, 71) && pixel(448, 68, 71, 71, 71));
    CHECK(pixel(192, 67, 71, 71, 71) && pixel(446, 124, 71, 71, 71));

    // The last pending FS write wins. Reusing a visible bank still scans it.
    CHECK(v.write(10, 0) && v.write(10, 1) && publish());
    CHECK(v.frames == 2 && v.swaps == 1 && v.fs == 1 && sb.read_bytes == 14448);
    CHECK(v.write(0, 0x82) && v.read(0, value) && value == 0x8082);
    CHECK(v.write(16, 0x1234) && v.read(16, value) && value == 0x1234);
    CHECK(v.write(10, 0) && v.write(18, 384) && v.write(20, 424));
    put(a, 256, 0x1234); // custom key
    put(a, 257, 0xffff); // through reverses PRI
    put(a, 258, 0x001f); // visible red
    put(a, 27, 65216); // last legal full line in 128 KiB
    put(a, 65216+127, 0x03e0);
    rgb = background;
    CHECK(publish() && v.swaps == 2 && !v.fs);
    CHECK(pixel(384, 424, 71, 71, 71) && pixel(386, 424, 71, 71, 71));
    CHECK(pixel(388, 424, 255, 0, 0) && pixel(390, 424, 0, 0, 0));
    CHECK(pixel(639, 479, 0, 255, 0));
    CHECK(sa.read_end == 2*(65216+128) && sa.read_bytes == 7224);
    CHECK(v.visible_pixels == 10 + 3584 - 27*2 && v.output_pixels == 4*v.visible_pixels);
    CHECK(v.bank_reads[0] == 3612 && v.bank_reads[1] == 7224);
    CHECK(v.write(0, 0x80) && v.write(10, 1));
    rgb = background;
    CHECK(publish() && v.fs == 1 && v.swaps == 3 && rgb == background && v.frames == 3);
    CHECK(v.write(0, 2) && v.publish(a, b, nullptr, nullptr, rgb));
    CHECK(v.frames == 4 && sb.read_bytes == 14448 && v.bank_reads[1] == 10836);
    return 0;
}
