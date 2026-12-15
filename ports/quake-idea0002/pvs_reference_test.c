/*
 * Host reference oracle & conformance test for IDEA-0002 Quake PVS & R_MarkLeaves port.
 * Compares freestanding checked pvs_worker.c against the exact upstream WinQuake algorithm
 * (bf4ac424ce754894ac8f1dae6a3981954bc9852d) on valid inputs, and verifies malformed inputs,
 * canary guards, cyclic parent links, non-multiples of 8, last-bit, and visframe reuse.
 */
#include "pvs_worker.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "pvs_reference_test FAILED at line %d: %s\n", __LINE__, #cond); \
        return 1; \
    } \
} while (0)

/* Exact pinned upstream Mod_DecompressVis algorithm (valid inputs ONLY; never fed malformed rows). */
static void upstream_Mod_DecompressVis(const uint8_t *in, int numleafs, uint8_t *decompressed)
{
    int c;
    uint8_t *out = decompressed;
    int row = (numleafs + 7) >> 3;

    if (!in) {
        while (row) {
            *out++ = 0xFF;
            row--;
        }
        return;
    }

    do {
        if (*in) {
            *out++ = *in++;
            continue;
        }
        c = in[1];
        in += 2;
        while (c) {
            *out++ = 0;
            c--;
        }
    } while ((int)(out - decompressed) < row);
}

static uint32_t lcg_state = 0x12345678u;
static uint32_t next_rand(void) {
    lcg_state = lcg_state * 1664525u + 1013904223u;
    return lcg_state;
}

static size_t compress_vis_row(const uint8_t *raw, size_t row_bytes, uint8_t *comp)
{
    size_t op = 0;
    size_t i = 0;
    while (i < row_bytes) {
        if (raw[i] != 0) {
            comp[op++] = raw[i++];
        } else {
            size_t run = 0;
            while (i < row_bytes && raw[i] == 0 && run < 255) {
                ++i;
                ++run;
            }
            comp[op++] = 0;
            comp[op++] = (uint8_t)run;
        }
    }
    return op;
}

