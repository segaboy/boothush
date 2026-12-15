#include "board_pvr_tiles.h"

#include <algorithm>
#include <cstdio>
#include <limits>

using boothush::board::MemoryBank;
using boothush::board::PvrTiles;
using Vertex = PvrTiles::Vertex;
using Triangle = PvrTiles::Triangle;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "PVR2 tile check failed at %d: %s\n", __LINE__, #x); return 1; } } while (0)

static constexpr uint32_t target = 0x600000, texture = 0x100000;
static constexpr uint32_t red = 0xffff0000, green = 0xff00ff00, blue = 0xff0000ff;

static Triangle face(float x, float y, float size, float z, uint32_t color) {
    return {{x, y, z, 0, 0, color, 0}, {x + size, y, z, 0, 0, color, 0},
            {x, y + size, z, 0, 0, color, 0}, 0x80840002, 0xc0000000, 0x20800000, 0};
}

static Triangle mapped() {
    auto t = face(0, 0, 4, 1, 0xffffffff);
    t.pcw = 0x8084000e;
    t.isp = 0xc2000000;
    t.tcw = 0x0c000000 | (texture >> 3);
    return t;
}

int main() {
    MemoryBank vram;
    vram.usable_bytes = vram.capacity_bytes = vram.activity.capacity = PvrTiles::bank_bytes;
    vram.data.assign(PvrTiles::bank_bytes, 0x51);
    vram.live_written_bitmap.resize(PvrTiles::bank_bytes / 128);
    PvrTiles gpu;
    auto draw = [&](const std::vector<Triangle> &commands) { return gpu.render(commands, vram, target); };
    auto read = [&](int x, int y) {
        const unsigned a = target + (y * 640 + x) * 2;
        return vram.data.at(a) | (vram.data.at(a+1) << 8);
    };
    auto texel = [&](unsigned x, unsigned y, unsigned c) {
        const unsigned a = texture + 2 * (8 * y + x);
        vram.data.at(a) = uint8_t(c);
        vram.data.at(a+1) = uint8_t(c >> 8);
    };

    // Both triangle boxes touch four tiles. Their shared diagonal must
    // cover exactly once, including the four pixel centers on the edge.
    Triangle a = face(30, 30, 4, 1, red), b = a;
    b.a.x = 34;
    b.a.y = 34;
    CHECK(draw({a,b}) && !gpu.error);
    CHECK(gpu.tiles == 4 && gpu.references == 8 && gpu.tested == 16 && gpu.pixels == 16);
    CHECK(gpu.writes == 640*480 && vram.write_count == gpu.writes && vram.any_written);
    CHECK(!gpu.texture_reads && !vram.any_read);
    CHECK(vram.activity.written == 640*480*2 && vram.activity.populated == vram.activity.written);
    CHECK(vram.activity.write_end == target + PvrTiles::frame_bytes);
    CHECK(vram.max_offset_written == vram.activity.write_end);
    CHECK(vram.live_written_bitmap[target/128] == 255 && !vram.live_written_bitmap[target/128-1]);
    for (int y=0; y<480; ++y)
        for (int x=0; x<640; ++x)
            CHECK(read(x,y) == (x >= 30 && x < 34 && y >= 30 && y < 34 ? 0xf800 : 0));
    CHECK(vram.data[target-1] == 0x51 && vram.data[target + PvrTiles::frame_bytes] == 0x51);

    // Partial clipping, degenerate and offscreen faces, last output pixel.
    CHECK(draw({face(-1,-1,4,1,green), face(639,479,8,1,blue),
                face(100,10,0,1,red), face(-80,-80,4,1,red)}));
    CHECK(read(0,0) == 0x07e0 && read(639,479) == 31 && !read(31,31));
    CHECK(gpu.pixels == 18 && gpu.tiles == 6 && gpu.references == 10);

    // A hidden opaque texture costs no fetches, regardless of list order.
    a = mapped();
    b = face(0,0,4,2,green);
    CHECK(draw({a,b}) && read(0,0) == 0x07e0 && !gpu.texture_reads);
    CHECK(draw({b,a}) && read(0,0) == 0x07e0 && !gpu.texture_reads);
    a = face(0,0,4,2,red);
    CHECK(draw({b,a}) && read(0,0) == 0xf800);
    a.isp = 0x80000000;
    CHECK(draw({b,a}) && read(0,0) == 0x07e0);
    a.b.z = 5;
    a.a.z = a.c.z = 1;
    CHECK(draw({b,a}) && read(0,0) == 0x07e0 && read(1,0) == 0xf800);

    // At (0.5,0.5) barycentric weights are 3/4, 1/8, 1/8.
    a = face(0,0,4,1,red);
    a.b.argb = green;
    a.c.argb = blue;
    CHECK(draw({a}) && read(0,0) == 0xb904);
    a.pcw &= ~2u;
    CHECK(draw({a}) && read(0,0) == 31);

    // Perspective divide changes the sampled texel from 1 to 2.
    a = mapped();
    texel(0,0,0xf800); texel(1,0,0x07e0); texel(2,0,31); texel(7,0,0xffff);
    a.b.u = 1;
    CHECK(draw({a}) && read(0,0) == 0x07e0 && gpu.texture_reads == 6);
    CHECK(vram.any_read && vram.read_count == 6 && vram.activity.read_bytes == 12);
    CHECK(vram.activity.read_end == texture + 12);
    a.b.z = 4;
    CHECK(draw({a}) && read(0,0) == 31);
    a = mapped();
    a.a.u = a.b.u = a.c.u = -0.0625f;
    CHECK(draw({a}) && read(0,0) == 0xffff);
    a.tsp |= 1 << 16;
    CHECK(draw({a}) && read(0,0) == 0xf800);
    a.tsp = 0x20840000;
    CHECK(draw({a}) && read(0,0) == 0xf800);

    // Equal contributions from four texels, followed by modulation and
    // saturated additive lighting on the sampled base color.
    a = mapped();
    texel(0,1,31); texel(1,1,0xffff);
    a.a.u = a.b.u = a.c.u = a.a.v = a.b.v = a.c.v = 0.125f;
    a.tsp |= 1 << 13;
    uint64_t reads = gpu.texture_reads;
    CHECK(draw({a}) && read(0,0) == 0x8410 && gpu.texture_reads == reads + 24);
    CHECK(vram.activity.read_end == texture + 20);
    a.tsp |= 0xc0;
    a.a.argb = a.b.argb = a.c.argb = red;
    a.a.oargb = a.b.oargb = a.c.oargb = 0x00ff2000;
    CHECK(draw({a}) && read(0,0) == 0xf900);

    // The width and height are independent. Verify the intended 1024²
    // header with a bilinear clamp on the final texel at the VRAM limit.
    a = mapped();
    a.tcw = 0x0c000000 | (0x200000 >> 3);
    a.tsp = 0x2081a0ff;
    a.a.u = a.b.u = a.c.u = a.a.v = a.b.v = a.c.v = 1;
    vram.data[0x3ffffe] = 0xe0;
    vram.data[0x3fffff] = 7;
    CHECK(draw({a}) && read(0,0) == 0x07e0 && vram.activity.read_end == 0x400000);

    // Punch-through rejects the first red texel, leaving the underlying
    // opaque triangle visible. A later transparent sample preserves a
    // previously accepted cutout's color and depth.
    a = mapped();
    a.tcw &= ~0x08000000u;
    a.pcw |= 0x04000000;
    a.tsp = 0x209000c0;
    a.b.u = 0.5f;
    texel(0,0,0x7c00); texel(1,0,0xfc00); texel(2,0,0x801f);
    b = face(0,0,4,0.5f,green);
    Triangle hole = a;
    hole.a.z = hole.b.z = hole.c.z = 2;
    hole.b.u = 0;
    CHECK(draw({a,b,hole}) && read(0,0) == 0x07e0 && read(1,0) == 0xf800 && read(2,0) == 31);
    a.tsp |= 1 << 19;
    CHECK(draw({a,b}) && read(0,0) == 0xf800);
    a.a.argb = a.b.argb = a.c.argb = 0x7fffffff;
    CHECK(draw({a,b}) && read(0,0) == 0x07e0);
    a.tsp &= ~0xc0u;
    a.tsp |= 0x40;
    CHECK(draw({a,b}) && read(0,0) == 0xf800);
    a.tsp = 0x20800080;
    CHECK(draw({a,b}) && read(0,0) == 0xffff);
    CHECK(vram.read_count == gpu.texture_reads && vram.activity.read_bytes == 2*gpu.texture_reads);
    CHECK(vram.write_count == gpu.writes && vram.activity.written_bytes == 2*gpu.writes);

    // Preflight must be transactional even when a bad header follows a
    // valid one. Test reserved fields, invalid ranges and both work caps.
    const auto saved = vram.data;
    const auto counters = gpu.tested + gpu.references + gpu.tiles + gpu.texture_reads + gpu.pixels + gpu.writes;
    reads = vram.read_count;
    uint64_t writes = vram.write_count;
    auto reject = [&](Triangle bad) { return !draw({mapped(),bad}) && gpu.error; };
    for (float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 1e30f}) {
        a = mapped(); a.a.x = bad; CHECK(reject(a));
        a = mapped(); a.b.u = bad; CHECK(reject(a));
        a = mapped(); a.c.z = bad; CHECK(reject(a));
    }
    a = mapped(); a.c.z = 0; CHECK(reject(a));
    a = mapped(); a.pcw |= 0x02000000; CHECK(reject(a));
    a = mapped(); a.isp ^= 0x02000000; CHECK(reject(a));
    a = mapped(); a.isp |= 0x04000000; CHECK(reject(a));
    a = mapped(); a.tsp |= 0x4000; CHECK(reject(a));
    a = mapped(); a.tsp |= 0x1000; CHECK(reject(a));
    a = mapped(); a.tcw |= 0x40000000; CHECK(reject(a));
    a = mapped(); a.tcw &= ~0x04000000; CHECK(reject(a));
    a = mapped(); a.tcw = 0x0c000000 | (target >> 3); CHECK(reject(a));
    a = mapped(); a.tcw = 0x0c0fffff; CHECK(reject(a));
    CHECK(!gpu.render({},vram,7) && !gpu.render({},vram,0xfffffff8));
    CHECK(!draw(std::vector<Triangle>(PvrTiles::max_triangles + 1, mapped())));
    CHECK(!draw(std::vector<Triangle>(110, face(0,0,640,1,red))));
    vram.read_only = true;
    CHECK(!draw({mapped()}));
    vram.read_only = false;
    CHECK(vram.data == saved && vram.write_count == writes && vram.read_count == reads);
    CHECK(counters == gpu.tested + gpu.references + gpu.tiles + gpu.texture_reads + gpu.pixels + gpu.writes);
    CHECK(draw({}) && !gpu.error && !read(0,0) && !read(639,479));
    CHECK(vram.write_count == writes + 640 * 480 && vram.read_count == reads);
    std::puts("PVR2 bounded tile raster checks passed");
}
