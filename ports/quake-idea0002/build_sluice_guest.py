#!/usr/bin/env python3
"""Build the IDEA-0002 Quake PVS + R_MarkLeaves + Sluice 3-CPU guest images from the locked board contract."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct

from guest_asm import Asm68k, Asm6502, AsmSpc700, encode_brr_waveform

ROOT = Path(__file__).resolve().parents[2]
CONTRACT_PATH = ROOT / "boards" / "idea0002-full-v1.generated.json"

# Fixed 68000 work RAM layout inside genesis.work_ram_64k (0x100000..0x10FFFF)
RAM_BASE = 0x100000
ADDR_STATE_MAGIC = RAM_BASE + 0x0000
ADDR_PLAYER_POS = RAM_BASE + 0x0004
ADDR_VIEWLEAF = RAM_BASE + 0x0008
ADDR_OLDVIEWLEAF = RAM_BASE + 0x000C
ADDR_VISFRAMECOUNT = RAM_BASE + 0x0010
ADDR_SURFACE_MASK = RAM_BASE + 0x0014
ADDR_GATE_TRIGGERED = RAM_BASE + 0x0018
ADDR_SPC_ACK_BYTE = RAM_BASE + 0x001C
ADDR_LAST_INPUT_CMD = RAM_BASE + 0x0020
ADDR_INPUT_CONSUMED = RAM_BASE + 0x0024
ADDR_REUSE_COUNT = RAM_BASE + 0x0028
ADDR_SELFTEST_FLAGS = RAM_BASE + 0x002C
ADDR_PVS_OUT = RAM_BASE + 0x0040
ADDR_PVS_SCRATCH = RAM_BASE + 0x0044
ADDR_PVS_GUARDED = RAM_BASE + 0x0048  # 4B 0xAA canary | 4B 0xCC out | 4B 0x55 canary
ADDR_NODE_VISFRAME = RAM_BASE + 0x0080  # 36 x uint16
ADDR_NODE_PARENT = RAM_BASE + 0x0100    # 36 x int16

# Dreamcast 16 MiB SDRAM Bank 1 payload (mapped at 68000 0x200000 when bank reg 0x400010 == 1)
XFER_BASE = 0x200000
DC_BANK1_PHYS_OFFSET = 0x10000
ADDR_PVS_AREA_A = XFER_BASE + 0x0000     # 05 00 02 80 (len 4)
ADDR_PVS_AREA_B = XFER_BASE + 0x0010     # 02 00 03    (len 3)
ADDR_PVS_MAL_TRUNC = XFER_BASE + 0x0020  # 05 00       (len 2)
ADDR_PVS_MAL_ZERO = XFER_BASE + 0x0028   # 00 00       (len 2)
ADDR_PVS_MAL_OVER = XFER_BASE + 0x0030   # 00 05       (len 2)


def emit_vdp_set_vram_write(a: Asm68k, vdp_ctrl: int, vram_addr: int):
    cmd = 0x40000000 | ((vram_addr & 0x3FFF) << 16) | ((vram_addr >> 14) & 3)
    a.move_l_imm_abs(cmd, vdp_ctrl)


def emit_vdp_set_cram_write(a: Asm68k, vdp_ctrl: int, cram_addr: int):
    cmd = 0xC0000000 | ((cram_addr & 0x7F) << 16)
    a.move_l_imm_abs(cmd, vdp_ctrl)


def emit_vdp_fill_rect(a: Asm68k, vdp_ctrl: int, vdp_data: int, row_start: int, row_end: int,
                       col_start: int, col_end: int, tile_dn: int, tag: str):
    """Fill Plane A (base 0xC000, stride 64 cells = 128 bytes/row) rectangle with tile word in D<tile_dn>."""
    for r in range(row_start, row_end + 1):
        vram_addr = 0xC000 + (r * 64 + col_start) * 2
        emit_vdp_set_vram_write(a, vdp_ctrl, vram_addr)
        count = col_end - col_start
        a.moveq(count, 6)
        lbl = f"vdp_fill_{tag}_{r}"
        a.label(lbl)
        a.move_w_dn_abs(tile_dn, vdp_data)
        a.dbra(6, lbl)


def build_m68k_sluice(abi):
    vdp_data = abi["m68k_vdp_data_addr"]
    vdp_ctrl = abi["m68k_vdp_ctrl_addr"]
    spc_p0 = abi["m68k_spc_port_addrs"][0]
    in_data = abi["m68k_input_data_addr"]
    in_stat = abi["m68k_input_status_addr"]
    in_ack = abi["m68k_input_ack_addr"]
    bank_reg = abi["m68k_xfer_bank_reg"]

    a = Asm68k(abi["m68k_boot_rom_base"], abi["m68k_boot_rom_size"])
    a.reset_vectors(RAM_BASE + abi["m68k_work_ram_size"] - 4, "reset_entry")

    # =========================================================================
    # Subroutine: Quake_DecompressVis_Checked
    # Direct 68000 translation of ports/quake-idea0002/pvs_worker.c:quake_decompress_vis
    # Inputs:  A0 = compressed_in (0 -> null vis), D0 = in_len, A1 = dst_out (4 bytes),
    #          A2 = scratch (4 bytes)
    # Outputs: D7 = 0 (PVS_OK) or negative error code (-3 trunc, -4 zero run, -5 overlong).
    # Atomic:  dst_out (A1) is NOT written unless full 4-byte row validates!
    # =========================================================================
    a.label("Quake_DecompressVis_Checked")
    a.move_l_an_dn(0, 1)
    a.tst_l(1)
    a.bcc("bne", "pvs_has_input")
    # Null visibility pointer -> emit 0xFF 0xFF 0xFF 0xFF (leaves 1..32 all visible)
    a.moveq(3, 2)
    a.label("pvs_null_loop")
    a.move_b_imm_postinc(0xFF, 1)
    a.dbra(2, "pvs_null_loop")
    a.moveq(0, 7)
    a.rts()

    a.label("pvs_has_input")
    a.movea_l_dn(2, 3)       # Save scratch start? No, use A3 = scratch write cursor
    a.move_l_an_dn(2, 6)     # D6 = scratch base
    a.movea_l_dn(6, 3)       # A3 = scratch cursor
    a.clr_l(1)               # D1 = ip (input index)
    a.clr_l(2)               # D2 = op (output byte count, target = 4)
    a.label("pvs_loop")
    a.cmpi_l(4, 2)
    a.bcc("bge", "pvs_commit")
    a.cmp_l(0, 1)            # ip >= in_len? (D1 - D0)
    a.bcc("bge", "pvs_err_trunc")
    a.clr_l(3)
    a.move_b_postinc_dn(0, 3)  # D3 = *in++
    a.addq_l(1, 1)             # ip++
    a.tst_b(3)
    a.bcc("beq", "pvs_zero_run")
    a.move_b_dn_postinc(3, 3)  # *scratch++ = b
    a.addq_l(1, 2)             # op++
    a.bcc("bra", "pvs_loop")

    a.label("pvs_zero_run")
    a.cmp_l(0, 1)            # ip >= in_len? (truncated 00 without count byte)
    a.bcc("bge", "pvs_err_trunc")
    a.clr_l(4)
    a.move_b_postinc_dn(0, 4)  # D4 = c = *in++
    a.addq_l(1, 1)             # ip++
    a.tst_b(4)
    a.bcc("beq", "pvs_err_zero")  # c == 0 forbidden!
    # Check op + c > 4
    a.move_l_dn_dn(2, 5)
    a.add_l(4, 5)
    a.cmpi_l(4, 5)
    a.bcc("bgt", "pvs_err_overlong")
    a.label("pvs_emit_zero")
    a.move_b_imm_postinc(0x00, 3)
    a.addq_l(1, 2)
    a.subq_l(1, 4)
    a.bcc("bne", "pvs_emit_zero")
    a.bcc("bra", "pvs_loop")

    a.label("pvs_commit")
    a.movea_l_dn(6, 3)       # reset A3 = scratch base
    a.moveq(3, 5)
    a.label("pvs_copy_loop")
    a.move_b_postinc_dn(3, 4)
    a.move_b_dn_postinc(4, 1)
    a.dbra(5, "pvs_copy_loop")
    a.moveq(0, 7)
    a.rts()

    a.label("pvs_err_trunc")
    a.moveq(-3, 7)
    a.rts()

    a.label("pvs_err_zero")
    a.moveq(-4, 7)
    a.rts()

    a.label("pvs_err_overlong")
    a.moveq(-5, 7)
    a.rts()

    # =========================================================================
    # Subroutine: Quake_R_MarkLeaves
    # Direct 68000 translation of WinQuake/r_main.c:R_MarkLeaves
    # Reads ADDR_VIEWLEAF, compares with ADDR_OLDVIEWLEAF (reusing visframe if equal),
    # selects compressed PVS row from Dreamcast SDRAM Bank 1 (0x200000 / 0x200010),
    # calls Quake_DecompressVis_Checked, marks visible leaves 1..32 and BSP ancestors
    # in ADDR_NODE_VISFRAME[], and builds ADDR_SURFACE_MASK from marked leaves!
    # =========================================================================
    a.label("Quake_R_MarkLeaves")
    a.move_l_abs_dn(ADDR_VIEWLEAF, 0)
    a.move_l_abs_dn(ADDR_OLDVIEWLEAF, 1)
    a.cmp_l(1, 0)
    a.bcc("bne", "mark_do_refresh")
    # Reuse cached visframe without incrementing VISFRAMECOUNT!
    a.move_l_abs_dn(ADDR_REUSE_COUNT, 2)
    a.addq_l(1, 2)
    a.move_l_dn_abs(2, ADDR_REUSE_COUNT)
    a.rts()

    a.label("mark_do_refresh")
    # Select Dreamcast SDRAM Bank 1 (holds live compressed PVS rows)
    a.move_w_imm_abs(1, bank_reg)
    a.cmpi_l(2, 0)
    a.bcc("beq", "mark_sel_area_b")
    # Area A (viewleaf == 1)
    a.movea_l_imm(ADDR_PVS_AREA_A, 0)
    a.moveq(4, 0)
    a.bcc("bra", "mark_run_decomp")
    a.label("mark_sel_area_b")
    a.movea_l_imm(ADDR_PVS_AREA_B, 0)
    a.moveq(3, 0)

    a.label("mark_run_decomp")
    a.movea_l_imm(ADDR_PVS_OUT, 1)
    a.movea_l_imm(ADDR_PVS_SCRATCH, 2)
    a.bsr("Quake_DecompressVis_Checked")
    a.tst_l(7)
    a.bcc("bne", "mark_done")

    # Increment r_visframecount and update r_oldviewleaf = r_viewleaf
    a.move_l_abs_dn(ADDR_VISFRAMECOUNT, 5)
    a.addq_l(1, 5)
    a.move_l_dn_abs(5, ADDR_VISFRAMECOUNT)
    a.move_l_abs_dn(ADDR_VIEWLEAF, 0)
    a.move_l_dn_abs(0, ADDR_OLDVIEWLEAF)

    # Loop i = 0..31: if (vis[i>>3] & (1 << (i&7))) walk leaf (i+1) up parent chain!
    a.movea_l_imm(ADDR_PVS_OUT, 4)
    a.movea_l_imm(ADDR_NODE_VISFRAME, 5)
    a.movea_l_imm(ADDR_NODE_PARENT, 6)
    a.clr_l(0)  # D0 = i (0..31)
    a.label("mark_leaf_loop")
    a.move_l_dn_dn(0, 1)
    a.lsr_l(3, 1)                # D1 = i >> 3
    a.clr_l(2)
    a.move_b_idx_dn(4, 1, 2)     # D2 = vis[i >> 3]
    a.move_l_dn_dn(0, 3)
    a.andi_l(7, 3)               # D3 = i & 7
    a.btst_dn(3, 2)
    a.bcc("beq", "mark_next_leaf")
    # Walk node idx = i + 1 up parent chain until idx < 0 or node.visframe == visframecount
    a.move_l_dn_dn(0, 4)
    a.addq_l(1, 4)               # D4 = node idx = i + 1
    a.label("mark_parent_walk")
    a.tst_w(4)
    a.bcc("bmi", "mark_next_leaf")
    a.move_l_dn_dn(4, 6)
    a.lsl_l(1, 6)                # byte offset = idx * 2
    a.move_w_idx_dn(5, 6, 7)     # D7 = NODE_VISFRAME[idx]
    a.cmp_w(5, 7)                # already == visframecount (D5)?
    a.bcc("beq", "mark_next_leaf")
    a.move_w_dn_idx(5, 5, 6)     # NODE_VISFRAME[idx] = visframecount
    a.move_w_idx_dn(6, 6, 4)     # D4 = NODE_PARENT[idx]
    a.bcc("bra", "mark_parent_walk")

    a.label("mark_next_leaf")
    a.addq_l(1, 0)
    a.cmpi_l(32, 0)
    a.bcc("blt", "mark_leaf_loop")

    # Build visible surface worklist (ADDR_SURFACE_MASK) from marked leaves at current visframecount (D5):
    # bit0 = Leaf 1 (offset 2), bit1 = Leaf 3 (offset 6), bit2 = Leaf 32 (offset 64), bit3 = Leaf 2 (offset 4)
    a.clr_l(0)  # D0 = surface_mask
    a.move_w_abs_dn(ADDR_NODE_VISFRAME + 1 * 2, 1)
    a.cmp_w(5, 1)
    a.bcc("bne", "chk_leaf3")
    a.addi_l(1, 0)
    a.label("chk_leaf3")
    a.move_w_abs_dn(ADDR_NODE_VISFRAME + 3 * 2, 1)
    a.cmp_w(5, 1)
    a.bcc("bne", "chk_leaf32")
    a.addi_l(2, 0)
    a.label("chk_leaf32")
    a.move_w_abs_dn(ADDR_NODE_VISFRAME + 32 * 2, 1)
    a.cmp_w(5, 1)
    a.bcc("bne", "chk_leaf2")
    a.addi_l(4, 0)
    a.label("chk_leaf2")
    a.move_w_abs_dn(ADDR_NODE_VISFRAME + 2 * 2, 1)
    a.cmp_w(5, 1)
    a.bcc("bne", "store_surf")
    a.addi_l(8, 0)
    a.label("store_surf")
    a.move_l_dn_abs(0, ADDR_SURFACE_MASK)

    a.label("mark_done")
    a.rts()

    # =========================================================================
    # Subroutine: VDP_Render_Worklist
    # Renders each visible surface bit in ADDR_SURFACE_MASK to its dedicated
    # Plane A tile region on the Genesis 315-5313 VDP!
    # =========================================================================
    a.label("VDP_Render_Worklist")
    a.move_l_abs_dn(ADDR_SURFACE_MASK, 0)

    # Leaf 1 region (rows 2..5, cols 2..11): tile 1 if bit0 else 0
    a.moveq(0, 1)
    a.moveq(0, 2)
    a.btst_dn(2, 0)
    a.bcc("beq", "r_l1_go")
    a.moveq(1, 1)
    a.label("r_l1_go")
    emit_vdp_fill_rect(a, vdp_ctrl, vdp_data, 2, 5, 2, 11, 1, "l1")

    # Leaf 3 UNIQUE pillar region (rows 8..13, cols 4..13): tile 2 if bit1 else 0
    a.moveq(0, 1)
    a.moveq(1, 2)
    a.btst_dn(2, 0)
    a.bcc("beq", "r_l3_go")
    a.moveq(2, 1)
    a.label("r_l3_go")
    emit_vdp_fill_rect(a, vdp_ctrl, vdp_data, 8, 13, 4, 13, 1, "l3")

    # Leaf 32 far wall region (rows 8..13, cols 24..33): tile 3 if bit2 else 0
    a.moveq(0, 1)
    a.moveq(2, 2)
    a.btst_dn(2, 0)
    a.bcc("beq", "r_l32_go")
    a.moveq(3, 1)
    a.label("r_l32_go")
    emit_vdp_fill_rect(a, vdp_ctrl, vdp_data, 8, 13, 24, 33, 1, "l32")

    # Leaf 2 Area B rising gate region (rows 16..23, cols 12..27): tile 4 if bit3 else 0
    a.moveq(0, 1)
    a.moveq(3, 2)
    a.btst_dn(2, 0)
    a.bcc("beq", "r_l2_go")
    a.moveq(4, 1)
    a.label("r_l2_go")
    emit_vdp_fill_rect(a, vdp_ctrl, vdp_data, 16, 23, 12, 27, 1, "l2")
    a.rts()

    # =========================================================================
    # Main Reset Entry Point
    # =========================================================================
    a.label("reset_entry")
    # 1. Initialize BSP parent tree in work RAM:
    #    Root = 33 (parent -1), Area A subtree = 34 (parent 33), Area B subtree = 35 (parent 33)
    #    All leaves 0..32 default parent = 34, Leaf 2 parent = 35
    a.movea_l_imm(ADDR_NODE_PARENT, 0)
    a.moveq(32, 1)
    a.label("init_parents")
    a.move_w_imm_abs(34, ADDR_NODE_PARENT)  # overwritten below cleanly via indexed store
    a.moveq(34, 2)
    a.move_w_dn_postinc(2, 0)
    a.dbra(1, "init_parents")
    a.move_w_imm_abs(35, ADDR_NODE_PARENT + 2 * 2)      # Leaf 2 -> Area B subtree (35)
    a.move_w_imm_abs(0xFFFF, ADDR_NODE_PARENT + 33 * 2) # Root 33 -> -1
    a.move_w_imm_abs(33, ADDR_NODE_PARENT + 34 * 2)     # Area A subtree -> Root
    a.move_w_imm_abs(33, ADDR_NODE_PARENT + 35 * 2)     # Area B subtree -> Root
    a.move_l_imm_abs(0xFFFFFFFF, ADDR_OLDVIEWLEAF)
    a.move_l_imm_abs(1, ADDR_VIEWLEAF)

    # 2. Startup PVS self-test: malformed rows (05 00, 00 00, 00 05) into guarded buffer + null vis
    a.move_w_imm_abs(1, bank_reg)
    a.move_l_imm_abs(0xAAAAAAAA, ADDR_PVS_GUARDED + 0)
    a.move_l_imm_abs(0xCCCCCCCC, ADDR_PVS_GUARDED + 4)
    a.move_l_imm_abs(0x55555555, ADDR_PVS_GUARDED + 8)
    a.move_l_imm_abs(0, ADDR_SELFTEST_FLAGS)

    # Malformed 1: truncated 05 00 -> expect D7 == -3
    a.movea_l_imm(ADDR_PVS_MAL_TRUNC, 0)
    a.moveq(2, 0)
    a.movea_l_imm(ADDR_PVS_GUARDED + 4, 1)
    a.movea_l_imm(ADDR_PVS_SCRATCH, 2)
    a.bsr("Quake_DecompressVis_Checked")
    a.cmpi_l(-3 & 0xFFFFFFFF, 7)
    a.bcc("bne", "st_mal2")
    a.move_l_abs_dn(ADDR_SELFTEST_FLAGS, 1)
    a.addi_l(1, 1)
    a.move_l_dn_abs(1, ADDR_SELFTEST_FLAGS)

    # Malformed 2: zero-run 00 00 -> expect D7 == -4
    a.label("st_mal2")
    a.movea_l_imm(ADDR_PVS_MAL_ZERO, 0)
    a.moveq(2, 0)
    a.movea_l_imm(ADDR_PVS_GUARDED + 4, 1)
    a.movea_l_imm(ADDR_PVS_SCRATCH, 2)
    a.bsr("Quake_DecompressVis_Checked")
    a.cmpi_l(-4 & 0xFFFFFFFF, 7)
    a.bcc("bne", "st_mal3")
    a.move_l_abs_dn(ADDR_SELFTEST_FLAGS, 1)
    a.addi_l(2, 1)
    a.move_l_dn_abs(1, ADDR_SELFTEST_FLAGS)

    # Malformed 3: overlong 00 05 -> expect D7 == -5
    a.label("st_mal3")
    a.movea_l_imm(ADDR_PVS_MAL_OVER, 0)
    a.moveq(2, 0)
    a.movea_l_imm(ADDR_PVS_GUARDED + 4, 1)
    a.movea_l_imm(ADDR_PVS_SCRATCH, 2)
    a.bsr("Quake_DecompressVis_Checked")
    a.cmpi_l(-5 & 0xFFFFFFFF, 7)
    a.bcc("bne", "st_null")
    a.move_l_abs_dn(ADDR_SELFTEST_FLAGS, 1)
    a.addi_l(4, 1)
    a.move_l_dn_abs(1, ADDR_SELFTEST_FLAGS)

    # Null visibility pointer -> expect 0xFFFFFFFF written to ADDR_PVS_OUT
    a.label("st_null")
    a.movea_l_imm(0, 0)
    a.moveq(0, 0)
    a.movea_l_imm(ADDR_PVS_OUT, 1)
    a.movea_l_imm(ADDR_PVS_SCRATCH, 2)
    a.bsr("Quake_DecompressVis_Checked")
    a.move_l_abs_dn(ADDR_PVS_OUT, 1)
    a.cmpi_l(0xFFFFFFFF, 1)
    a.bcc("bne", "st_done")
    a.move_l_abs_dn(ADDR_SELFTEST_FLAGS, 1)
    a.addi_l(8, 1)
    a.move_l_dn_abs(1, ADDR_SELFTEST_FLAGS)

    a.label("st_done")

    # 3. Initialize Genesis 315-5313 VDP registers, CRAM palette, and 4bpp tiles 0..4
    a.move_w_imm_abs(0x8230, vdp_ctrl)  # Reg 2: Plane A base = 0xC000
    a.move_w_imm_abs(0x8700, vdp_ctrl)  # Reg 7: BG color = 0
    a.move_w_imm_abs(0x8F02, vdp_ctrl)  # Reg 15: auto-increment = 2

    # CRAM colors 0..4 (9-bit BGR: 0000 BBB0 GGG0 RRR0)
    emit_vdp_set_cram_write(a, vdp_ctrl, 0)
    for col in (0x0000, 0x0422, 0x00EE, 0x0E40, 0x02E2):
        a.move_w_imm_abs(col, vdp_data)

    # VRAM solid 8x8 4bpp tiles 0..4 (each tile = 32 bytes = 8 longwords)
    emit_vdp_set_vram_write(a, vdp_ctrl, 0)
    for tile_idx in range(5):
        nibble = tile_idx & 0xF
        word = (nibble << 12) | (nibble << 8) | (nibble << 4) | nibble
        longw = (word << 16) | word
        for _ in range(8):
            a.move_l_imm_abs(longw, vdp_data)

    # 4. Frame 0 (Area A): run Quake_R_MarkLeaves + repeated frame reuse check + VDP render!
    a.bsr("Quake_R_MarkLeaves")  # visframecount 0 -> 1
    a.bsr("Quake_R_MarkLeaves")  # unchanged viewleaf == 1 -> reuse! REUSE_COUNT -> 1, visframe stays 1!
    a.bsr("VDP_Render_Worklist")
    a.move_l_imm_abs(0x534C5549, ADDR_STATE_MAGIC)  # "SLUI"

    # 5. Live cooperation loop: poll Atari 2600 6507 handshake latch (0x400001/3/5)!
    a.label("main_loop")
    a.move_b_abs_dn(in_stat, 0)
    a.andi_b(0x01, 0)
    a.bcc("beq", "main_loop")

    # Consume movement byte from Atari 2600 6507 & acknowledge!
    a.clr_l(1)
    a.move_b_abs_dn(in_data, 1)
    a.move_b_imm_abs(0x01, in_ack)
    a.move_l_dn_abs(1, ADDR_LAST_INPUT_CMD)
    a.move_l_abs_dn(ADDR_INPUT_CONSUMED, 2)
    a.addq_l(1, 2)
    a.move_l_dn_abs(2, ADDR_INPUT_CONSUMED)

    # Bit 4 (0x10) = Forward -> move to Area B (viewleaf=2), trigger gate & SNES SPC700 audio!
    a.cmpi_b(0x10, 1)
    a.bcc("beq", "move_area_b")
    # Bit 5 (0x20) = Back -> revisit Area A (viewleaf=1)!
    a.cmpi_b(0x20, 1)
    a.bcc("beq", "move_area_a")
    a.bcc("bra", "main_loop")

    a.label("move_area_b")
    a.move_l_imm_abs(1, ADDR_PLAYER_POS)
    a.move_l_imm_abs(2, ADDR_VIEWLEAF)
    a.bsr("Quake_R_MarkLeaves")
    a.bsr("VDP_Render_Worklist")
    # Trigger gate & dispatch sound command 0x5A to SNES SPC700 across odd byte lane 0x300001!
    a.move_l_imm_abs(1, ADDR_GATE_TRIGGERED)
    a.move_b_imm_abs(0x5A, spc_p0)
    a.label("wait_spc_ack")
    a.clr_l(2)
    a.move_b_abs_dn(spc_p0, 2)
    a.cmpi_b(0xA5, 2)
    a.bcc("bne", "wait_spc_ack")
    a.move_l_dn_abs(2, ADDR_SPC_ACK_BYTE)
    a.bcc("bra", "main_loop")

    a.label("move_area_a")
    a.move_l_imm_abs(0, ADDR_PLAYER_POS)
    a.move_l_imm_abs(1, ADDR_VIEWLEAF)
    a.bsr("Quake_R_MarkLeaves")
    a.bsr("VDP_Render_Worklist")
    a.bcc("bra", "main_loop")

    return a


def build_a2600_sluice(abi):
    """Atari 2600 6507 guest: RIOT SWCHA sampling, RIOT RAM state/seq, cartridge latch, TIA HUD & TIA ratchet audio."""
    latch_data = abi["a2600_latch_data_addr"]
    latch_stat = abi["a2600_latch_status_addr"]
    swcha = abi["a2600_riot_swcha_addr"]

    p = Asm6502(abi["a2600_rom_base"], 0x1000)
    p.label("reset")
    p.sei()
    p.cld()
    p.ldx_imm(0xFF)
    p.txs()
    # Initialize RIOT RAM ($80=prev SWCHA, $81=seq, $82=area_flag: 0=A, 1=B)
    p.lda_imm(0xFF)
    p.sta_zp(0x80)
    p.lda_imm(0x00)
    p.sta_zp(0x81)
    p.sta_zp(0x82)
    # Initialize TIA audio (poly9 metallic ratchet mode AUDC0=$08, pitch AUDF0=$07, initially silent AUDV0=0)
    p.lda_imm(0x08)
    p.sta_zp(0x15)  # AUDC0
    p.lda_imm(0x07)
    p.sta_zp(0x17)  # AUDF0
    p.lda_imm(0x00)
    p.sta_zp(0x19)  # AUDV0 = 0 (silent in Area A)
    # Render initial Area A TIA HUD (16 timed WSYNC scanlines)
    p.jmp("render_hud")

    p.label("poll_loop")
    p.lda_abs(swcha)
    p.cmp_zp(0x80)
    p.beq("poll_loop")
    p.sta_zp(0x80)
    p.eor_imm(0xFF)  # active-high pressed bits
    p.cmp_imm(0x00)
    p.beq("poll_loop")  # release to neutral -> wait for next press
    p.sta_zp(0x83)   # save movement byte in RIOT RAM
    p.inc_zp(0x81)   # increment sequence counter in RIOT RAM
    # Wait until cartridge-side output latch is ready (status == 0)
    p.label("wait_latch")
    p.lda_abs(latch_stat)
    p.bne("wait_latch")
    p.lda_zp(0x83)
    p.sta_abs(latch_data)  # send movement packet to Genesis 68000!
    # Update local Area flag + TIA metallic ratchet audio!
    p.cmp_imm(0x10)
    p.bne("check_back")
    p.lda_imm(0x01)
    p.sta_zp(0x82)   # Area B active
    p.lda_imm(0x0B)
    p.sta_zp(0x19)   # AUDV0 = 11 -> audible TIA metallic ratchet layer!
    p.jmp("render_hud")

    p.label("check_back")
    p.cmp_imm(0x20)
    p.bne("poll_loop")
    p.lda_imm(0x00)
    p.sta_zp(0x82)   # Back to Area A
    p.sta_zp(0x19)   # AUDV0 = 0 -> silence ratchet
    # Fall through to render_hud

    p.label("render_hud")
    # Timed TIA scanlines (16 lines via WSYNC $02)
    p.lda_imm(0x02)
    p.sta_zp(0x00)   # VSYNC strobe resets scanline counter to 0
    p.lda_imm(0x00)
    p.sta_zp(0x00)
    p.lda_zp(0x82)
    p.bne("hud_area_b")
    # Area A gauge: blue background, white partial bar
    p.lda_imm(0x82)
    p.sta_zp(0x09)   # COLUBK
    p.lda_imm(0x0E)
    p.sta_zp(0x08)   # COLUPF
    p.lda_imm(0xF0)
    p.sta_zp(0x0D)   # PF0
    p.lda_imm(0xF0)
    p.sta_zp(0x0E)   # PF1
    p.lda_imm(0x00)
    p.sta_zp(0x0F)   # PF2
    p.jmp("hud_lines")

    p.label("hud_area_b")
    # Area B gate-active gauge: amber-red background, bright green full bar
    p.lda_imm(0x34)
    p.sta_zp(0x09)   # COLUBK
    p.lda_imm(0xCE)
    p.sta_zp(0x08)   # COLUPF
    p.lda_imm(0xF0)
    p.sta_zp(0x0D)   # PF0
    p.lda_imm(0xFF)
    p.sta_zp(0x0E)   # PF1
    p.lda_imm(0xFF)
    p.sta_zp(0x0F)   # PF2

    p.label("hud_lines")
    p.ldx_imm(16)
    p.label("hud_line_loop")
    p.sta_zp(0x02)   # WSYNC -> latches one real timed TIA scanline!
    p.dex()
    p.bne("hud_line_loop")
    p.jmp("poll_loop")

    return p


def build_spc700_sluice(abi):
    """SNES SPC700 + S-DSP driver: polls CPUIO0 for gate trigger 0x5A, keys on BRR gate-impact with ARAM echo, acks 0xA5."""
    s = AsmSpc700(abi["spc700_driver_entry"])
    s.label("entry")
    s.clrp()
    s.mov_x_imm(0xEF)
    s.mov_sp_x()
    # Configure S-DSP main vol, source directory (page 0x04), echo ring (ESA=0x40, EDL=2), Voice 0
    s.write_dsp(0x0C, 0x7F)  # MVOLL
    s.write_dsp(0x1C, 0x7F)  # MVOLR
    s.write_dsp(0x5D, 0x04)  # DIR = 0x0400
    s.write_dsp(0x6D, 0x40)  # ESA = 0x4000 (echo buffer in ARAM)
    s.write_dsp(0x7D, 0x02)  # EDL = 2 (4 KiB echo delay)
    s.write_dsp(0x0D, 0x38)  # EFB = feedback
    s.write_dsp(0x2C, 0x30)  # EVOLL
    s.write_dsp(0x3C, 0x30)  # EVOLR
    s.write_dsp(0x4D, 0x01)  # EON = Voice 0 echo enabled
    s.write_dsp(0x00, 0x7F)  # V0 VOLL
    s.write_dsp(0x01, 0x7F)  # V0 VOLR
    s.write_dsp(0x02, 0x00)  # V0 PITCHL
    s.write_dsp(0x03, 0x0C)  # V0 PITCHH (deep metallic gate impact pitch)
    s.write_dsp(0x04, 0x00)  # V0 SRCN = 0
    s.label("poll_host")
    s.mov_a_dp(0xF4)         # read host_to_spc[0]
    s.cmp_a_imm(0x5A)
    s.bne("poll_host")
    s.write_dsp(0x4C, 0x01)  # KON Voice 0!
    s.mov_a_imm(0xA5)
    s.mov_dp_a(0xF4)         # write spc_to_host[0] = 0xA5 acknowledgement!
    s.label("idle")
    s.bra("idle")

    # Original gate-impact BRR waveform (low resonant fundamental + metallic harmonic)
    wave = [
        int(18000 * math.sin(2.0 * math.pi * i / 32.0) + 6000 * math.sin(2.0 * math.pi * i * 3.0 / 32.0))
        for i in range(128)
    ]
    brr = encode_brr_waveform(wave, loop=True)
    return s, brr


def build_dc_pvs_bank_payload():
    """64 KiB Bank 1 payload for dreamcast.main_ram_16m containing the exact Quake PVS fixture rows."""
    buf = bytearray(0x100)
    buf[0x00:0x04] = bytes([0x05, 0x00, 0x02, 0x80])  # Area A (leaves 1, 3, 32)
    buf[0x10:0x13] = bytes([0x02, 0x00, 0x03])        # Area B (leaf 2)
    buf[0x20:0x22] = bytes([0x05, 0x00])              # Malformed: truncated zero run
    buf[0x28:0x2A] = bytes([0x00, 0x00])              # Malformed: zero-length run
    buf[0x30:0x32] = bytes([0x00, 0x05])              # Malformed: overlong expansion
    return bytes(buf)


def build_all(out_dir: Path, contract_path: Path = CONTRACT_PATH):
    contract = json.loads(contract_path.read_text(encoding="utf-8"))
    abi = contract["guest_abi"]
    lock_hash = contract["board_lock_sha256"]
    out_dir.mkdir(parents=True, exist_ok=True)

    m68k_asm = build_m68k_sluice(abi)
    m68k_bin = m68k_asm.link()
    a2600_asm = build_a2600_sluice(abi)
    a2600_bin = a2600_asm.link("reset")
    spc_asm, brr = build_spc700_sluice(abi)
    spc_bin = spc_asm.link_aram("entry", brr_blocks=brr)
    dc_pvs_bin = build_dc_pvs_bank_payload()

    (out_dir / "m68k_sluice.bin").write_bytes(m68k_bin)
    (out_dir / "m68k_sluice.disasm.txt").write_text(m68k_asm.disassembly_text(), encoding="utf-8")
    (out_dir / "a2600_sluice.bin").write_bytes(a2600_bin)
    (out_dir / "spc700_sluice.bin").write_bytes(spc_bin)
    (out_dir / "dc_pvs_bank1.bin").write_bytes(dc_pvs_bin)

    # Linker map & symbol table
    sym_map = {
        "board_id": contract["board_id"],
        "board_lock_sha256": lock_hash,
        "upstream_quake_commit": "bf4ac424ce754894ac8f1dae6a3981954bc9852d",
        "m68k_symbols": {k: f"0x{v:06X}" for k, v in sorted(m68k_asm.labels.items())},
        "a2600_symbols": {k: f"0x{v:04X}" for k, v in sorted(a2600_asm.labels.items())},
        "spc700_symbols": {k: f"0x{v:04X}" for k, v in sorted(spc_asm.labels.items())},
        "ram_layout": {
            "STATE_MAGIC": f"0x{ADDR_STATE_MAGIC:06X}",
            "PLAYER_POS": f"0x{ADDR_PLAYER_POS:06X}",
            "VIEWLEAF": f"0x{ADDR_VIEWLEAF:06X}",
            "OLDVIEWLEAF": f"0x{ADDR_OLDVIEWLEAF:06X}",
            "VISFRAMECOUNT": f"0x{ADDR_VISFRAMECOUNT:06X}",
            "SURFACE_MASK": f"0x{ADDR_SURFACE_MASK:06X}",
            "GATE_TRIGGERED": f"0x{ADDR_GATE_TRIGGERED:06X}",
            "SPC_ACK_BYTE": f"0x{ADDR_SPC_ACK_BYTE:06X}",
            "SELFTEST_FLAGS": f"0x{ADDR_SELFTEST_FLAGS:06X}",
            "PVS_OUT": f"0x{ADDR_PVS_OUT:06X}",
            "PVS_GUARDED": f"0x{ADDR_PVS_GUARDED:06X}",
            "NODE_VISFRAME": f"0x{ADDR_NODE_VISFRAME:06X}",
        },
        "image_sha256": {
            "m68k_sluice.bin": hashlib.sha256(m68k_bin).hexdigest(),
            "a2600_sluice.bin": hashlib.sha256(a2600_bin).hexdigest(),
            "spc700_sluice.bin": hashlib.sha256(spc_bin).hexdigest(),
            "dc_pvs_bank1.bin": hashlib.sha256(dc_pvs_bin).hexdigest(),
        },
    }
    (out_dir / "sluice.map.json").write_text(json.dumps(sym_map, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    # BootHush custom board image manifest
    manifest = {
        "board_lock_sha256": lock_hash,
        "images": [
            {"target_id": "genesis.boot_rom_128k", "path": "m68k_sluice.bin", "offset": 0},
            {"target_id": "atari2600.boot_rom_4k", "path": "a2600_sluice.bin", "offset": 0},
            {"target_id": "snes.aram_64k", "path": "spc700_sluice.bin", "offset": 0, "entry_pc": abi["spc700_driver_entry"]},
            {"target_id": "dreamcast.main_ram_16m", "path": "dc_pvs_bank1.bin", "offset": DC_BANK1_PHYS_OFFSET},
        ],
    }
    (out_dir / "images.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return sym_map


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--output", required=True, type=Path)
    p.add_argument("--contract", default=CONTRACT_PATH, type=Path)
    a = p.parse_args()
    sym = build_all(a.output, a.contract)
    print(json.dumps({"status": "built", "output": str(a.output), "lock_sha256": sym["board_lock_sha256"],
                      "m68k_entry": sym["m68k_symbols"]["reset_entry"],
                      "pvs_fn": sym["m68k_symbols"]["Quake_DecompressVis_Checked"],
                      "mark_fn": sym["m68k_symbols"]["Quake_R_MarkLeaves"]}))


if __name__ == "__main__":
    main()