int main(void)
{
    uint8_t ref[64], scratch[64];
    /* Guarded output buffer: [0..3]=0xAA canary, [4..7]=4-byte output, [8..11]=0x55 canary */
    uint8_t guarded[12];
    const uint8_t sentinel_out[4] = {0xCC, 0xCC, 0xCC, 0xCC};

    /* 1. Exact assignment vectors (32 non-solid leaves -> 4-byte output row). */
    const uint8_t area_a_in[] = {0x05, 0x00, 0x02, 0x80};
    const uint8_t area_a_exp[] = {0x05, 0x00, 0x00, 0x80};
    const uint8_t area_b_in[] = {0x02, 0x00, 0x03};
    const uint8_t area_b_exp[] = {0x02, 0x00, 0x00, 0x00};
    const uint8_t area_a_ctrl_in[] = {0x01, 0x00, 0x02, 0x80};
    const uint8_t area_a_ctrl_exp[] = {0x01, 0x00, 0x00, 0x80};
    const uint8_t novis_exp[] = {0xFF, 0xFF, 0xFF, 0xFF};

    struct { const uint8_t *in; size_t len; const uint8_t *exp; } valid_cases[] = {
        {area_a_in, sizeof(area_a_in), area_a_exp},
        {area_b_in, sizeof(area_b_in), area_b_exp},
        {area_a_ctrl_in, sizeof(area_a_ctrl_in), area_a_ctrl_exp},
        {NULL, 0, novis_exp},
    };
    for (size_t i = 0; i < 4; ++i) {
        memset(guarded, 0xAA, 4);
        memcpy(guarded + 4, sentinel_out, 4);
        memset(guarded + 8, 0x55, 4);
        upstream_Mod_DecompressVis(valid_cases[i].in, 32, ref);
        CHECK(memcmp(ref, valid_cases[i].exp, 4) == 0);
        pvs_status_t st = quake_decompress_vis(valid_cases[i].in, valid_cases[i].len, 32,
                                               guarded + 4, 4, scratch, sizeof(scratch));
        CHECK(st == PVS_OK);
        CHECK(memcmp(guarded + 4, ref, 4) == 0);
        for (int g = 0; g < 4; ++g) CHECK(guarded[g] == 0xAA && guarded[8 + g] == 0x55);
    }

    /* 2. Malformed rows: explicit error, canary guards intact, NO partial result published! */
    const uint8_t mal_trunc[] = {0x05, 0x00};
    const uint8_t mal_zero[]  = {0x00, 0x00};
    const uint8_t mal_over[]  = {0x00, 0x05};
    struct { const uint8_t *in; size_t len; pvs_status_t exp; } bad_cases[] = {
        {mal_trunc, sizeof(mal_trunc), PVS_ERR_TRUNCATED_RUN},
        {mal_zero, sizeof(mal_zero), PVS_ERR_ZERO_RUN},
        {mal_over, sizeof(mal_over), PVS_ERR_OVERLONG},
    };
    for (size_t i = 0; i < 3; ++i) {
        memset(guarded, 0xAA, 4);
        memcpy(guarded + 4, sentinel_out, 4);
        memset(guarded + 8, 0x55, 4);
        pvs_status_t st = quake_decompress_vis(bad_cases[i].in, bad_cases[i].len, 32,
                                               guarded + 4, 4, scratch, sizeof(scratch));
        CHECK(st == bad_cases[i].exp);
        /* Output MUST still hold untouched sentinel_out (zero partial publication!). */
        CHECK(memcmp(guarded + 4, sentinel_out, 4) == 0);
        for (int g = 0; g < 4; ++g) CHECK(guarded[g] == 0xAA && guarded[8 + g] == 0x55);
    }

    /* 3. Non-multiples of 8, last-bit case, and 200 randomized bounded valid rows vs upstream. */
    const uint32_t counts[] = {1, 7, 8, 9, 13, 24, 31, 32, 33, 63, 64, 127};
    for (size_t ci = 0; ci < sizeof(counts) / sizeof(counts[0]); ++ci) {
        uint32_t n = counts[ci];
        size_t row = (size_t)((n + 7u) >> 3);
        uint8_t raw[32] = {0}, comp[64] = {0}, out[32] = {0};
        /* Last-bit case */
        raw[(n - 1) >> 3] = (uint8_t)(1u << ((n - 1) & 7u));
        size_t clen = compress_vis_row(raw, row, comp);
        upstream_Mod_DecompressVis(comp, (int)n, ref);
        CHECK(quake_decompress_vis(comp, clen, n, out, sizeof(out), scratch, sizeof(scratch)) == PVS_OK);
        CHECK(memcmp(out, ref, row) == 0);
    }
    for (int trial = 0; trial < 200; ++trial) {
        uint32_t n = 1u + (next_rand() % 256u);
        size_t row = (size_t)((n + 7u) >> 3);
        uint8_t raw[32] = {0}, comp[64] = {0}, out[32] = {0};
        for (size_t j = 0; j < row; ++j) {
            raw[j] = ((next_rand() & 3u) == 0) ? (uint8_t)(next_rand() & 0xFFu) : 0;
        }
        size_t clen = compress_vis_row(raw, row, comp);
        upstream_Mod_DecompressVis(comp, (int)n, ref);
        CHECK(quake_decompress_vis(comp, clen, n, out, sizeof(out), scratch, sizeof(scratch)) == PVS_OK);
        CHECK(memcmp(out, ref, row) == 0);
    }

    /* 4. R_MarkLeaves: A -> repeated A (reuse) -> B -> revisit A + cyclic parent guard. */
    bsp_node_t nodes[36];
    memset(nodes, 0, sizeof(nodes));
    /* Node 33 = root, Node 34 = Area A subtree (leaves 1, 3, 32), Node 35 = Area B subtree (leaf 2) */
    nodes[33].parent_index = -1;
    nodes[34].parent_index = 33;
    nodes[35].parent_index = 33;
    for (int i = 0; i <= 32; ++i) nodes[i].parent_index = 34;
    nodes[2].parent_index = 35;

    bsp_world_t world = {32, 36, 0, -1, nodes};
    uint8_t vis[4] = {0};
    uint32_t marked = 0;

    /* Area A */
    CHECK(quake_mark_leaves(&world, 1, area_a_in, sizeof(area_a_in), vis, 4, scratch, sizeof(scratch), &marked) == PVS_OK);
    CHECK(world.visframecount == 1 && marked == 3);
    CHECK(nodes[1].visframe == 1 && nodes[3].visframe == 1 && nodes[32].visframe == 1);
    CHECK(nodes[2].visframe == 0 && nodes[34].visframe == 1 && nodes[33].visframe == 1 && nodes[35].visframe == 0);

    /* Repeated frame in Area A -> visframecount must NOT increment! */
    CHECK(quake_mark_leaves(&world, 1, area_a_in, sizeof(area_a_in), vis, 4, scratch, sizeof(scratch), &marked) == PVS_OK);
    CHECK(world.visframecount == 1);

    /* Cross boundary to Area B */
    CHECK(quake_mark_leaves(&world, 2, area_b_in, sizeof(area_b_in), vis, 4, scratch, sizeof(scratch), &marked) == PVS_OK);
    CHECK(world.visframecount == 2 && marked == 1);
    CHECK(nodes[2].visframe == 2 && nodes[35].visframe == 2 && nodes[33].visframe == 2);
    CHECK(nodes[1].visframe == 1 && nodes[3].visframe == 1 && nodes[32].visframe == 1);

    /* Revisit Area A -> restores leaves 1, 3, 32 at visframe 3 */
    CHECK(quake_mark_leaves(&world, 1, area_a_in, sizeof(area_a_in), vis, 4, scratch, sizeof(scratch), &marked) == PVS_OK);
    CHECK(world.visframecount == 3 && marked == 3);
    CHECK(nodes[1].visframe == 3 && nodes[3].visframe == 3 && nodes[32].visframe == 3 && nodes[2].visframe == 2);

    /* Special solid leaf 0 -> all 32 leaves marked */
    CHECK(quake_mark_leaves(&world, 0, NULL, 0, vis, 4, scratch, sizeof(scratch), &marked) == PVS_OK);
    CHECK(world.visframecount == 4 && marked == 32);

    /* Cyclic parent link detection */
    nodes[34].parent_index = 33;
    nodes[33].parent_index = 34; /* Cycle! */
    CHECK(quake_mark_leaves(&world, 1, area_a_in, sizeof(area_a_in), vis, 4, scratch, sizeof(scratch), &marked) == PVS_ERR_PARENT_CYCLE);
    CHECK(world.visframecount == 4); /* Unchanged on error */

    puts("pvs_reference_test: ALL CHECKS PASSED (vectors, guards, 200 random rows, R_MarkLeaves, cycle guard)");
    return 0;
}
