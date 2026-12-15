#!/usr/bin/env python3
"""Render a live 3-second 13-CPU / 10-Sound-Chip animated MP4 demo of ClasSICK Quake 'The Sluice v3'."""
import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
PORTS = ROOT / "ports" / "quake-idea0002"
sys.path.insert(0, str(PORTS))

from build_classick_wad import build_wad
from build_sluice_guest import (
    ADDR_GATE_TRIGGERED,
    ADDR_INPUT_CONSUMED,
    ADDR_LAST_INPUT_CMD,
    ADDR_NODE_PARENT,
    ADDR_NODE_VISFRAME,
    ADDR_OLDVIEWLEAF,
    ADDR_PLAYER_POS,
    ADDR_PVS_AREA_A,
    ADDR_PVS_AREA_B,
    ADDR_PVS_OUT,
    ADDR_PVS_SCRATCH,
    ADDR_REUSE_COUNT,
    ADDR_SPC_ACK_BYTE,
    ADDR_STATE_MAGIC,
    ADDR_SURFACE_MASK,
    ADDR_VIEWLEAF,
    ADDR_VISFRAMECOUNT,
    RAM_BASE,
    XFER_BASE,
    build_a2600_sluice,
    build_spc700_sluice,
    emit_vdp_set_cram_write,
    emit_vdp_set_vram_write,
)
from build_sluice_v2_guest import (
    ADDR_FACE_FILEPOS,
    ADDR_NES_ACK_BYTE,
    ADDR_PAL_LUT,
    ADDR_SH4_RELEASED,
    ADDR_WAD_FACES_LOADED,
    ADDR_Z80_ACK_BYTE,
    DEFAULT_WAD_PATH,
    GENESIS_HUD_PALETTE_RGB,
    SH4_MAILBOX_BASE,
    SH4_RECIP_TABLE,
    SH4_RENDER_STATE,
    SH4_SDRAM_BASE,
    SH4_TMU0_ADDR,
    SH4_VRAM_BASE,
    SH4_WAD_BASE,
    build_nes_sound_driver,
    build_pal256_to_cram4_lut,
    build_z80_sound_driver,
    emit_le32_read,
    rgb_to_genesis_cram,
)
from build_sluice_v3_guest import (
    ADDR_V3_ACKS_BASE,
    CONTRACT_V3_PATH,
    build_32x_sh2_worker,
    build_atari5200_6502c_worker,
    build_gb_lr35902_worker,
    build_n64_vr4300_worker,
    build_ps1_r3000a_worker,
    build_saturn_sh2_worker,
    build_sms_z80_worker,
)
from guest_asm import Asm68k, AsmSh4

SH4_BACKBUF_BASE = SH4_VRAM_BASE + 0x00040000  # Double-buffered 320x176 RGB24 inside 8 MiB Dreamcast VRAM!
ADDR_FANFARE_FIRED = RAM_BASE + 0x0070


