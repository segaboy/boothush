/*
 * Freestanding, bounds-checked port of Quake I PVS decompression and leaf marking.
 * Derived from id Software WinQuake (commit bf4ac424ce754894ac8f1dae6a3981954bc9852d):
 *   - WinQuake/model.c: Mod_DecompressVis, Mod_LeafPVS
 *   - WinQuake/r_main.c: R_MarkLeaves
 * Licensed under GNU General Public License Version 2 (GPL-2.0).
 */
#ifndef IDEA0002_PVS_WORKER_H
#define IDEA0002_PVS_WORKER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PVS_OK = 0,
    PVS_ERR_INVALID_COUNT = -1,
    PVS_ERR_CAPACITY = -2,
    PVS_ERR_TRUNCATED_RUN = -3,
    PVS_ERR_ZERO_RUN = -4,
    PVS_ERR_OVERLONG = -5,
    PVS_ERR_PARENT_CYCLE = -6,
    PVS_ERR_INVALID_LEAF = -7,
} pvs_status_t;

typedef struct {
    uint32_t visframe;
    int32_t parent_index; /* -1 for root node */
    uint32_t surface_mask;
} bsp_node_t;

typedef struct {
    uint32_t numleafs;
    uint32_t numnodes;
    uint32_t visframecount;
    int32_t oldviewleaf;
    bsp_node_t *nodes; /* index 0 = solid leaf 0; indices 1..numleafs = non-solid leaves; numleafs+1..numnodes-1 = internal nodes */
} bsp_world_t;

/* Decompresses one Quake PVS row into caller-owned staging buffer without modifying dst on error. */
pvs_status_t quake_decompress_vis(const uint8_t *in, size_t in_len,
                                  uint32_t numleafs,
                                  uint8_t *out, size_t out_cap,
                                  uint8_t *scratch, size_t scratch_cap);

/* Mod_LeafPVS equivalent: leaf 0 (solid) or NULL compressed_vis produces all-visible 0xFF bytes. */
pvs_status_t quake_leaf_pvs(int32_t leaf_index, const uint8_t *compressed_vis, size_t in_len,
                            uint32_t numleafs,
                            uint8_t *out, size_t out_cap,
                            uint8_t *scratch, size_t scratch_cap);

/* R_MarkLeaves equivalent with visframe reuse, ancestor marking, and cycle detection. */
pvs_status_t quake_mark_leaves(bsp_world_t *world, int32_t viewleaf,
                               const uint8_t *compressed_vis, size_t in_len,
                               uint8_t *vis_out, size_t vis_cap,
                               uint8_t *scratch, size_t scratch_cap,
                               uint32_t *marked_leaves_out);

#ifdef __cplusplus
}
#endif

#endif
