// Standalone synthetic checks for scanline batching and DMA accounting.
#include "board_pvr2.h"
#include "board_pvr_ta.h"

#include <cstdio>

using namespace boothush::board;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "Graphics check failed at line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static unsigned xy(unsigned x, unsigned y) { return x | (y << 16); }

static int spans() {
    // A short telemetry bank forces the per-pixel path. All inputs and
    // destinations in this fixture are inside both telemetry capacities.
    ByteFootprint full, partial;
    full.capacity = Ps1Gpu::kVramBytes;
    partial.capacity = full.capacity - 2;
    std::vector<uint8_t> a(full.capacity), ab(Ps1Gpu::kBitmapBytes);
    for (unsigned i = 0; i < a.size(); ++i) a[i] = uint8_t(i * 137 + (i >> 11));
    for (unsigned i = 0; i < 256; ++i) {
        unsigned offset = 2048 * 4 + i * 2;
        a[offset] = i % 5 ? uint8_t(i) : 0;
        a[offset+1] = i % 5 ? uint8_t(i * 191) : 0;
    }
    auto b = a, bb = ab;
    Ps1Gpu fast, reference;
    fast.reset(a.data(), ab.data(), &full);
    reference.reset(b.data(), bb.data(), &partial);
    auto send = [&](std::initializer_list<unsigned> words) {
        for (auto word : words) if (!fast.write(0, word) || !reference.write(0, word)) return false;
        return true;
    };
    CHECK(send({0xe3000000, 0xe4000000 | (470 << 10) | 625}));
    for (unsigned mode = 0; mode < 4; ++mode) {
        for (unsigned mask = 0; mask < 4; ++mask) {
            CHECK(send({0xe1000000 | (mode << 5), 0xe6000000 | mask,
                        0x62fb8743, xy(3,13), xy(647,460)}));
            CHECK(a == b && ab == bb);
        }
        // With a low-address page and palette, blended destination reads
        // set the high-water mark. Include live page feedback and dithering.
        for (unsigned page : {0x80u, 0x8au}) {
            for (unsigned dither : {0u, 512u}) {
                CHECK(send({0xe6000000, 0xe1000000 | dither, 0x2ec5844f,
                            xy(17,32), (4u << 22), xy(600,37), ((page | (mode << 5)) << 16) | 255,
                            xy(36,453), 0xff00, xy(630,467), 0xffff}));
                CHECK(a == b && ab == bb);
                CHECK(fast.vram_reads == reference.vram_reads && fast.texture_words == reference.texture_words);
                CHECK(fast.pixels_written == reference.pixels_written);
                CHECK(fast.high_water_written_offset == reference.high_water_written_offset);
                CHECK(full.read_bytes == partial.read_bytes && full.read_end == partial.read_end);
                CHECK(full.written_bytes == partial.written_bytes && full.write_end == partial.write_end);
                CHECK(full.written == partial.written && full.populated == partial.populated);
                CHECK(full.blocks.size() == partial.blocks.size());
                for (size_t i = 0; i < full.blocks.size(); ++i)
                    CHECK(full.blocks[i].stores == partial.blocks[i].stores);
            }
        }
    }
    return 0;
}

static int display() {
    std::vector<uint8_t> ps(Ps1Gpu::kVramBytes), dc(640*480*2), rgb;
    // All possible 555 keyed words and 565 background words, including
    // the opaque black 0x8000 key and the transparent zero word.
    for (unsigned i = 0; i < 640*480; ++i) {
        const unsigned dst = ((i / 640) * 1024 + (i % 640)) * 2;
        if (i < 65536) {
            ps[dst] = uint8_t(i);
            ps[dst+1] = uint8_t(i >> 8);
        }
        dc[i*2] = uint8_t(~i);
        dc[i*2+1] = uint8_t(~i >> 8);
    }
    Ps1Gpu gpu;
    gpu.reset(ps.data());
    gpu.wide_allowed = true;
    CHECK(gpu.write(4,0x08000027) && gpu.write(4,0x03000000));
    Pvr2Display pvr;
    ByteFootprint activity;
    activity.capacity = dc.size();
    CHECK(pvr.write(0x44,5) && pvr.write(0x5c,(1 << 20) | (479 << 10) | 319));
    CHECK(pvr.present(dc, &activity, gpu, rgb));
    CHECK(pvr.visible_pixels == 640*480-65535 && activity.read_bytes == dc.size());
    CHECK(gpu.display_reads == 640*480 && pvr.pixels_read == 640*480);
    auto five = [](unsigned c) { return uint8_t(((c & 31) << 3) | ((c & 31) >> 2)); };
    for (unsigned i = 0; i < 640*480; ++i) {
        const bool keyed = i && i < 65536;
        const unsigned fg = (i >> 5) & 31;
        const unsigned g = keyed ? ((fg << 1) | (fg >> 4)) : ((~i >> 5) & 63);
        CHECK(rgb[3*i] == five(keyed ? i : ~i >> 11));
        CHECK(rgb[3*i+1] == ((g << 2) | (g >> 4)));
        CHECK(rgb[3*i+2] == five(keyed ? i >> 10 : ~i));
    }
    return 0;
}

static int dma() {
    MemoryBank bank;
    bank.usable_bytes = bank.activity.capacity = PvrTa::vram_bytes;
    bank.data.resize(bank.usable_bytes);
    PvrTa ta;
    auto packet = [&](unsigned i, unsigned control, unsigned x, unsigned y, unsigned z) {
        unsigned a = i*32;
        for (auto w : {control,x,y,z})
            for (int bit = 0; bit < 32; bit += 8) bank.data[a++] = uint8_t(w >> bit);
    };
    packet(0,0x80840002,0xc0000000,0x20800000,0);
    packet(1,0xe0000000,0,0,0x3f800000);
    packet(2,0xe0000000,0x41000000,0,0x3f800000);
    packet(3,0xf0000000,0,0x41000000,0x3f800000);
    CHECK(ta.write(0x144,0x80000000,bank));
    // One complete end packet followed by a forbidden word. A packet
    // decoder must fault before charging the other seven words.
    CHECK(!ta.write(0x1004,6*32,bank) && ta.error);
    CHECK(ta.triangles == 1 && ta.lists == 1 && ta.dma_words == 41);
    CHECK(bank.read_count == 41 && bank.activity.read_bytes == 164 && bank.activity.read_end == 164);
    return 0;
}

int main() { return spans() || display() || dma(); }
