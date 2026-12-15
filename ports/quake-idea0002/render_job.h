/* SPDX-License-Identifier: GPL-2.0-only
 * One outstanding frame, in little-endian 3DO DRAM. Only the ARM60 writes
 * request and only the ST018 writes complete. No simulated data caches.
 */
#ifndef TIDEWORKS_RENDER_JOB_H
#define TIDEWORKS_RENDER_JOB_H

#include <stdint.h>

#define JOB_OFFSET 0x10140
#define SHADE_OFFSET 0x12000
typedef struct {
    uint32_t request, complete, leaves;
    int key_x, key_y, med_x, med_y;
    uint32_t considered, drawn, spans;
    uint32_t max_render_us, late_frames;
} RenderJob;

#endif