def build_sh4_animated_3d():
    """Animated double-buffered SH-4 3D Sluice renderer: smooth walk-up (z: 0->24), smooth gate hoist (lift: 0->52), flowing water."""
    s = AsmSh4(SH4_SDRAM_BASE, 0x2000)

    # Host_Init: parse classick_quake.wad directory at 0x0C020000
    s.label("Host_Init")
    s.mov_l_imm32(SH4_MAILBOX_BASE, 14)
    s.mov_l_imm32(SH4_WAD_BASE, 8)
    s.mov_l_ld(8, 1)
    s.mov_l_st_disp(1, 5, 14)             # [0x0C002014] = 'WAD2'
    s.mov_l_ld_disp(1, 8, 9)              # numlumps
    s.mov_l_ld_disp(2, 8, 10)             # infotableofs
    s.add_r(8, 10)

    s.label("wad_dir_loop")
    s.cmp_pl(9)
    s.bf("wad_dir_done")
    s.mov_l_ld_disp(0, 10, 1)
    s.add_r(8, 1)
    s.mov_l_ld_disp(4, 10, 2)
    s.mov_l_ld_disp(6, 10, 3)

    s.mov_l_imm32(0x656C6170, 4)          # 'pale'
    s.cmp_eq(4, 2)
    s.bf("chk_wall")
    s.mov_l_st_disp(1, 6, 14)
    s.bra("wad_next")
    s.nop()

    s.label("chk_wall")
    s.mov_l_imm32(0x6C735F77, 4)          # 'w_sl'
    s.cmp_eq(4, 2)
    s.bf("chk_curt")
    s.mov_r(1, 5)
    s.add_imm(40, 5)
    s.mov_l_imm32(0x6C61775F, 4)          # '_wal'
    s.cmp_eq(4, 3)
    s.bf("chk_gate")
    s.mov_l_st_disp(5, 7, 14)
    s.bra("wad_next")
    s.nop()

    s.label("chk_gate")
    s.mov_l_imm32(0x7461675F, 4)          # '_gat'
    s.cmp_eq(4, 3)
    s.bf("wad_next")
    s.mov_l_st_disp(5, 8, 14)
    s.bra("wad_next")
    s.nop()

    s.bra("chk_curt")
    s.nop()
    s.flush_pool()

    s.label("chk_curt")
    s.mov_r(1, 5)
    s.add_imm(40, 5)
    s.mov_l_imm32(0x75635F77, 4)          # 'w_cu'
    s.cmp_eq(4, 2)
    s.bf("chk_dot")
    s.mov_l_st_disp(5, 9, 14)
    s.bra("wad_next")
    s.nop()

    s.label("chk_dot")
    s.mov_l_imm32(0x6F645F77, 4)          # 'w_do'
    s.cmp_eq(4, 2)
    s.bf("chk_logo")
    s.mov_l_st_disp(5, 10, 14)
    s.bra("wad_next")
    s.nop()

    s.label("chk_logo")
    s.mov_l_imm32(0x6F6C5F77, 4)          # 'w_lo'
    s.cmp_eq(4, 2)
    s.bf("wad_next")
    s.mov_l_st_disp(5, 11, 14)

    s.label("wad_next")
    s.add_imm(32, 10)
    s.add_imm(-1, 9)
    s.bra("wad_dir_loop")
    s.nop()

    s.label("wad_dir_done")
    s.mov_imm(0x51, 0)
    s.mov_b_st(0, 14)                     # ready = 'Q'
    s.mov_imm(0, 0)
    s.mov_l_st_disp(0, 1, 14)             # frame_count = 0
    s.mov_l_st_disp(0, 3, 14)             # player_z = 0
    s.mov_l_st_disp(0, 4, 14)             # gate_lift = 0

    # =========================================================================
    # Continuous Animated Host_Frame Loop (~18 FPS native on 200 MHz SH-4!)
    # =========================================================================
    s.label("Host_Frame")
    s.mov_l_imm32(SH4_MAILBOX_BASE, 14)
    s.mov_l_imm32(SH4_TMU0_ADDR, 1)
    s.mov_l_ld(1, 2)
    s.mov_l_st_disp(2, 2, 14)             # sh4_last_tmu0_us

    # Read m68k_gate_open byte at 0x0C002003
    s.mov_r(14, 1)
    s.add_imm(3, 1)
    s.mov_b_ld(1, 2)
    s.extu_b(2, 2)                        # R2 = walk_triggered (0 or 1)

    s.mov_l_ld_disp(3, 14, 3)             # R3 = player_z
    s.mov_l_ld_disp(4, 14, 4)             # R4 = gate_lift
    s.cmp_pl(2)
    s.bf("sim_done")

    # Step 1: Smooth walk-up player_z: 0 -> 24 (+2 per frame)
    s.mov_imm(24, 0)
    s.cmp_ge(0, 3)                        # player_z >= 24?
    s.bt("sim_lift_gate")
    s.add_imm(2, 3)
    s.bra("sim_done")
    s.nop()

    # Step 2: Once on pressure plate (z == 24), smoothly hoist gate_lift: 0 -> 52 (+3 per frame)
    s.label("sim_lift_gate")
    s.mov_imm(52, 0)
    s.cmp_ge(0, 4)                        # gate_lift >= 52?
    s.bt("sim_done")
    s.add_imm(3, 4)
    s.cmp_gt(0, 4)                        # clamp to 52
    s.bf("sim_done")
    s.mov_r(0, 4)

    s.label("sim_done")
    s.mov_l_st_disp(3, 3, 14)             # store player_z
    s.mov_l_st_disp(4, 4, 14)             # store gate_lift

    # Populate SH4_RENDER_STATE (0x0C002100) for current (player_z, gate_lift, frame_count)
    s.mov_l_imm32(SH4_RENDER_STATE, 1)
    s.mov_l_imm32(SH4_BACKBUF_BASE, 5)    # Render into tear-free VRAM backbuffer!
    s.mov_l_st_disp(5, 0, 1)              # +0x00 vram_ptr
    s.mov_l_st_disp(3, 1, 1)              # +0x04 player_z
    s.mov_l_st_disp(4, 2, 1)              # +0x08 gate_lift
    # back_half_w = 72 + player_z
    s.mov_imm(72, 5)
    s.add_r(3, 5)
    s.mov_l_st_disp(5, 3, 1)              # +0x0C back_half_w
    # back_half_h = 44 + (player_z >> 1)
    s.mov_r(3, 6)
    s.shlr(6)
    s.add_imm(44, 6)
    s.mov_l_st_disp(6, 4, 1)              # +0x10 back_half_h
    # gate_bottom_y = 88 + back_half_h - gate_lift
    s.mov_r(6, 7)
    s.add_imm(88, 7)
    s.sub_r(4, 7)
    s.mov_l_st_disp(7, 5, 1)              # +0x14 gate_bottom_y
    # Dynamic inv_back_w = recip[2 * back_half_w], inv_back_h = recip[2 * back_half_h]
    s.mov_l_imm32(SH4_RECIP_TABLE, 10)
    s.mov_r(5, 0)
    s.shll(0)                             # 2 * back_half_w (144..192)
    s.shll2(0)                            # * 4 bytes
    s.mov_l_ld_r0(10, 7)
    s.mov_l_st_disp(7, 6, 1)              # +0x18 inv_back_w
    s.mov_r(6, 0)
    s.shll(0)                             # 2 * back_half_h (88..112)
    s.shll2(0)
    s.mov_l_ld_r0(10, 7)
    s.mov_l_st_disp(7, 7, 1)              # +0x1C inv_back_h
    # Store frame_count at +0x30 for flowing water animation
    s.mov_l_ld_disp(1, 14, 7)
    s.mov_l_st_disp(7, 12, 1)             # +0x30 anim_frame

    s.bsr("R_RenderSluice3D")
    s.nop()

    # Tear-free 32-bit backbuffer -> frontbuffer blit (42,240 longs = 168,960 bytes)
    s.mov_l_imm32(SH4_BACKBUF_BASE, 1)
    s.mov_l_imm32(SH4_VRAM_BASE, 2)
    s.mov_l_imm32(42240, 3)
    s.label("blit_loop")
    s.mov_l_ld_inc(1, 0)
    s.mov_l_st(0, 2)
    s.add_imm(4, 2)
    s.dt(3)
    s.bf("blit_loop")

    # Increment sh4_frame_count & loop to next frame!
    s.mov_l_imm32(SH4_MAILBOX_BASE, 14)
    s.mov_l_ld_disp(1, 14, 7)
    s.add_imm(1, 7)
    s.mov_l_st_disp(7, 1, 14)
    s.bra("Host_Frame")
    s.nop()
    s.flush_pool()

    # =========================================================================
    # R_RenderSluice3D: 320x176 perspective 3D renderer with dynamic zoom & animated water
    # =========================================================================
    s.label("R_RenderSluice3D")
    s.sts_l_pr_dec(15)
    s.mov_l_imm32(SH4_RENDER_STATE, 14)
    s.mov_l_imm32(SH4_RECIP_TABLE, 10)
    s.mov_l_imm32(SH4_MAILBOX_BASE + 0x18, 9)
    s.mov_l_ld_disp(0, 9, 11)             # R11 = pal_addr
    s.mov_l_ld_disp(0, 14, 13)            # R13 = vram backbuf ptr
    s.mov_imm(0, 0)
    s.mov_l_st_disp(0, 8, 14)             # cur_y = 0

    s.label("loop_y")
    s.mov_l_ld_disp(8, 14, 1)
    s.mov_l_imm32(176, 2)
    s.cmp_ge(2, 1)
    s.bf("y_body")
    s.lds_l_inc_pr(15)
    s.rts()
    s.nop()

    s.label("y_body")
    s.mov_r(1, 2)
    s.add_imm(-88, 2)
    s.mov_l_st_disp(2, 9, 14)             # cur_dy
    s.mov_r(2, 3)
    s.cmp_pz(3)
    s.bt("ady_pos")
    s.neg(3, 3)
    s.label("ady_pos")
    s.mov_l_st_disp(3, 10, 14)            # cur_ady
    s.mov_r(3, 0)
    s.shll2(0)
    s.mov_l_ld_r0(10, 4)
    s.mov_l_st_disp(4, 11, 14)            # cur_inv_y
    s.mov_imm(0, 12)

    s.label("loop_x")
    s.mov_l_imm32(320, 0)
    s.cmp_ge(0, 12)
    s.bf("x_body")
    s.bra("next_y")
    s.nop()
    s.label("x_body")

    s.mov_l_imm32(160, 0)
    s.mov_r(12, 5)
    s.sub_r(0, 5)                         # dx
    s.mov_r(5, 6)
    s.cmp_pz(6)
    s.bt("adx_pos")
    s.neg(6, 6)
    s.label("adx_pos")

    # 1. Front Gate / Revealed ClasSICK Banner
    s.mov_l_ld_disp(3, 14, 1)             # back_half_w
    s.cmp_ge(1, 6)
    s.bt("not_front")
    s.mov_l_ld_disp(4, 14, 2)             # back_half_h
    s.mov_l_ld_disp(10, 14, 3)            # ady
    s.cmp_ge(2, 3)
    s.bt("not_front")

    s.mov_r(5, 2)
    s.add_r(1, 2)
    s.mov_l_ld_disp(6, 14, 0)             # inv_back_w
    s.mul_l(0, 2)
    s.sts_macl(2)
    s.mov_imm(-10, 0)
    s.shld(0, 2)                          # u (0..63)

    s.mov_l_ld_disp(8, 14, 3)             # y
    s.mov_l_ld_disp(5, 14, 4)             # gate_bottom_y
    s.cmp_ge(4, 3)
    s.bt("hit_chamber")

    # Sluice Gate (w_sluice_gate)
    s.mov_l_ld_disp(2, 14, 0)             # gate_lift
    s.add_r(0, 3)
    s.mov_l_ld_disp(4, 14, 0)             # back_half_h
    s.add_r(0, 3)
    s.add_imm(-88, 3)
    s.mov_l_ld_disp(7, 14, 0)             # inv_back_h
    s.mul_l(0, 3)
    s.sts_macl(3)
    s.mov_imm(-10, 0)
    s.shld(0, 3)
    s.mov_l_ld_disp(2, 9, 1)              # w_sluice_gate
    s.mov_l_imm32(228, 4)
    s.bra("sample_tex")
    s.nop()

    s.bra("hit_chamber")
    s.nop()
    s.flush_pool()

    # Revealed ClasSICK 128x32 banner (anchored cleanly at the bottom of the doorway!)
    s.label("hit_chamber")
    s.mov_r(2, 0)
    s.and_imm_r0(63)
    s.shll(0)
    s.mov_r(0, 2)                         # u2 = 0..126
    # Map y inside open doorway [88 + back_half_h - 52 .. 88 + back_half_h] so the banner stays stationary as the gate slides up!
    s.mov_l_ld_disp(8, 14, 3)             # R3 = y
    s.mov_l_ld_disp(4, 14, 0)             # back_half_h
    s.add_imm(36, 0)                      # 88 - 52 = 36 -> doorway_top = 36 + back_half_h
    s.sub_r(0, 3)                         # R3 = y - doorway_top (0..51)
    s.mov_imm(39, 0)
    s.mul_l(0, 3)
    s.sts_macl(3)
    s.mov_imm(-6, 0)
    s.shld(0, 3)                          # v (0..31)
    s.mov_l_ld_disp(5, 9, 1)              # w_logo (128x32)
    s.mov_l_imm32(255, 4)
    s.mov_r(3, 0)
    s.and_imm_r0(31)
    s.shll2(0)
    s.shll2(0)
    s.shll2(0)
    s.shll(0)
    s.add_r(2, 0)
    s.bra("sample_tex_by_r0")
    s.nop()

    # 2. Side Walls (Left=CuRT poster, Right=Dot poster)
    s.label("not_front")
    s.mov_imm(11, 0)
    s.mul_l(0, 6)
    s.sts_macl(1)
    s.mov_l_ld_disp(10, 14, 2)
    s.mov_imm(18, 0)
    s.mul_l(0, 2)
    s.sts_macl(2)
    s.cmp_ge(2, 1)
    s.bt("hit_side_wall")
    s.bra("hit_floor_ceil")
    s.nop()
    s.label("hit_side_wall")

    s.mov_r(6, 0)
    s.shll2(0)
    s.mov_l_ld_r0(10, 7)                  # inv_x
    s.mov_l_imm32(160, 0)
    s.mul_l(0, 7)
    s.sts_macl(2)
    s.mov_imm(-11, 0)
    s.shld(0, 2)
    s.mov_l_ld_disp(1, 14, 0)             # player_z
    s.add_r(0, 2)                         # u_raw
    s.mov_l_ld_disp(9, 14, 3)             # dy
    s.mov_imm(52, 0)
    s.mul_l(0, 3)
    s.sts_macl(3)
    s.mul_l(7, 3)
    s.sts_macl(3)
    s.mov_imm(-16, 0)
    s.shad(0, 3)
    s.add_imm(32, 3)                      # v

    s.mov_r(6, 4)
    s.add_imm(84, 4)
    s.mov_l_imm32(248, 0)
    s.cmp_gt(0, 4)
    s.bf("wall_shade_ok")
    s.mov_r(0, 4)
    s.label("wall_shade_ok")

    s.mov_l_ld_disp(1, 9, 1)              # w_sluice_wall
    s.mov_imm(44, 0)
    s.cmp_ge(0, 2)
    s.bf("wall_done")
    s.mov_imm(76, 0)
    s.cmp_ge(0, 2)
    s.bt("wall_done")
    s.mov_imm(14, 0)
    s.cmp_ge(0, 3)
    s.bf("wall_done")
    s.mov_imm(50, 0)
    s.cmp_ge(0, 3)
    s.bt("wall_done")
    s.add_imm(-44, 2)
    s.shll(2)
    s.add_imm(-14, 3)
    s.shll(3)
    s.cmp_pz(5)
    s.bt("right_poster")
    s.mov_l_ld_disp(3, 9, 1)              # w_curt
    s.bra("poster_lit")
    s.nop()
    s.label("right_poster")
    s.mov_l_ld_disp(4, 9, 1)              # w_dot
    s.label("poster_lit")
    s.add_imm(28, 4)
    s.mov_l_imm32(255, 0)
    s.cmp_gt(0, 4)
    s.bf("wall_done")
    s.mov_r(0, 4)
    s.label("wall_done")
    s.bra("sample_tex")
    s.nop()
    s.flush_pool()

    # 3. Ceiling / Floor / Flowing Sluice Water / Pressure Plate
    s.label("hit_floor_ceil")
    s.mov_l_ld_disp(11, 14, 7)            # inv_y
    s.mov_imm(96, 0)
    s.mul_l(0, 7)
    s.sts_macl(3)
    s.mov_imm(-11, 0)
    s.shld(0, 3)
    s.mov_l_ld_disp(1, 14, 0)             # player_z
    s.add_r(0, 3)                         # z

    s.mov_imm(28, 0)
    s.mul_l(0, 5)
    s.sts_macl(2)
    s.mul_l(7, 2)
    s.sts_macl(2)
    s.mov_imm(-16, 0)
    s.shad(0, 2)
    s.add_imm(32, 2)                      # u

    s.mov_l_ld_disp(10, 14, 4)            # ady
    s.shll(4)
    s.add_imm(56, 4)
    s.mov_l_imm32(236, 0)
    s.cmp_gt(0, 4)
    s.bf("fc_shade_ok")
    s.mov_r(0, 4)
    s.label("fc_shade_ok")

    s.mov_l_ld_disp(9, 14, 0)
    s.cmp_pz(0)
    s.bt("hit_floor")

    # Ceiling lamps
    s.mov_imm(26, 0)
    s.cmp_ge(0, 2)
    s.bf("ceil_stone")
    s.mov_imm(38, 0)
    s.cmp_ge(0, 2)
    s.bt("ceil_stone")
    s.mov_r(3, 0)
    s.and_imm_r0(15)
    s.mov_imm(5, 1)
    s.cmp_ge(1, 0)
    s.bt("ceil_stone")
    s.mov_l_imm32(252, 5)
    s.mov_l_imm32(236, 6)
    s.mov_l_imm32(180, 7)
    s.bra("write_rgb")
    s.nop()

    s.label("ceil_stone")
    s.mov_l_ld_disp(1, 9, 1)
    s.shlr(4)
    s.add_imm(24, 4)
    s.bra("sample_tex")
    s.nop()

    # Floor: water channel + pressure plate
    s.label("hit_floor")
    s.mov_imm(20, 0)
    s.cmp_ge(0, 2)
    s.bf("floor_stone")
    s.mov_imm(44, 0)
    s.cmp_ge(0, 2)
    s.bt("floor_stone")

    s.mov_imm(54, 0)
    s.cmp_ge(0, 3)
    s.bf("sluice_water")
    s.mov_imm(68, 0)
    s.cmp_ge(0, 3)
    s.bt("sluice_water")
    # Pressure plate glows emerald as soon as gate_lift > 0!
    s.mov_l_ld_disp(2, 14, 0)
    s.cmp_pl(0)
    s.bt("plate_active")
    s.mov_l_imm32(236, 5)
    s.mov_l_imm32(156, 6)
    s.mov_l_imm32(36, 7)
    s.bra("write_rgb")
    s.nop()
    s.label("plate_active")
    s.mov_l_imm32(56, 5)
    s.mov_l_imm32(232, 6)
    s.mov_l_imm32(120, 7)
    s.bra("write_rgb")
    s.nop()

    s.bra("sluice_water")
    s.nop()
    s.flush_pool()

    # Flowing animated Sluice water (ripples scroll with anim_frame!)
    s.label("sluice_water")
    s.mov_l_ld_disp(12, 14, 0)            # anim_frame
    s.add_r(3, 0)                         # z + anim_frame
    s.xor_r(2, 0)
    s.and_imm_r0(7)
    s.shll2(0)
    s.mov_imm(18, 5)
    s.add_r(0, 5)
    s.mov_imm(92, 6)
    s.add_r(0, 6)
    s.mov_l_imm32(138, 7)
    s.add_r(0, 7)
    s.mul_l(4, 5)
    s.sts_macl(5)
    s.shlr8(5)
    s.mul_l(4, 6)
    s.sts_macl(6)
    s.shlr8(6)
    s.mul_l(4, 7)
    s.sts_macl(7)
    s.shlr8(7)
    s.bra("write_rgb")
    s.nop()

    s.label("floor_stone")
    s.mov_l_ld_disp(1, 9, 1)
    s.bra("sample_tex")
    s.nop()

    # Common Texel Fetch + Shade + RGB24 Write
    s.label("sample_tex")
    s.mov_r(2, 0)
    s.and_imm_r0(63)
    s.mov_r(0, 2)
    s.mov_r(3, 0)
    s.and_imm_r0(63)
    s.shll2(0)
    s.shll2(0)
    s.shll2(0)
    s.add_r(2, 0)
    s.label("sample_tex_by_r0")
    s.mov_b_ld_r0(1, 5)
    s.extu_b(5, 5)
    s.mov_r(5, 0)
    s.add_r(5, 0)
    s.add_r(5, 0)
    s.mov_b_ld_r0(11, 5)
    s.extu_b(5, 5)
    s.add_imm(1, 0)
    s.mov_b_ld_r0(11, 6)
    s.extu_b(6, 6)
    s.add_imm(1, 0)
    s.mov_b_ld_r0(11, 7)
    s.extu_b(7, 7)
    s.mul_l(4, 5)
    s.sts_macl(5)
    s.shlr8(5)
    s.mul_l(4, 6)
    s.sts_macl(6)
    s.shlr8(6)
    s.mul_l(4, 7)
    s.sts_macl(7)
    s.shlr8(7)

    s.label("write_rgb")
    s.mov_b_st(5, 13)
    s.add_imm(1, 13)
    s.mov_b_st(6, 13)
    s.add_imm(1, 13)
    s.mov_b_st(7, 13)
    s.add_imm(1, 13)

    s.add_imm(1, 12)
    s.bra("loop_x")
    s.nop()

    s.label("next_y")
    s.mov_l_ld_disp(8, 14, 1)
    s.add_imm(1, 1)
    s.mov_l_st_disp(1, 8, 14)
    s.bra("loop_y")
    s.nop()

    s.flush_pool()
    return s.link()


