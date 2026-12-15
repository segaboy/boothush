/* SPDX-License-Identifier: GPL-2.0-only
 * Tideworks' guest-to-guest axial polygon list. Distances are Q8 tiles.
 * The ARM60 owns construction. The ST018 consumes complete lists only.
 */
#ifndef TIDEWORKS_SURFACE_H
#define TIDEWORKS_SURFACE_H

#include <stdint.h>

typedef struct {
    int axis, dist, side;
    int u0, u1, v0, v1;
    int material;
} Surface;

/* Axis 0 uses Y,Z, axis 1 uses X,Z and axis 2 uses X,Y. Side zero is
 * visible on the positive side of the plane. Offsets are in 3DO DRAM. */
#define SURFACE_CAP 512
#define SURFACE_COUNT_OFFSET 0x60000
#define SURFACE_DATA_OFFSET  0x60004
#define SURFACE_LEAF_OFFSET  0x64004
_Static_assert(sizeof(Surface)==32, "surface list requires 32-byte records");
_Static_assert(SURFACE_DATA_OFFSET+SURFACE_CAP*sizeof(Surface)==SURFACE_LEAF_OFFSET,
               "surface table must end at the leaf range index");

int load_surfaces(void);
int floor_height(int x, int y);

/* Shared with the guest BSP loader. A coordinate is either zero or an
 * exact integral binary32 value in [32,4096]. No FPU or compiler lib. */
static inline int surface_coord(uint32_t bits)
{
    if (!bits) return 0;
    unsigned exp=bits>>23, mantissa=(bits&0x7fffffu)|0x800000u;
    if (exp<132 || exp>139) return -1;
    unsigned d=mantissa>>(150-exp);
    if (d>4096 || (d<<(150-exp))!=mantissa) return -1;
    return (int)d;
}

const uint32_t *surface_lump(unsigned id, unsigned stride, unsigned cap, uint32_t *count);
int surface_plane(unsigned index, int *dist);

#endif
