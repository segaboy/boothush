#include "board_pce_video.h"

#include <cstdio>

using namespace boothush::board;

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

int main() {
    MemoryBank pce, md, cram;
    pce.data.resize(65536);
    md.data.resize(65536);
    cram.data.resize(128);
    for (auto *b : {&pce, &md, &cram}) b->activity.capacity = b->data.size();
    PceVideo video;
    GenesisVdp vdp;
    video.reset(pce.data.data(), &pce, &md, &cram);
    vdp.reset(md.data.data(), cram.data.data());
    auto reg = [&](uint8_t r, unsigned data) {
        video.write_vdc(0, r);
        video.write_vdc(2, uint8_t(data));
        video.write_vdc(3, uint8_t(data >> 8));
    };
    auto address = [&](unsigned i) {
        video.write_vce(2, uint8_t(i));
        video.write_vce(3, uint8_t(i >> 8));
    };
    auto color = [&](unsigned c) {
        video.write_vce(4, uint8_t(c));
        video.write_vce(5, uint8_t(c >> 8));
    };

    // Word writes latch the low byte until high arrives. A high-byte read
    // prefetches exactly one following word, even with a non-unit stride.
    reg(5, 0x0880);
    reg(0, 0x1234);
    video.write_vdc(0, 2);
    video.write_vdc(2, 0x42);
    CHECK(!pce.write_count && !pce.data[0x2468]);
    video.write_vdc(3, 0x91);
    reg(2, 0x1234);
    CHECK(pce.data[0x2468] == 0x42 && pce.data[0x2469] == 0x91 && pce.data[0x24a8] == 0x34);
    CHECK(pce.activity.written == 4 && pce.write_count == 2 && video.vdc_writes == 12);
    reg(1, 0x1234);
    video.write_vdc(0, 2);
    CHECK(video.read_vdc(2) == 0x42 && video.read_vdc(2) == 0x42);
    CHECK(video.read_vdc(3) == 0x91 && video.read_vdc(2) == 0x34 && video.read_vdc(3) == 0x12);
    CHECK(pce.read_count == 3 && pce.activity.read_bytes == 6);
    reg(5, 0x80);
    reg(0, 0x7fff);
    reg(2, 0x7284);
    reg(2, 0x8888);
    CHECK(pce.data[65535] == 0x72 && pce.data[0] == 0 && pce.write_count == 3);

    // VCE uses a nine-bit pointer and wraps after the upper byte.
    address(511);
    color(0x1da);
    color(7);
    CHECK(video.palette[511] == 0x1da && video.palette[0] == 7 && video.vce_writes == 6);
    address(511);
    CHECK(video.read_vce(4) == 0xda && (video.read_vce(5) & 1) == 1);
    CHECK(video.read_vce(4) == 7 && (video.read_vce(5) & 1) == 0);

    // Distinct colors on all four planes and shared color zero. A corner
    // scroll puts the top left of cell zero at pixel (1,1) after both wraps.
    reg(0, 0);
    reg(2, 0x2100);
    reg(0, 0x1000);
    reg(2, 0x4888);
    reg(0, 0x1008);
    reg(2, 0x1828);
    reg(7, 511);
    reg(8, 511);
    address(32); color(0x1ff); color(7 << 3); color(7 << 6);
    address(36); color(7 << 3 | 7);
    address(40); color(7 << 6 | 7);
    address(47); color(0x1ff);
    auto pixels = video.compose(vdp);
    CHECK(pixels.size() == 320 * 240 * 3);
    CHECK(pce.activity.read_bytes > 10000 && md.activity.read_bytes > 10000);
    auto at = [&](unsigned x, unsigned y) {
        const unsigned col = (x * 320 + 255) / 256;
        const unsigned row = (y * 240 + 223) / 224;
        const auto *c = pixels.data() + (row * 320 + col) * 3;
        return (c[0] << 16) | (c[1] << 8) | c[2];
    };
    CHECK(at(0, 0) == 0x0000ff && at(1, 1) == 0xff0000 && at(2, 1) == 0x00ff00);
    CHECK(at(3, 1) == 0xff00ff && at(4, 1) == 0x00ffff && at(5, 1) == 0xffffff);
    CHECK(at(6, 1) == 0x0000ff && at(255, 223) == 0x0000ff);
    reg(5, 0);
    CHECK(video.compose(vdp) != pixels);
    reg(5, 0x80);
    reg(7, 0);
    reg(8, 0);

    // A 2x2 Genesis sprite over a linked 1x1 at the same position.
    auto word = [&](unsigned a, unsigned v) {
        md.data[a] = uint8_t(v >> 8);
        md.data[a + 1] = uint8_t(v);
    };
    auto sprite = [&](unsigned slot, int x, int y, unsigned link_size, unsigned attr) {
        const unsigned a = 0xfc00 + slot * 8;
        word(a, 128 + y); word(a + 2, link_size); word(a + 4, attr); word(a + 6, 128 + x);
    };
    vdp.write_ctrl16(0x857e);
    cram.data[3] = 0x0e;
    cram.data[5] = 0xe0;
    cram.data[6] = 0x0e;
    cram.data[8] = 0x0e;
    cram.data[9] = 0xee;
    cram.data[35] = 0xee;
    for (unsigned tile = 1; tile <= 4; ++tile)
        std::fill_n(md.data.begin() + 32 * tile, 32, uint8_t(tile * 17));
    md.data[32] = 0x01;
    sprite(0, 0, 0, 0x0507, 1);
    sprite(7, 0, 0, 0, 3);
    pixels = video.compose(vdp);
    CHECK(at(0, 0) == 0x0000fc && at(1, 0) == 0xfc0000 && at(0, 8) == 0x00fc00);
    CHECK(at(8, 0) == 0x0000fc && at(8, 8) == 0xfcfcfc && at(16, 0) == 0x0000ff);
    CHECK(cram.activity.read_bytes > 0);
    sprite(0, 0, 0, 0x0507, 0x1801);
    sprite(7, 0, 0, 7, 3); // malformed cycle terminates
    pixels = video.compose(vdp);
    CHECK(at(0, 0) == 0xfcfcfc && at(7, 8) == 0x0000fc && at(8, 7) == 0x00fc00);
    CHECK(at(14, 15) == 0xfc0000 && at(15, 15) == 0x0000ff);

    // Plane A wins over sprites, inherits neither the sprite palette nor
    // its flip flags. A transparent texel leaves the previous layer intact.
    word(0xc000, 0x2001);
    word(0xc080, 0x2801);
    pixels = video.compose(vdp);
    CHECK(at(0, 0) == 0xfcfcfc && at(1, 0) == 0xfcfc00);
    CHECK(at(0, 8) == 0xfcfc00 && at(7, 8) == 0x0000fc);
    sprite(0, -7, -7, 0x007f, 4); // invalid next slot, partially clipped
    pixels = video.compose(vdp);
    CHECK(at(0, 0) == 0xfcfcfc && at(8, 8) == 0x0000ff);
    PceVideo plain;
    plain.reset(pce.data.data());
    plain.palette = video.palette;
    CHECK(plain.compose(vdp) == pixels);
    video.mixer = 63;
    pixels = video.compose(vdp);
    CHECK(at(0, 0) == 0 && at(15, 15) == 0);
    video.mixer = 128 | 63;
    pixels = video.compose(vdp);
    CHECK(at(0, 0) == 0xffffff);
    // With a one-pixel Plane A shift, column 1's yellow moves to 2.
    sprite(0, -80, -80, 0, 0);
    reg(5, 0); // isolate a solid blue VCE backdrop
    vdp.write_ctrl16(0x8b03);
    vdp.write_ctrl16(0x8d38);
    word(0xe000, 1);
    video.mixer = 0;
    pixels = video.compose(vdp);
    CHECK(at(1,0) == 0x0000ff && at(2,0) == 0xfcfc00);
    video.mixer = 64;
    pixels = video.compose(vdp);
    CHECK(at(2,0) == 0xfcfcff);
    video.set_gain(0, 127);
    video.set_gain(1, 128);
    pixels = video.compose(vdp);
    CHECK(at(1,0) == 0x00007f && at(2,0) == 0x7e7e7f);
    video.set_gain(0, 0);
    video.set_gain(1, 255);
    pixels = video.compose(vdp);
    CHECK(at(1,0) == 0 && at(2,0) == 0xfcfc00);
    video.mixer = 0;
    video.set_gain(0, 255);
    video.set_gain(1, 0);
    pixels = video.compose(vdp);
    CHECK(at(1,0) == 0xff && at(2,0) == 0); // dark ink still occludes
    video.reset(pce.data.data());
    CHECK(video.vce_gain == 255 && video.vdp_gain == 255);

    // Select absolute raster origins in each chip's native word order.
    for (auto *b : {&pce, &md, &cram}) {
        std::fill(b->data.begin(), b->data.end(), 0);
        b->activity.read_bytes = b->activity.read_end = b->read_count = 0;
    }
    video.reset(pce.data.data(), &pce, &md, &cram);
    vdp.reset(md.data.data(), cram.data.data());
    vdp.write_ctrl16(0x857e);
    vdp.write_ctrl16(0x8405); // Plane B at 0xa000
    auto little = [&](unsigned a, unsigned v) {
        pce.data[a] = uint8_t(v);
        pce.data[a + 1] = uint8_t(v >> 8);
    };
    little(0xf7fe, 0x0907); // rows 7 and 8 only
    little(0xf800 + 2 * 7, 0xffff);
    little(0xf800 + 2 * 8, 0x0102);
    little(0x7fe, 0xf7ff); // final BAT cell, last pattern, palette bits ignored
    little(0xffee, 1);
    little(0x7c0, 0x0100);
    little(0x200e, 0x8000);
    little(0, 0x0101);
    little(0x2022, 0x2020);
    address(0);
    color(0x1ff); color(7 << 3 | 2); color(7 << 6); color(7);
    auto md_color = [&](unsigned i, unsigned value) {
        cram.data[i * 2] = uint8_t(value >> 8);
        cram.data[i * 2 + 1] = uint8_t(value);
    };
    md_color(1, (2 << 9) | (1 << 5) | (7 << 1)); // RGB5 = 31,1,10
    md_color(2, 3 << 5);
    md_color(3, 3 << 9);
    reg(7, 7); reg(8, 9);
    const auto basic = video.compose(vdp);
    const auto reads = cram.read_count;
    video.write_vce(6, 0xa1);
    pixels = video.compose(vdp);
    CHECK(at(0,6) == 0 && at(0,7) == 0xff0852 && at(1,7) == 0x00ff00);
    CHECK(at(2,7) == 0 && at(0,8) == 0x0000ff && at(0,9) == 0);
    CHECK(pce.activity.read_end == 65536 && cram.read_count == reads + 15);
    const auto single_reads = md.activity.read_bytes;

    // Independent B origin and both flip flags. Nonzero B halves even
    // over black. Quantize the sum to RGB5 before expanding and fading.
    word(0xf800 + 2 * 7, 0xfeff);
    word(0xa7fe, 0xffff);
    md.data[0xffe4] = 0x20;
    word(0xa7c0, 2);
    md.data[2 * 32 + 6 * 4] = 0x02;
    md_color(18, 1 << 9 | 7 << 5);
    address(18); color(2 << 3 | 2 << 6 | 1); // RGB5 = 2,30,5
    video.write_vce(6, 0xa3);
    pixels = video.compose(vdp);
    CHECK(at(0,7) == 0x847b39 && at(1,7) == 0x00ff00 && at(2,7) == 0x087b10);
    CHECK(at(0,8) == 0x0000ff && at(0,9) == 0);
    CHECK(md.activity.read_end == 0xffe8 && md.activity.read_bytes > single_reads);
    video.set_gain(0, 128); video.set_gain(1, 128);
    pixels = video.compose(vdp);
    CHECK(at(0,7) == 0x423e1d && at(1,7) == 0x008000);
    video.set_gain(0, 0); video.set_gain(1, 255);
    pixels = video.compose(vdp);
    CHECK(at(0,7) == 0x087b14 && at(1,7) == 0);
    video.set_gain(0, 255);
    video.write_vce(6, 0);
    CHECK(video.compose(vdp) == basic);

    // Unclipped rows can address any source line. Sprites and Plane A
    // keep their normal priority both inside and outside the window.
    video.write_vce(6, 0xa3);
    little(0xf7fe, 7);
    little(0xf800, 0x0102);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0x0000ff);
    little(0xf7fe, 0x0907);
    sprite(0, 0, 0, 0, 0x6004);
    std::fill_n(md.data.begin() + 4 * 32, 32, uint8_t(0x11));
    md_color(49, 0x0e); md_color(50, 0xe0);
    word(0xc000, 0x6005);
    md.data[5 * 32] = 0x20;
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0x00fc00 && at(1,0) == 0xfc0000 && at(0,7) == 0xfc0000);
    video.reset(pce.data.data());
    const auto defaults = video.compose(vdp);
    video.write_vce(6, 0xa1);
    CHECK(video.compose(vdp) != defaults);
    video.reset(pce.data.data());
    CHECK(video.compose(vdp) == defaults);

    // The sprite aperture and each SAT Y flag must both opt in. A slot
    // and a CRAM row need not be the same. Select slot 3 and CRAM row 2.
    for (auto *b : {&pce, &md, &cram}) {
        std::fill(b->data.begin(), b->data.end(), 0);
        b->activity.read_bytes = b->activity.read_end = b->read_count = 0;
    }
    video.reset(pce.data.data(), &pce, &md, &cram);
    vdp.reset(md.data.data(), cram.data.data());
    vdp.write_ctrl16(0x857e);
    reg(5, 0); // Backdrop only. Any PCE VRAM traffic comes from tones.
    address(0); color(7);
    md_color(33, 7 << 9 | 1 << 5 | 4 << 1);
    address(256 + 3 * 16 + 1);
    video.write_vce(7, 0xb2);
    color(6 << 6 | 5 << 3 | 1); // pointer retained, RGB6 = 37,14,57
    std::fill_n(md.data.begin() + 32, 4 * 32, uint8_t(0x11));
    md.data[32 + 3] = 0x10; // final column of first row is transparent
    sprite(0, 0, 0, 0x0500, 0x4001);
    const auto legacy = video.compose(vdp);
    pixels = legacy;
    CHECK(at(0,0) == 0x9024fc && at(7,0) == 0x0000ff && !pce.read_count);
    word(0xfc00, 0x8680);
    video.write_vce(7, 0xb1);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0x9439e7 && at(7,0) == 0x0000ff && !pce.read_count);
    video.write_vce(7, 0xb2);
    pce.data[0xa110] = 0x1b; // 0 -3 -1 +2, left to right
    pce.data[0xa111] = 0xe4;
    pce.data[0xa140 + 15] = 0x01; // bottom right of the fourth tile
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0x9638e7 && at(1,0) == 0x8a2cdb);
    CHECK(at(2,0) == 0x9234e3 && at(3,0) == 0x9e41ef);
    CHECK(at(4,0) == 0x9e41ef && at(5,0) == 0x9234e3);
    CHECK(at(6,0) == 0x8a2cdb && at(7,0) == 0x0000ff);
    CHECK(pce.activity.read_end == 0xa150 && pce.activity.read_bytes == 64);
    // One set of tiles, two distinct precisions. The source copy must
    // consume no additional tone bytes and leave the first copy intact.
    word(0xfc02, 0x0501);
    sprite(1, 16, 0, 0x0500, 0x4001);
    word(0xfc08, 0xc680);
    pixels = video.compose(vdp);
    CHECK(at(1,0) == 0x8a2cdb && at(17,0) == 0x9439e7 && at(23,0) == 0x0000ff);
    CHECK(pce.activity.read_bytes == 128);
    word(0xfc08, 0x4680); // The override alone does not enable paired color.
    pixels = video.compose(vdp);
    CHECK(at(17,0) == 0x9024fc);
    word(0xfc02, 0x0500);
    word(0xfc04, 0x5801); // flip the whole object on both axes
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0x8a2cdb && at(1,0) == 0x9638e7);
    CHECK(at(8,15) == 0x0000ff && at(12,15) == 0x9e41ef);
    // Plane A still reads CRAM, even when the cell's priority bit is set.
    word(0xc000, 0xc001);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0x9024fc && at(7,0) == 0x9638e7);
    word(0xc000, 0);
    word(0xfc04, 0x4001);
    video.set_gain(1, 128);
    video.mixer = 64;
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0x4b1cff); // gain precedes saturated addition over blue
    video.set_gain(1, 255);
    video.mixer = 0;
    video.write_vce(7, 0xba);
    CHECK(video.compose(vdp) == legacy);

    // Slot 7 and pen 15 use the final low/high VCE words. No CRAM read.
    // The tone data end immediately before the raster window area.
    address(383); color(7 << 3 | 1);
    address(511); color(7 << 3); // RGB6 = 63,0,1
    word(0xfc00, 0x8e80); word(0xfc02, 0); word(0xfc04, 1375);
    std::fill_n(md.data.begin() + 1375 * 32, 64, uint8_t(0xff));
    pce.data[0xf6ff] = 0x07; // clip in both directions in the final two pixels
    pce.data[0xf700] = 0xff; // must not be sampled
    video.write_vce(7, 0xb2);
    const auto cram_before = cram.read_count;
    pixels = video.compose(vdp);
    CHECK(at(6,7) == 0xf30000 && at(7,7) == 0xff080c);
    CHECK(pce.activity.read_end == 0xf700 && cram.read_count == cram_before);
    const auto tone_reads = pce.read_count;
    word(0xfc04, 1376);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0xff0004 && pce.read_count == tone_reads);
    video.write_vce(7, 0xb1);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0xff0000 && pce.read_count == tone_reads);
    video.reset(pce.data.data(), &pce, &md, &cram);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0);

    // VDC foreground stencils are in scrolled background space. The
    // corner of a 32x32 BAT crosses both wraps inside one sprite tile.
    address(0); color(7);
    address(17); color(7 << 6);
    address(383); color(7 << 3 | 1);
    address(511); color(7 << 3);
    reg(9, 0);
    reg(7, 255); reg(8, 255);
    little(0x7fe, 0x1100); // bottom right, tile 256, palette 1
    little(0x7c0, 0x1101);
    little(0, 0x1101);
    little(0x200e, 1);
    little(0x202e, 0xff);
    little(0x2020, 0xff);
    pce.data[0x9400] = 255;
    pce.data[0x9401] = 3;
    pce.data[0x9fff] = 0x01;
    pce.data[0x981f] = 0x80;
    pce.data[0x9818] = 0x40;
    word(0xfc04, 1376 | 0x1800); // sprite flips must not flip the mask
    word(0xfc00, 0x9e80);
    for (unsigned mode : {0xb1, 0xb2}) {
        video.write_vce(7, uint8_t(mode));
        const auto red = mode == 0xb1 ? 0xff0000u : 0xff0004u;
        pixels = video.compose(vdp);
        CHECK(at(0,0) == 0x00ff00 && at(1,0) == 0x00ff00 && at(2,0) == red);
        CHECK(at(0,1) == red && at(1,1) == red && at(2,1) == 0x00ff00);
        word(0xfc00, 0x8e80); // paired color alone
        pixels = video.compose(vdp);
        CHECK(at(0,0) == red && at(2,1) == red);
        word(0xfc00, 0x9e80);
    }
    word(0xfc00, 0x1080); // bit 12 alone cannot enable stenciling
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0);
    word(0xfc00, 0x9e80);
    reg(9, 0x50); // 64x64, sprite clipped at the left edge
    reg(7, 511); reg(8, 511);
    little(0x1ffe, 0x1100);
    little(0x1f80, 0x1101);
    word(0xfc06, 126);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0x00ff00 && at(1,0) == 0x00ff00 && at(2,0) == 0xff0004);
    word(0xfc06, 128);
    // Plane A wins, and a disabled background or line-table mode cannot
    // occlude a marked sprite using stale stencil data.
    word(0xc000, 1);
    md_color(1, 0x0eee);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0xfcfcfc);
    word(0xc000, 0);
    reg(5, 0);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0xff0004);
    reg(5, 0x80);
    video.write_vce(6, 0xa3);
    pixels = video.compose(vdp);
    CHECK(at(0,0) == 0xff0004);
    return 0;
}