def build_m68k_demo_coordinator(abi):
    """68000 coordinator with 2-phase audio/HUD choreography reading live SH-4 gate_lift from shared SDRAM!"""
    vdp_data = abi["m68k_vdp_data_addr"]
    vdp_ctrl = abi["m68k_vdp_ctrl_addr"]
    spc_p0 = abi["m68k_spc_port_addrs"][0]
    in_data = abi["m68k_input_data_addr"]
    in_stat = abi["m68k_input_status_addr"]
    in_ack = abi["m68k_input_ack_addr"]
    bank_reg = abi["m68k_xfer_bank_reg"]
    sh4_rst = abi["m68k_sh4_reset_ctrl_addr"]
    z80_mbox = abi["m68k_z80_mbox_addr"]
    nes_mbox = abi["m68k_nes_mbox_addr"]
    ps1_mbox = abi["m68k_ps1_mbox_addr"]
    n64_mbox = abi["m68k_n64_mbox_addr"]
    m32x_mbox = abi["m68k_32x_mbox_addr"]
    sat_mbox = abi["m68k_saturn_mbox_addr"]
    gb_mbox = abi["m68k_gb_mbox_addr"]
    a5200_mbox = abi["m68k_5200_mbox_addr"]
    sms_mbox = abi["m68k_sms_mbox_addr"]

    a = Asm68k(abi["m68k_boot_rom_base"], abi["m68k_boot_rom_size"])
    a.reset_vectors(RAM_BASE + abi["m68k_work_ram_size"] - 4, "reset_entry")

    a.label("lut_table")
    a.emit_bytes(build_pal256_to_cram4_lut(), "DC.B lut")

    # Draw_ClasSICK_HUD (D0: 0=Area A CuRT+amber, 1=Walking CuRT+12 amber, 2=Gate Open Dot+16 emerald)
    a.label("Draw_ClasSICK_HUD")
    a.move_l_dn_dn(0, 5)
    for row in range(22, 28):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + row * 128)
        tile_word = 0x0002 if row == 22 else 0x0001
        a.moveq(39, 6)
        a.label(f"hud_bg_{row}")
        a.move_w_imm_abs(tile_word, vdp_data)
        a.dbra(6, f"hud_bg_{row}")

    a.moveq(4, 2)  # CuRT
    a.cmpi_l(2, 5)
    a.bcc("blt", "hud_port_ok")
    a.moveq(13, 2)  # Dot
    a.label("hud_port_ok")
    for tr in range(3):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + ((24 + tr) * 64 + 2) * 2)
        for _ in range(3):
            a.move_w_dn_abs(2, vdp_data)
            a.addq_l(1, 2)
    for col_start, tile_base in [(25, 22), (30, 31), (35, 40)]:
        t = tile_base
        for tr in range(3):
            emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + ((24 + tr) * 64 + col_start) * 2)
            for _ in range(3):
                a.move_w_imm_abs(t, vdp_data)
                t += 1

    a.cmpi_l(2, 5)
    a.bcc("beq", "hud_bar_open")
    a.cmpi_l(1, 5)
    a.bcc("beq", "hud_bar_walk")
    for row in (24, 25):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + (row * 64 + 7) * 2)
        for _ in range(6):
            a.move_w_imm_abs(0x0003, vdp_data)
        for _ in range(10):
            a.move_w_imm_abs(0x0001, vdp_data)
    a.rts()

    a.label("hud_bar_walk")
    for row in (24, 25):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + (row * 64 + 7) * 2)
        for _ in range(11):
            a.move_w_imm_abs(0x0003, vdp_data)
        for _ in range(5):
            a.move_w_imm_abs(0x0001, vdp_data)
    a.rts()

    a.label("hud_bar_open")
    for row in (24, 25):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + (row * 64 + 7) * 2)
        for _ in range(16):
            a.move_w_imm_abs(0x0031, vdp_data)
    a.rts()

    a.label("reset_entry")
    a.move_l_imm_abs(0x534C5533, ADDR_STATE_MAGIC)
    a.move_l_imm_abs(0, ADDR_GATE_TRIGGERED)
    a.move_l_imm_abs(0, ADDR_FANFARE_FIRED)

    a.movea_l_label("lut_table", 0)
    a.movea_l_imm(ADDR_PAL_LUT, 1)
    a.moveq(63, 2)
    a.label("copy_lut")
    a.move_l_postinc_dn(0, 3)
    a.move_l_dn_postinc(3, 1)
    a.dbra(2, "copy_lut")

    a.move_w_imm_abs(0x8230, vdp_ctrl)
    a.move_w_imm_abs(0x8700, vdp_ctrl)
    a.move_w_imm_abs(0x8F02, vdp_ctrl)
    emit_vdp_set_cram_write(a, vdp_ctrl, 0)
    for r, g, b in GENESIS_HUD_PALETTE_RGB:
        a.move_w_imm_abs(rgb_to_genesis_cram(r, g, b), vdp_data)

    emit_vdp_set_vram_write(a, vdp_ctrl, 0x0000)
    for _ in range(8):
        a.move_l_imm_abs(0, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)
    for _ in range(6):
        a.move_l_imm_abs(0x1DDDDDD1, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)
    a.move_l_imm_abs(0x55555555, vdp_data)
    a.move_l_imm_abs(0xBBBBBBBB, vdp_data)
    for _ in range(5):
        a.move_l_imm_abs(0xDDDDDDDD, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)
    for _ in range(6):
        a.move_l_imm_abs(0x1AAAAAA1, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)
    emit_vdp_set_vram_write(a, vdp_ctrl, 49 * 32)
    a.move_l_imm_abs(0x11111111, vdp_data)
    for _ in range(6):
        a.move_l_imm_abs(0x1FFFFFF1, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)

    # Parse classick_quake.wad in Banks 2-3 for face1..face5
    a.move_w_imm_abs(2, bank_reg)
    a.movea_l_imm(XFER_BASE + 4, 0)
    emit_le32_read(a, 0, 1, 2)
    emit_le32_read(a, 0, 3, 2)
    a.move_w_imm_abs(3, bank_reg)
    a.andi_l(0xFFFF, 3)
    a.movea_l_imm(XFER_BASE, 0)
    a.adda_l(3, 0)
    a.movea_l_imm(ADDR_FACE_FILEPOS, 4)
    a.label("wad_scan")
    a.tst_l(1)
    a.bcc("beq", "wad_scan_done")
    a.move_l_an_dn(0, 5)
    a.movea_l_dn(5, 2)
    emit_le32_read(a, 2, 7, 2)
    a.movea_l_dn(5, 2)
    a.moveq(16, 2)
    a.adda_l(2, 2)
    a.move_l_postinc_dn(2, 3)
    a.cmpi_l(0x66616365, 3)
    a.bcc("bne", "wad_scan_next")
    a.move_l_dn_postinc(7, 4)
    a.label("wad_scan_next")
    a.moveq(32, 2)
    a.adda_l(2, 0)
    a.subq_l(1, 1)
    a.bcc("bra", "wad_scan")
    a.label("wad_scan_done")

    a.move_w_imm_abs(2, bank_reg)
    emit_vdp_set_vram_write(a, vdp_ctrl, 4 * 32)
    a.movea_l_imm(ADDR_FACE_FILEPOS, 4)
    a.moveq(4, 7)
    a.label("face_loop")
    a.move_l_postinc_dn(4, 5)
    a.addq_l(8, 5)
    a.movea_l_imm(XFER_BASE, 1)
    a.adda_l(5, 1)
    a.moveq(0, 5)
    a.label("tr_loop")
    a.moveq(0, 6)
    a.label("tc_loop")
    a.moveq(0, 2)
    a.label("py_loop")
    a.move_l_dn_dn(5, 0)
    a.lsl_l(3, 0)
    a.add_l(2, 0)
    a.move_l_dn_dn(0, 3)
    a.lsl_l(4, 0)
    a.lsl_l(3, 3)
    a.add_l(3, 0)
    a.move_l_dn_dn(6, 3)
    a.lsl_l(3, 3)
    a.add_l(3, 0)
    a.move_l_an_dn(1, 3)
    a.movea_l_dn(3, 0)
    a.adda_l(0, 0)
    for _ in range(2):
        a.clr_l(3)
        for _ in range(4):
            a.clr_l(0)
            a.move_b_postinc_dn(0, 0)
            a.movea_l_imm(ADDR_PAL_LUT, 2)
            a.adda_l(0, 2)
            a.clr_l(0)
            a.move_b_postinc_dn(2, 0)
            a.lsl_l(4, 3)
            a.or_l(0, 3)
        a.move_w_dn_abs(3, vdp_data)
    a.addq_l(1, 2)
    a.cmpi_l(8, 2)
    a.bcc("blt", "py_loop")
    a.addq_l(1, 6)
    a.cmpi_l(3, 6)
    a.bcc("blt", "tc_loop")
    a.addq_l(1, 5)
    a.cmpi_l(3, 5)
    a.bcc("blt", "tr_loop")
    a.dbra(7, "face_loop")

    # Initial Area A HUD + Bank 0 zero + SH-4 release + Ambient audio (Z80A + NES)
    a.moveq(0, 0)
    a.bsr("Draw_ClasSICK_HUD")
    a.move_w_imm_abs(0, bank_reg)
    a.move_b_imm_abs(0, XFER_BASE + 0x2001)
    a.move_b_imm_abs(0, XFER_BASE + 0x2002)
    a.move_b_imm_abs(0, XFER_BASE + 0x2003)
    a.move_w_imm_abs(0x0001, sh4_rst)
    a.move_b_imm_abs(0x01, z80_mbox)
    a.move_b_imm_abs(0x01, nes_mbox)

    # Main loop: watch 2600 joystick AND watch SH-4 live gate_lift byte at XFER_BASE + 0x2010!
    a.label("main_loop")
    # Check if SH-4 has started lifting the gate (byte 0 of LE uint32 at 0x202010 > 0)
    a.move_l_abs_dn(ADDR_FANFARE_FIRED, 4)
    a.tst_l(4)
    a.bcc("bne", "check_input")
    a.clr_l(0)
    a.move_b_abs_dn(XFER_BASE + 0x2010, 0)
    a.tst_b(0)
    a.bcc("beq", "check_input")
    # Gate started lifting -> Phase 2 Reveal Fanfare + Dot Emerald HUD!
    a.move_l_imm_abs(1, ADDR_FANFARE_FIRED)
    a.moveq(2, 0)
    a.bsr("Draw_ClasSICK_HUD")
    a.move_b_imm_abs(0x5A, spc_p0)    # SNES S-DSP BRR gate impact + echo!
    a.move_b_imm_abs(0x02, ps1_mbox)  # PS1 SPU reverb chime!
    a.move_b_imm_abs(0x02, gb_mbox)   # Game Boy DMG APU sonar harmony!
    a.move_b_imm_abs(0x02, sms_mbox)  # Master System PSG triad!
    a.move_b_imm_abs(0x02, n64_mbox)  # N64 VR4300 telemetry!
    a.move_b_imm_abs(0x02, sat_mbox)  # Saturn SH-2 telemetry!

    a.label("check_input")
    a.clr_l(0)
    a.move_b_abs_dn(in_stat, 0)
    a.andi_l(1, 0)
    a.tst_l(0)
    a.bcc("beq", "main_loop")
    a.clr_l(1)
    a.move_b_abs_dn(in_data, 1)
    a.move_b_imm_abs(1, in_ack)
    a.andi_l(0x10, 1)
    a.tst_l(1)
    a.bcc("beq", "main_loop")

    a.move_l_abs_dn(ADDR_GATE_TRIGGERED, 4)
    a.tst_l(4)
    a.bcc("bne", "main_loop")
    # Phase 1: Joystick forward -> SH-4 begins smooth walk-up + hydraulic/motor audio!
    a.move_l_imm_abs(1, ADDR_GATE_TRIGGERED)
    a.moveq(1, 0)
    a.bsr("Draw_ClasSICK_HUD")
    a.move_w_imm_abs(0, bank_reg)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2001)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2002)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2003)
    a.move_b_imm_abs(0x02, z80_mbox)   # Genesis YM2612 motor ramp + PSG!
    a.move_b_imm_abs(0x02, nes_mbox)   # NES APU water rush!
    a.move_b_imm_abs(0x02, m32x_mbox)  # Sega 32X PWM hydraulic servo!
    a.move_b_imm_abs(0x02, a5200_mbox) # Atari 5200 POKEY rumble!
    a.bcc("bra", "main_loop")

    return a.link()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--boothush", type=Path, default=ROOT / "out" / "idea0002-final-5dbb1eb0" / "boothush.exe")
    ap.add_argument("--ffmpeg", type=Path, default=ROOT / "out" / "windows" / "ffmpeg" / "ffmpeg.exe")
    ap.add_argument("--out-dir", type=Path, default=ROOT / "out" / "sluice-v3-demo")
    ap.add_argument("--artifact-dir", type=Path, default=None)
    args = ap.parse_args()

    out_dir = args.out_dir
    guest_dir = out_dir / "guest"
    run_dir = out_dir / "evidence"
    if run_dir.exists():
        shutil.rmtree(run_dir)
    guest_dir.mkdir(parents=True, exist_ok=True)

    contract = json.loads(CONTRACT_V3_PATH.read_text(encoding="utf-8"))
    abi = contract["guest_abi"]

    if not DEFAULT_WAD_PATH.exists():
        build_wad(Path(r"C:\Repos\ClasSICK-Assets"), DEFAULT_WAD_PATH.parent)
    wad_bytes = DEFAULT_WAD_PATH.read_bytes()

    dc_sdram = bytearray(0x40000)
    sh4_code = build_sh4_animated_3d()
    dc_sdram[0:len(sh4_code)] = sh4_code
    for d in range(256):
        struct.pack_into("<I", dc_sdram, 0x4000 + d * 4, 65536 if d == 0 else (65536 // d))
    dc_sdram[0x20000:0x20000 + len(wad_bytes)] = wad_bytes

    spc_asm, spc_brr = build_spc700_sluice(abi)
    files = {
        "m68k_demo.rom": build_m68k_demo_coordinator(abi),
        "a2600_demo.rom": build_a2600_sluice(abi).link("reset"),
        "spc_demo.aram": spc_asm.link_aram("entry", brr_blocks=spc_brr),
        "z80_demo.bin": build_z80_sound_driver(abi),
        "nes_demo.rom": build_nes_sound_driver(abi),
        "dc_sdram_demo.bin": bytes(dc_sdram),
        "ps1_demo.bin": build_ps1_r3000a_worker(),
        "n64_demo.bin": build_n64_vr4300_worker(),
        "s32x_demo.bin": build_32x_sh2_worker(),
        "saturn_demo.bin": build_saturn_sh2_worker(),
        "gb_demo.bin": build_gb_lr35902_worker(),
        "a5200_demo.bin": build_atari5200_6502c_worker(),
        "sms_demo.bin": build_sms_z80_worker(),
    }
    for name, data in files.items():
        (guest_dir / name).write_bytes(data)

    manifest = {
        "schema_version": "boothush.guest_images.v1",
        "board_id": contract["board_id"],
        "board_lock_sha256": contract["board_lock_sha256"],
        "images": [
            {"target_id": "genesis.boot_rom_128k", "path": "m68k_demo.rom", "offset": 0, "min_bytes": 64},
            {"target_id": "atari2600.boot_rom_4k", "path": "a2600_demo.rom", "offset": 0, "min_bytes": 4096},
            {"target_id": "snes.aram_64k", "path": "spc_demo.aram", "offset": 0, "entry_pc": abi["spc700_driver_entry"]},
            {"target_id": "genesis.z80_sram_8k", "path": "z80_demo.bin", "offset": 0, "entry_pc": 0},
            {"target_id": "nes.boot_rom_32k", "path": "nes_demo.rom", "offset": 0, "min_bytes": 32768},
            {"target_id": "dreamcast.main_ram_16m", "path": "dc_sdram_demo.bin", "offset": 0, "sh4_entry": SH4_SDRAM_BASE, "sh4_sp": SH4_SDRAM_BASE + 0x00FFF000, "auto_start": False},
            {"target_id": "ps1.main_ram_2m", "path": "ps1_demo.bin", "offset": 0, "cpu_id": "ps1.cpu_r3000a", "entry_pc": 0, "init_sp": 0x001FF000, "paired_audio_id": "ps1.spu"},
            {"target_id": "n64.rdram_4m", "path": "n64_demo.bin", "offset": 0, "cpu_id": "n64.cpu_vr4300", "entry_pc": 0, "init_sp": 0x003FF000},
            {"target_id": "sega32x.sdram_256k", "path": "s32x_demo.bin", "offset": 0, "cpu_id": "sega32x.cpu_sh2_master", "entry_pc": 0x06000000, "init_sp": 0x0603F000, "paired_audio_id": "sega32x.pwm_audio"},
            {"target_id": "saturn.work_ram_high_1m", "path": "saturn_demo.bin", "offset": 0, "cpu_id": "saturn.cpu_sh2_master", "entry_pc": 0x06000000, "init_sp": 0x060FF000},
            {"target_id": "gameboy.wram_8k", "path": "gb_demo.bin", "offset": 0, "cpu_id": "gameboy.cpu_lr35902", "entry_pc": 0xC000, "init_sp": 0xDFF0, "paired_audio_id": "gameboy.apu_dmg"},
            {"target_id": "atari5200.ram_16k", "path": "a5200_demo.bin", "offset": 0x0200, "cpu_id": "atari5200.cpu_6502c", "entry_pc": 0x0200, "paired_audio_id": "atari5200.pokey"},
            {"target_id": "sms.ram_8k", "path": "sms_demo.bin", "offset": 0, "cpu_id": "sms.cpu_z80a", "entry_pc": 0, "init_sp": 0x1FF0, "paired_audio_id": "sms.psg_sn76489"},
        ],
    }
    man_path = guest_dir / "demo_v3.images.json"
    man_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    inp_path = guest_dir / "demo_input.json"
    inp_path.write_text(json.dumps({
        "schema_version": "boothush.input_replay.v1",
        "events": [
            {"time_ns": 450_000_000, "device_id": "atari2600.riot_6532", "pin": "swcha", "value": 0xEF},
        ],
    }, indent=2) + "\n", encoding="utf-8")

    # Run ~2.9 seconds of continuous live 13-CPU / 10-sound-chip execution at 15 FPS capture (~305M ticks!)
    cmd = [
        str(args.boothush),
        "--machine", "custom",
        "--board", str(ROOT / "boards" / "idea0002-full-v3.lock.json"),
        "--images", str(man_path),
        "--input", str(inp_path),
        "--ticks", "290000000",
        "--timeout-ms", "120000",
        "--video-fps", "15",
        "--evidence", str(run_dir),
    ]
    print("Running 13-CPU / 10-sound-chip live animated emulation...")
    p = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if p.returncode != 0:
        print(p.stdout)
        print(p.stderr)
        sys.exit(p.returncode)

    res = json.loads(p.stdout)
    fps = res["video"]["capture_fps"]
    nframes = res["video"]["captured_frames"]
    dur_s = res["masters"]["dreamcast.cpu_sh4"]["guest_time_ns"] / 1e9
    print(f"Captured {nframes} live frames @ {fps} FPS ({dur_s:.2f}s guest time, {len(res['masters'])} CPUs, {len(res['audio']['stems'])} sound chips, mix clipped={res['audio']['mix']['clipped']})")

    # Mux frames + live 10-chip mix.wav into crisp 640x480 H.264/AAC MP4!
    mp4_path = out_dir / "classick_quake_sluice_v3_13cpu_10audio.mp4"
    ff_cmd = [
        str(args.ffmpeg), "-y", "-v", "error",
        "-framerate", str(fps),
        "-i", str(run_dir / "frames" / "frame_%04d.ppm"),
        "-i", str(run_dir / "mix.wav"),
        "-vf", "scale=640:480:flags=neighbor,format=yuv420p",
        "-c:v", "libx264", "-preset", "medium", "-crf", "16",
        "-c:a", "aac", "-b:a", "192k",
        "-shortest",
        str(mp4_path),
    ]
    subprocess.run(ff_cmd, check=True)
    print(f"Wrote MP4: {mp4_path} ({mp4_path.stat().st_size:,} bytes)")

    # Build a 3x2 storyboard contact sheet of 6 evenly spaced key moments (after SH-4 frame 0 is live!)
    picks = [
        min(nframes - 1, max(2, int(nframes * frac)))
        for frac in (0.10, 0.24, 0.38, 0.54, 0.72, 0.92)
    ]
    story_path = out_dir / "sluice_v3_storyboard.png"
    ff_inputs = []
    for idx in picks:
        ff_inputs += ["-i", str(run_dir / "frames" / f"frame_{idx:04d}.ppm")]
    ff_story = [
        str(args.ffmpeg), "-y", "-v", "error",
        *ff_inputs,
        "-filter_complex",
        "[0:v][1:v][2:v]hstack=inputs=3[top];[3:v][4:v][5:v]hstack=inputs=3[bot];[top][bot]vstack=inputs=2",
        str(story_path),
    ]
    subprocess.run(ff_story, check=True)
    print(f"Wrote storyboard: {story_path} (frames {picks})")

    if args.artifact_dir:
        args.artifact_dir.mkdir(parents=True, exist_ok=True)
        shutil.copy2(mp4_path, args.artifact_dir / mp4_path.name)
        shutil.copy2(story_path, args.artifact_dir / story_path.name)
        print(f"Copied MP4 + storyboard to {args.artifact_dir}")


if __name__ == "__main__":
    main()
