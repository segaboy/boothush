/*
 * Freestanding, bounds-checked port of Quake I PVS decompression and leaf marking.
 * Derived from id Software WinQuake (commit bf4ac424ce754894ac8f1dae6a3981954bc9852d):
 *   - WinQuake/model.c: Mod_DecompressVis (L115-L153), Mod_LeafPVS (L155-L160)
 *   - WinQuake/r_main.c: R_MarkLeaves (L491-L519)
 * Modified 2026-12-14 for BootHush IDEA-0002: removed static scratch, added explicit
 * input/output/leaf/cycle bounds, atomic commit on success.
 * Licensed under GNU General Public License Version 2 (GPL-2.0).
 */
#include "pvs_worker.h"

pvs_status_t quake_decompress_vis(const uint8_t *in, size_t in_len,
                                  uint32_t numleafs,
                                  uint8_t *out, size_t out_cap,
                                  uint8_t *scratch, size_t scratch_cap)
{
    if (numleafs == 0 || numleafs > 32768u) return PVS_ERR_INVALID_COUNT;
    size_t row = (size_t)((numleafs + 7u) >> 3);
    if (!out || !scratch || out_cap < row || scratch_cap < row) return PVS_ERR_CAPACITY;

    if (!in) {
        for (size_t i = 0; i < row; ++i) scratch[i] = 0xFFu;
        for (size_t i = 0; i < row; ++i) out[i] = scratch[i];
        return PVS_OK;
    }

    size_t ip = 0;
    size_t op = 0;
    while (op < row) {
        if (ip >= in_len) return PVS_ERR_TRUNCATED_RUN;
        uint8_t b = in[ip++];
        if (b != 0) {
            scratch[op++] = b;
            continue;
        }
        if (ip >= in_len) return PVS_ERR_TRUNCATED_RUN;
        uint8_t c = in[ip++];
        if (c == 0) return PVS_ERR_ZERO_RUN;
        if (op + (size_t)c > row) return PVS_ERR_OVERLONG;
        while (c--) {
            scratch[op++] = 0;
        }
    }

    /* Atomic publication only after the entire row validates cleanly. */
    for (size_t i = 0; i < row; ++i) out[i] = scratch[i];
    return PVS_OK;
}

pvs_status_t quake_leaf_pvs(int32_t leaf_index, const uint8_t *compressed_vis, size_t in_len,
                            uint32_t numleafs,
                            uint8_t *out, size_t out_cap,
                            uint8_t *scratch, size_t scratch_cap)
{
    if (leaf_index < 0 || (uint32_t)leaf_index > numleafs) return PVS_ERR_INVALID_LEAF;
    if (leaf_index == 0) {
        return quake_decompress_vis(NULL, 0, numleafs, out, out_cap, scratch, scratch_cap);
    }
    return quake_decompress_vis(compressed_vis, in_len, numleafs, out, out_cap, scratch, scratch_cap);
}

pvs_status_t quake_mark_leaves(bsp_world_t *world, int32_t viewleaf,
                               const uint8_t *compressed_vis, size_t in_len,
                               uint8_t *vis_out, size_t vis_cap,
                               uint8_t *scratch, size_t scratch_cap,
                               uint32_t *marked_leaves_out)
{
    if (!world || !world->nodes || world->numleafs == 0 || world->numnodes <= world->numleafs) {
        return PVS_ERR_INVALID_COUNT;
    }
    if (viewleaf < 0 || (uint32_t)viewleaf > world->numleafs) {
        return PVS_ERR_INVALID_LEAF;
    }

    /* Upstream R_MarkLeaves reuse check: unchanged viewleaf keeps current visframe markings. */
    if (world->oldviewleaf == viewleaf) {
        return PVS_OK;
    }

    pvs_status_t st = quake_leaf_pvs(viewleaf, compressed_vis, in_len, world->numleafs,
                                     vis_out, vis_cap, scratch, scratch_cap);
    if (st != PVS_OK) return st;

    uint32_t next_frame = world->visframecount + 1u;
    uint32_t marked = 0;

    /* First validate parent chains for cycles before publishing visframecount. */
    for (uint32_t i = 0; i < world->numleafs; ++i) {
        if ((vis_out[i >> 3] & (uint8_t)(1u << (i & 7u))) == 0) continue;
        int32_t idx = (int32_t)(i + 1u);
        uint32_t hops = 0;
        while (idx >= 0) {
            if ((uint32_t)idx >= world->numnodes || hops >= world->numnodes) {
                return PVS_ERR_PARENT_CYCLE;
            }
            idx = world->nodes[idx].parent_index;
            ++hops;
        }
    }

    world->visframecount = next_frame;
    world->oldviewleaf = viewleaf;

    for (uint32_t i = 0; i < world->numleafs; ++i) {
        if (vis_out[i >> 3] & (uint8_t)(1u << (i & 7u))) {
            ++marked;
            int32_t idx = (int32_t)(i + 1u);
            while (idx >= 0) {
                if (world->nodes[idx].visframe == next_frame) break;
                world->nodes[idx].visframe = next_frame;
                idx = world->nodes[idx].parent_index;
            }
        }
    }
    if (marked_leaves_out) *marked_leaves_out = marked;
    return PVS_OK;
}
