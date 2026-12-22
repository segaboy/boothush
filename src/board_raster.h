#pragma once
#include "board_raster_catalog.h"
#include "board_raster_planar.h"
#include "board_raster_blit.h"
#include "board_raster_classic.h"
#include "board_raster_colors.h"

namespace boothush::board {

// v18's 32-bit register bridge transfers local bytes in ascending address
// order. Native pixel/DMA ordering is a property of each engine, not the bus.
struct RasterPort {
    RasterIO io;
    uint32_t cursor = 0;
    uint64_t commands = 0, writes = 0, result_reads = 0, uploads = 0, downloads = 0;
    unsigned slot = raster_count;

    bool run() {
        switch (slot) {
        case 0: case 9: case 10: case 11: case 12: case 20:
            return raster_blit(slot, io);
        case 1: case 2: case 3: case 8: case 13: case 15: case 16:
            return raster_classic(slot, io);
        case 4: case 5: case 6: case 7: case 14: case 21: case 24:
            return raster_planar(slot, io);
        case 17: case 18: case 19: case 22: case 23:
            return raster_colors(slot, io);
        default: return false;
        }
    }
    bool write(uint32_t off, uint32_t value) {
        if ((off & 3) || !io.bank || io.bank->read_only) return false;
        if (off < 0x20) {
            io.a[off/4] = value;
        } else if (off == 0x20) {
            if (value != 1 || !run()) return false;
            ++commands;
        } else if (off == 0x28) {
            if ((value & 3) || !io.span(value, 4)) return false;
            cursor = value;
        } else if (off == 0x2c) {
            if (!io.span(cursor, 4)) return false;
            for (unsigned i=0; i<4; ++i) io.put(cursor++, uint8_t(value >> (8*i)));
            uploads += 4;
        } else return false;
        ++writes;
        return true;
    }
    bool read(uint32_t off, uint32_t &value) {
        if ((off & 3) || !io.bank) return false;
        if (off < 0x20) value = io.a[off/4];
        else if (off == 0x24) value = uint32_t(commands);
        else if (off == 0x28) value = cursor;
        else if (off == 0x2c) {
            if (!io.span(cursor, 4)) return false;
            value = 0;
            for (unsigned i=0; i<4; ++i) value |= uint32_t(io.get(cursor++)) << (8*i);
            downloads += 4;
        } else if (off >= 0x40 && off < 0x60 && commands) {
            value = io.out[(off-0x40)/4];
            ++result_reads;
        } else return false;
        return true;
    }
};
} // namespace boothush::board
