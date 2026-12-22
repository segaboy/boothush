// Standalone. The vectors must run in release builds too.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "board_raster.h"
#include "raster_blit.h"
#include "raster_classic.h"
#include "raster_colors.h"
#include "raster_planar.h"
#include <cassert>
#include <cstdio>

using namespace boothush::board;
int main() {
    test_raster_blit();
    test_raster_classic();
    test_raster_colors();
    test_raster_planar();
    MemoryBank ram;
    ram.data.resize(128);
    ram.activity.capacity = 128;
    RasterPort p;
    p.slot = 5;
    p.io.bank = &ram;
    uint32_t v = 0;
    assert(!p.read(0x40, v) && !p.write(0x20, 0) && !p.write(0x40, 1));
    assert(!p.write(0x28, 126) && !p.write(0x28, UINT32_MAX - 3));
    assert(p.write(0x28, 124) && p.write(0x2c, 0x76543210));
    assert(!p.write(0x2c, 1) && !p.read(0x2c, v));
    assert(p.write(0x28, 124) && p.read(0x2c, v) && v == 0x76543210);
    assert(ram.activity.populated == 4 && p.uploads == 4 && p.downloads == 4);
    assert(p.write(0x28, 0) && p.write(0x2c, 0x8040) && p.write(0x20, 1));
    assert(p.read(0x40, v) && v == 2 && p.read(0x44, v) && v == 1);
    assert(p.write(0x00, UINT32_MAX) && !p.write(0x20, 1));
    assert(p.read(0x24, v) && v == 1 && p.result_reads == 2);
    std::puts("PASS 25 raster sockets, shared RAM, DMA and register bridge");
}
