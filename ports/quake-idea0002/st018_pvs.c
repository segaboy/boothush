/* SPDX-License-Identifier: GPL-2.0-only
 * Freestanding A32 entry for the IDEA-0002 custom board. The mailbox,
 * wait convention and memory layout belong to BootHush's board contract.
 */
#include "pvs_worker.h"

extern volatile uint8_t mailbox;

__attribute__((section(".pvs_job")))
struct {
    int32_t viewleaf;
    uint32_t compressed_length;
    int32_t root_parent;
    uint32_t capacity;
    uint8_t compressed[4];
} job = {1, 4, -1, 4, {5, 0, 2, 128}};

__attribute__((section(".pvs_result")))
struct {
    uint32_t signature;
    int32_t status;
    uint32_t marked;
    uint32_t frame;
    int32_t oldviewleaf;
    uint32_t left_guard;
    uint8_t vis[4];
    uint32_t right_guard;
} result = {0, 0, 0, 0, -1, 0xaaaaaaaa, {0xcc, 0xcc, 0xcc, 0xcc}, 0x55555555};

__attribute__((section(".pvs_nodes"))) bsp_node_t nodes[36];
_Static_assert(sizeof(job) == 20 && sizeof(result) == 32 && sizeof(nodes[0]) == 12,
               "The worker's guest RAM ABI changed");

__attribute__((section(".text.entry"), noreturn))
void boot(void)
{
    while (mailbox != 2) __asm__ volatile ("swi 0");

    /* Match the Sluice example's two subtrees, leaves 1..32 and root 33. */
    for (unsigned i = 0; i <= 32; ++i) nodes[i].parent_index = 34;
    nodes[2].parent_index = 35;
    nodes[33].parent_index = job.root_parent;
    nodes[34].parent_index = 33;
    nodes[35].parent_index = 33;

    uint8_t scratch[4];
    bsp_world_t world = {32, 36, 0, -1, nodes};
    if (job.compressed_length > sizeof job.compressed || job.capacity > sizeof result.vis) {
        result.status = PVS_ERR_CAPACITY;
    } else {
        result.status = quake_mark_leaves(&world, job.viewleaf, job.compressed,
                                          job.compressed_length, result.vis, job.capacity,
                                          scratch, sizeof scratch, &result.marked);
    }
    result.frame = world.visframecount;
    result.oldviewleaf = world.oldviewleaf;
    result.signature = 0x38315453; /* ST18 */
    /* Report visibility for leaves 1 and 3 in response bits 0 and 1. */
    uint8_t leaves = (result.vis[0] & 1u) | ((result.vis[0] & 4u) >> 1);
    /* Publish the response only after the result record. */
    __asm__ volatile ("" ::: "memory");
    mailbox = result.status ? (uint8_t)(0xe0u | (0u - (uint32_t)result.status))
                            : (uint8_t)(0x90u | leaves);

    for (;;) __asm__ volatile ("swi 0");
}
