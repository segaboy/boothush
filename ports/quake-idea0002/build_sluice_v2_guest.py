#!/usr/bin/env python3
"""Build the IDEA-0002 v2 6-CPU / 5-Sound-Chip ClasSICK Quake 'The Sluice' guest suite.

CPUs cooperating on locked board idea0002-full-v2:
  1. genesis.cpu_m68000   (7.67 MHz)  : Boot coordinator, Quake PVS/R_MarkLeaves, ClasSICK WAD2 HUD on Genesis VDP,
                                        releases SH-4 from reset, dispatches audio cues to SPC700, Z80A, and NES 2A03
  2. dreamcast.cpu_sh4    (200 MHz)   : Released from reset by 68000; runs Host_Init (WAD2 parser), Sys_FloatTime (TMU0),
                                        Host_Frame, and live 320x176 perspective 3D software renderer into Dreamcast VRAM
  3. atari2600.cpu_6507   (1.19 MHz)  : RIOT SWCHA input sampler, cartridge latch sender, timed 16-line TIA HUD + TIA audio
  4. snes.cpu_spc700      (1.024 MHz) : CPUIO0 gate-impact receiver + Sony S-DSP BRR gate impact & ARAM echo
  5. genesis.cpu_z80a     (3.58 MHz)  : 68000 mailbox sound driver -> Yamaha YM2612 FM motor + TI SN76489 PSG plate chime
  6. nes.cpu_2a03         (1.79 MHz)  : 68000 mailbox sound driver -> NES 2A03 APU pulse+noise water-channel rush
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))

from build_classick_wad import build_classick_palette, build_wad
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
    ADDR_PVS_GUARDED,
    ADDR_PVS_MAL_OVER,
    ADDR_PVS_MAL_TRUNC,
    ADDR_PVS_MAL_ZERO,
    ADDR_PVS_OUT,
    ADDR_PVS_SCRATCH,
    ADDR_REUSE_COUNT,
    ADDR_SELFTEST_FLAGS,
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
from guest_asm import Asm68k, Asm6502, AsmSh4, AsmZ80

CONTRACT_V2_PATH = ROOT / "boards" / "idea0002-full-v2.generated.json"
DEFAULT_WAD_PATH = ROOT / "out" / "classick-wad" / "classick_quake.wad"

# Extra 68000 work RAM telemetry slots for v2
ADDR_Z80_ACK_BYTE = RAM_BASE + 0x0030
ADDR_NES_ACK_BYTE = RAM_BASE + 0x0034
ADDR_SH4_RELEASED = RAM_BASE + 0x0038
ADDR_WAD_FACES_LOADED = RAM_BASE + 0x003C
ADDR_FACE_FILEPOS = RAM_BASE + 0x0200  # 5 x uint32 filepos for FACE1..FACE5
ADDR_PAL_LUT = RAM_BASE + 0x0300       # 256-byte WAD2 -> Genesis 4bpp CRAM LUT

# Shared Dreamcast 16 MiB SDRAM map (Bank 0 = 0x0C000000, Bank 1 = 0x0C010000, Banks 2-3 = 0x0C020000)
SH4_SDRAM_BASE = 0x0C000000
SH4_VRAM_BASE = 0x05000000
SH4_TMU0_ADDR = 0xFFD80000
SH4_MAILBOX_BASE = 0x0C002000
SH4_RENDER_STATE = 0x0C002100
SH4_RECIP_TABLE = 0x0C004000
SH4_WAD_BASE = 0x0C020000

# 16-color Genesis 9-bit BGR CRAM palette tuned for the 5 ClasSICK characters + HUD bars
GENESIS_HUD_PALETTE_RGB = [
    (20, 24, 34),     # 0: HUD deep slate background
    (28, 24, 24),     # 1: near-black outlines / rivets
    (84, 52, 36),     # 2: dark brown / Chip boots
    (156, 92, 52),    # 3: auburn / Seymour cane
    (196, 168, 132),  # 4: CRT plastic mid beige
    (232, 212, 180),  # 5: warm CRT cream highlight
    (252, 252, 244),  # 6: crisp CRT screen white
    (0, 180, 184),    # 7: CuRT Watts bright teal 'c'
    (184, 44, 44),    # 8: Dot Reed red glasses
    (180, 116, 132),  # 9: Dot Reed dusty-rose bow
    (244, 164, 44),   # 10: Chip & Seymour amber phosphor / Area A bar
    (72, 108, 144),   # 11: Wes Weaver slate-blue case / HUD bevel
    (136, 240, 164),  # 12: Wes Weaver mint CRT face
    (68, 68, 68),     # 13: Chip charcoal case / dark bezel
    (184, 84, 48),    # 14: Wes rust beanie / copper accents
    (44, 216, 104),   # 15: Area B emerald gate-open bar
]


def rgb_to_genesis_cram(r, g, b):
    r3 = min(7, (r + 18) // 36)
    g3 = min(7, (g + 18) // 36)
    b3 = min(7, (b + 18) // 36)
    return (b3 << 9) | (g3 << 5) | (r3 << 1)


def build_pal256_to_cram4_lut():
    pal256 = build_classick_palette()
    lut = bytearray(256)
    for idx, (r, g, b) in enumerate(pal256):
        if idx == 255:
            lut[idx] = 0
            continue
        best_c, best_d = 1, 1 << 30
        for ci in range(1, 16):
            cr, cg, cb = GENESIS_HUD_PALETTE_RGB[ci]
            d = (r - cr) ** 2 * 3 + (g - cg) ** 2 * 4 + (b - cb) ** 2 * 2
            if d < best_d:
                best_d, best_c = d, ci
        lut[idx] = best_c
    return bytes(lut)


def emit_le32_read(a: Asm68k, an: int, dst_dn: int, tmp_dn: int):
    a.clr_l(dst_dn)
    a.clr_l(tmp_dn)
    a.move_b_postinc_dn(an, dst_dn)
    a.move_b_postinc_dn(an, tmp_dn)
    a.lsl_l(8, tmp_dn)
    a.add_l(tmp_dn, dst_dn)
    a.clr_l(tmp_dn)
    a.move_b_postinc_dn(an, tmp_dn)
    a.lsl_l(8, tmp_dn)
    a.lsl_l(8, tmp_dn)
    a.add_l(tmp_dn, dst_dn)
    a.clr_l(tmp_dn)
    a.move_b_postinc_dn(an, tmp_dn)
    a.lsl_l(8, tmp_dn)
    a.lsl_l(8, tmp_dn)
    a.lsl_l(8, tmp_dn)
    a.add_l(tmp_dn, dst_dn)


def build_z80_sound_driver(abi):
    """Genesis Z80A sound driver: listens on 68000 mailbox (0x6000), drives YM2612 FM + SN76489 PSG."""
    z = AsmZ80(0x0000, 0x2000)
    mbox = abi["z80_mbox_addr"]

    z.label("start")
    z.di()
    z.ld_sp_imm(0x1FF0)
    z.ld_a_imm(0x00)
    z.ld_mem_a(0x1F00)  # last handled cmd

    # Silence PSG channels initially
    z.psg_write(0x9F)
    z.psg_write(0xBF)
    z.psg_write(0xDF)
    z.psg_write(0xFF)

    z.label("poll_loop")
    z.ld_a_mem(mbox)
    z.or_a()
    z.jr_z("poll_loop")
    z.ld_b_imm(0)
    # Compare with last handled cmd
    z.ld_hl_imm(0x1F00)
    # CP (HL) not needed: load prev in B? Even simpler: store new in C, load prev in A, compare!
    z.ld_mem_a(0x1F01)  # pending cmd
    z.ld_a_mem(0x1F00)
    z.ld_hl_imm(0x1F01)
    # If pending == 1 and prev == 0 -> ambient; if pending == 2 and prev != 2 -> gate open
    z.ld_a_mem(0x1F01)
    z.cp_imm(0x01)
    z.jr_z("check_cmd1")
    z.cp_imm(0x02)
    z.jp_z("check_cmd2")
    z.jr("poll_loop")

    z.label("check_cmd1")
    z.ld_a_mem(0x1F00)
    z.cp_imm(0x01)
    z.jr_z("poll_loop")
    z.cp_imm(0x02)
    z.jr_z("poll_loop")
    z.ld_a_imm(0x01)
    z.ld_mem_a(0x1F00)
    # YM2612 Ch0: Area A low industrial sluice drone (FM)
    z.ym_write(0x28, 0x00)  # key off ch0
    z.ym_write(0xB0, 0x04)  # alg 4
    z.ym_write(0x30, 0x01)  # op1 MUL=1
    z.ym_write(0x38, 0x01)  # op3 MUL=1
    z.ym_write(0x40, 0x1E)  # op1 TL=30 (modulator)
    z.ym_write(0x48, 0x12)  # op3 TL=18 (carrier)
    z.ym_write(0xA4, 0x12)  # Block 2, FNUM hi=2
    z.ym_write(0xA0, 0x40)  # FNUM lo=0x40
    z.ym_write(0x28, 0xF0)  # Key On Ch0
    # SN76489 Ch0: soft ambient hum tone
    z.psg_write(0x88)       # Ch0 period lo=8
    z.psg_write(0x1A)       # Ch0 period hi=0x1A -> period=0x1A8 (~260 Hz)
    z.psg_write(0x98)       # Ch0 atten=8 (moderate)
    # Ack back to 68000
    z.ld_a_imm(0x51)
    z.ld_mem_a(mbox)
    z.jp("poll_loop")

    z.label("check_cmd2")
    z.ld_a_mem(0x1F00)
    z.cp_imm(0x02)
    z.jp_z("poll_loop")
    z.ld_a_imm(0x02)
    z.ld_mem_a(0x1F00)
    # YM2612 Ch0 & Ch1: Area B rising sluice motor chord (rich 2-ch FM!)
    z.ym_write(0x28, 0x00)
    z.ym_write(0x28, 0x01)
    z.ym_write(0xB0, 0x04)
    z.ym_write(0x30, 0x02)  # op1 MUL=2
    z.ym_write(0x38, 0x01)  # op3 MUL=1
    z.ym_write(0x40, 0x12)  # stronger FM modulation
    z.ym_write(0x48, 0x0A)  # louder carrier
    z.ym_write(0xA4, 0x1A)  # Block 3, FNUM hi=2
    z.ym_write(0xA0, 0xA0)
    z.ym_write(0x28, 0xF0)  # Key On Ch0

    z.ym_write(0xB1, 0x04)
    z.ym_write(0x31, 0x03)
    z.ym_write(0x39, 0x01)
    z.ym_write(0x41, 0x16)
    z.ym_write(0x49, 0x0E)
    z.ym_write(0xA5, 0x1B)  # Block 3, FNUM hi=3 (fifth harmonic)
    z.ym_write(0xA1, 0x50)
    z.ym_write(0x28, 0xF1)  # Key On Ch1

    # SN76489 Ch0 + Ch1 + Noise: bright pressure-plate activation chord!
    z.psg_write(0x80)       # Ch0 period lo=0
    z.psg_write(0x0E)       # period=0x0E0 (~499 Hz)
    z.psg_write(0x93)       # atten=3 (crisp)
    z.psg_write(0xA2)       # Ch1 period lo=2
    z.psg_write(0x0B)       # period=0x0B2 (~628 Hz major third)
    z.psg_write(0xB4)       # atten=4
    z.psg_write(0xE5)       # White noise medium rate
    z.psg_write(0xF9)       # Noise atten=9

    # Ack back to 68000
    z.ld_a_imm(0x52)
    z.ld_mem_a(mbox)
    z.jp("poll_loop")

    return z.link()


def build_nes_sound_driver(abi):
    """NES 2A03 sound driver: polls 68000 mailbox ($5000), drives NES APU pulse + noise water channel."""
    a = Asm6502(0x8000, 0x8000)
    mbox = abi["nes_mbox_addr"]
    apu = abi["nes_apu_base"]

    a.label("reset")
    a.sei()
    a.cld()
    a.ldx_imm(0xFF)
    a.txs()
    a.lda_imm(0x00)
    a.sta_zp(0x10)  # last cmd handled
    # Enable APU frame counter 5-step (no IRQ)
    a.lda_imm(0xC0)
    a.sta_abs(apu + 0x17)
    a.lda_imm(0x00)
    a.sta_abs(apu + 0x15)

    a.label("poll")
    a.lda_abs(mbox)
    a.beq("poll")
    a.cmp_zp(0x10)
    a.beq("poll")
    a.sta_zp(0x10)
    a.cmp_imm(0x02)
    a.beq("cmd_gate_rush")

    # Cmd 1: Area A gentle sluice water trickle (Pulse 1 + Noise)
    a.lda_imm(0x09)          # Enable Pulse1 + Noise
    a.sta_abs(apu + 0x15)
    a.lda_imm(0xB4)          # Duty 50%, constant vol 4
    a.sta_abs(apu + 0x00)
    a.lda_imm(0x00)
    a.sta_abs(apu + 0x01)
    a.lda_imm(0xC0)          # Period lo
    a.sta_abs(apu + 0x02)
    a.lda_imm(0xF9)          # Period hi=1, max length
    a.sta_abs(apu + 0x03)
    a.lda_imm(0x34)          # Noise constant vol 4
    a.sta_abs(apu + 0x0C)
    a.lda_imm(0x0A)          # Water hiss noise period
    a.sta_abs(apu + 0x0E)
    a.lda_imm(0xF8)          # Load noise length
    a.sta_abs(apu + 0x0F)
    a.lda_imm(0x61)          # Ack cmd 1
    a.sta_abs(mbox)
    a.jmp("poll")

    a.label("cmd_gate_rush")
    # Cmd 2: Area B rising gate water-channel rush + bright dual-pulse arpeggio!
    a.lda_imm(0x0B)          # Enable Pulse1 + Pulse2 + Noise
    a.sta_abs(apu + 0x15)
    a.lda_imm(0xB9)          # Pulse 1: duty 50%, constant vol 9
    a.sta_abs(apu + 0x00)
    a.lda_imm(0x00)
    a.sta_abs(apu + 0x01)
    a.lda_imm(0x6C)          # ~440 Hz
    a.sta_abs(apu + 0x02)
    a.lda_imm(0xF8)
    a.sta_abs(apu + 0x03)
    a.lda_imm(0x78)          # Pulse 2: duty 25%, constant vol 8
    a.sta_abs(apu + 0x04)
    a.lda_imm(0x00)
    a.sta_abs(apu + 0x05)
    a.lda_imm(0x50)          # ~587 Hz (fifth)
    a.sta_abs(apu + 0x06)
    a.lda_imm(0xF8)
    a.sta_abs(apu + 0x07)
    a.lda_imm(0x39)          # Noise: louder water rush vol 9
    a.sta_abs(apu + 0x0C)
    a.lda_imm(0x06)          # Crisp water splash rate
    a.sta_abs(apu + 0x0E)
    a.lda_imm(0xF8)
    a.sta_abs(apu + 0x0F)
    a.lda_imm(0x62)          # Ack cmd 2
    a.sta_abs(mbox)
    a.jmp("poll")

    return a.link("reset")


def build_sh4_sluice_3d():
    """Hitachi SH-4 32-bit RISC guest: Host_Init (real WAD2 parser) + Sys_FloatTime (TMU0) + live 320x176 3D renderer."""
    s = AsmSh4(SH4_SDRAM_BASE, 0x2000)

    # =========================================================================
    # Entry: Host_Init — parses classick_quake.wad at 0x0C020000 in Dreamcast SDRAM
    # =========================================================================
    s.label("Host_Init")
    s.mov_l_imm32(SH4_MAILBOX_BASE, 14)   # R14 = mailbox base (0x0C002000)
    s.mov_l_imm32(SH4_WAD_BASE, 8)        # R8  = WAD2 base (0x0C020000)
    s.mov_l_ld(8, 1)                      # R1  = wad magic ('WAD2' = 0x32444157)
    s.mov_l_st_disp(1, 5, 14)             # [0x0C002014] = wad_magic

    s.mov_l_ld_disp(1, 8, 9)              # R9  = numlumps
    s.mov_l_ld_disp(2, 8, 10)             # R10 = infotableofs
    s.add_r(8, 10)                        # R10 = &dir[0]

    # Walk directory entries to resolve PALETTE, W_SLUICE_WALL, W_SLUICE_GATE, W_CURT, W_DOT, W_LOGO
    s.label("wad_dir_loop")
    s.cmp_pl(9)
    s.bf("wad_dir_done")
    s.mov_l_ld_disp(0, 10, 1)             # R1 = filepos
    s.add_r(8, 1)                         # R1 = wad_base + filepos
    s.mov_l_ld_disp(4, 10, 2)             # R2 = name[0..3]
    s.mov_l_ld_disp(6, 10, 3)             # R3 = name[8..11]

    # Check 'pale' (0x656C6170) -> palette
    s.mov_l_imm32(0x656C6170, 4)
    s.cmp_eq(4, 2)
    s.bf("chk_wall")
    s.mov_l_st_disp(1, 6, 14)             # [0x0C002018] = pal_addr
    s.bra("wad_next")
    s.nop()

    # Check 'w_sl' (0x6C735F77) -> w_sluice_wall ('_wal' = 0x6C61775F) or w_sluice_gate ('_gat' = 0x7461675F)
    s.label("chk_wall")
    s.mov_l_imm32(0x6C735F77, 4)
    s.cmp_eq(4, 2)
    s.bf("chk_curt")
    s.mov_r(1, 5)
    s.add_imm(40, 5)                      # skip 40-byte miptex_t header -> mip0 pixels
    s.mov_l_imm32(0x6C61775F, 4)          # '_wal'
    s.cmp_eq(4, 3)
    s.bf("chk_gate")
    s.mov_l_st_disp(5, 7, 14)             # [0x0C00201C] = wall_tex
    s.bra("wad_next")
    s.nop()

    s.label("chk_gate")
    s.mov_l_imm32(0x7461675F, 4)          # '_gat'
    s.cmp_eq(4, 3)
    s.bf("wad_next")
    s.mov_l_st_disp(5, 8, 14)             # [0x0C002020] = gate_tex
    s.bra("wad_next")
    s.nop()

    # Jump over literal pool 1
    s.bra("chk_curt")
    s.nop()
    s.flush_pool()

    s.label("chk_curt")
    s.mov_r(1, 5)
    s.add_imm(40, 5)
    s.mov_l_imm32(0x75635F77, 4)          # 'w_cu'
    s.cmp_eq(4, 2)
    s.bf("chk_dot")
    s.mov_l_st_disp(5, 9, 14)             # [0x0C002024] = curt_tex
    s.bra("wad_next")
    s.nop()

    s.label("chk_dot")
    s.mov_l_imm32(0x6F645F77, 4)          # 'w_do'
    s.cmp_eq(4, 2)
    s.bf("chk_logo")
    s.mov_l_st_disp(5, 10, 14)            # [0x0C002028] = dot_tex
    s.bra("wad_next")
    s.nop()

    s.label("chk_logo")
    s.mov_l_imm32(0x6F6C5F77, 4)          # 'w_lo'
    s.cmp_eq(4, 2)
    s.bf("wad_next")
    s.mov_l_st_disp(5, 11, 14)            # [0x0C00202C] = logo_tex

    s.label("wad_next")
    s.add_imm(32, 10)
    s.add_imm(-1, 9)
    s.bra("wad_dir_loop")
    s.nop()

    s.label("wad_dir_done")
    # Signal SH-4 Host_Init ready ('Q' = 0x51 at 0x0C002000)
    s.mov_imm(0x51, 0)
    s.mov_b_st(0, 14)
    # Initialize last_rendered_gate = 0xFF so Frame 0 (Area A) renders immediately!
    s.mov_imm(-1, 6)                      # R6 = last_rendered_gate_state (saved across Host_Frame!)
    s.mov_imm(0, 7)                       # R7 = frame_count

    # =========================================================================
    # Host_Frame Loop — Sys_FloatTime (TMU0) + Sluice simulation + 3D Render
    # =========================================================================
    s.label("Host_Frame")
    s.mov_l_imm32(SH4_MAILBOX_BASE, 14)
    s.mov_l_imm32(SH4_TMU0_ADDR, 1)
    s.mov_l_ld(1, 2)                      # Sys_FloatTime: read dreamcast.tmu0 microseconds
    s.mov_l_st_disp(2, 2, 14)             # [0x0C002008] = sh4_last_tmu0_us

    # Check m68k_gate_open byte at 0x0C002003
    s.mov_r(14, 1)
    s.add_imm(3, 1)
    s.mov_b_ld(1, 2)
    s.extu_b(2, 2)                        # R2 = gate_open (0 or 1)
    s.cmp_eq(6, 2)
    s.bf("do_render_frame")
    # Nothing changed -> low-power SH-4 SLEEP waiting for 68000 Area B transition
    s.sleep()
    s.bra("Host_Frame")
    s.nop()

    s.bra("do_render_frame")
    s.nop()
    s.flush_pool()

    s.label("do_render_frame")
    s.mov_r(2, 6)                         # update last_rendered_gate_state
    # Save R6, R7 on stack across R_RenderSluice3D
    s.mov_l_st_dec(6, 15)
    s.mov_l_st_dec(7, 15)

    # Set player_z & gate_lift based on gate_open (R2)
    s.mov_imm(0, 3)                       # player_z = 0 (Area A)
    s.mov_imm(0, 4)                       # gate_lift = 0 (closed)
    s.cmp_pl(2)
    s.bf("store_sim_state")
    s.mov_imm(24, 3)                      # player_z = 24 (stepped forward onto pressure plate!)
    s.mov_imm(52, 4)                      # gate_lift = 52 (iron sluice gate raised open!)

    s.label("store_sim_state")
    s.mov_l_st_disp(3, 3, 14)             # [0x0C00200C] = sh4_player_z
    s.mov_l_st_disp(4, 4, 14)             # [0x0C002010] = sh4_gate_lift

    # Populate SH4_RENDER_STATE (0x0C002100)
    s.mov_l_imm32(SH4_RENDER_STATE, 1)
    s.mov_l_imm32(SH4_VRAM_BASE, 5)
    s.mov_l_st_disp(5, 0, 1)              # +0x00 vram_ptr
    s.mov_l_st_disp(3, 1, 1)              # +0x04 player_z
    s.mov_l_st_disp(4, 2, 1)              # +0x08 gate_lift
    # back_half_w = 72 + player_z (Area A: 72, Area B: 96)
    s.mov_imm(72, 5)
    s.add_r(3, 5)
    s.mov_l_st_disp(5, 3, 1)              # +0x0C back_half_w
    # back_half_h = 44 + (player_z >> 1) (Area A: 44, Area B: 56)
    s.mov_r(3, 0)
    s.shlr(0)
    s.add_imm(44, 0)
    s.mov_l_st_disp(0, 4, 1)              # +0x10 back_half_h
    # gate_bottom_y = 88 + back_half_h - gate_lift
    s.mov_r(0, 5)
    s.add_imm(88, 5)
    s.sub_r(4, 5)
    s.mov_l_st_disp(5, 5, 1)              # +0x14 gate_bottom_y
    # inv_back_w & inv_back_h for 0..63 UV scaling: (dx * inv) >> 10
    # Area A: 65536 / 144 = 455, 65536 / 88 = 744; Area B: 65536 / 192 = 341, 65536 / 112 = 585
    s.cmp_pl(2)
    s.bt("inv_area_b")
    s.mov_l_imm32(455, 5)
    s.mov_l_st_disp(5, 6, 1)              # +0x18 inv_back_w
    s.mov_l_imm32(744, 5)
    s.mov_l_st_disp(5, 7, 1)              # +0x1C inv_back_h
    s.bra("call_render")
    s.nop()

    s.label("inv_area_b")
    s.mov_l_imm32(341, 5)
    s.mov_l_st_disp(5, 6, 1)
    s.mov_l_imm32(585, 5)
    s.mov_l_st_disp(5, 7, 1)

    s.label("call_render")
    s.bsr("R_RenderSluice3D")
    s.nop()

    # Restore R7 (frame_count), R6 (last_gate) and increment frame_count
    s.mov_l_ld_inc(15, 7)
    s.mov_l_ld_inc(15, 6)
    s.add_imm(1, 7)
    s.mov_l_imm32(SH4_MAILBOX_BASE, 14)
    s.mov_l_st_disp(7, 1, 14)             # [0x0C002004] = sh4_frame_count
    s.bra("Host_Frame")
    s.nop()
    s.flush_pool()

    # =========================================================================
    # R_RenderSluice3D: Genuine 320x176 perspective 3D software renderer on SH-4
    # Reads live WAD2 textures (W_SLUICE_WALL, W_SLUICE_GATE, W_CURT, W_DOT, W_LOGO)
    # and PALETTE from Dreamcast SDRAM, outputs RGB24 pixels to Dreamcast VRAM.
    # Register map during loops:
    #   R14 = SH4_RENDER_STATE (0x0C002100)
    #   R13 = vram_ptr
    #   R12 = x (0..319)
    #   R11 = pal_addr
    #   R10 = SH4_RECIP_TABLE (0x0C004000)
    #   R9  = SH4_MAILBOX_BASE + 0x18 (texture pointers: +0=pal, +4=wall, +8=gate, +12=curt, +16=dot, +20=logo)
    # =========================================================================
    s.label("R_RenderSluice3D")
    s.sts_l_pr_dec(15)
    s.mov_l_imm32(SH4_RENDER_STATE, 14)
    s.mov_l_imm32(SH4_RECIP_TABLE, 10)
    s.mov_l_imm32(SH4_MAILBOX_BASE + 0x18, 9)
    s.mov_l_ld_disp(0, 9, 11)             # R11 = pal_addr
    s.mov_l_ld_disp(0, 14, 13)            # R13 = vram_ptr (0x05000000)

    s.mov_imm(0, 0)
    s.mov_l_st_disp(0, 8, 14)             # +0x20 cur_y = 0

    s.label("loop_y")
    s.mov_l_ld_disp(8, 14, 1)             # R1 = y
    s.mov_l_imm32(176, 2)
    s.cmp_ge(2, 1)                        # y >= 176?
    s.bf("y_body")
    s.lds_l_inc_pr(15)
    s.rts()
    s.nop()

    s.label("y_body")
    # dy = y - 88; ady = abs(dy)
    s.mov_r(1, 2)
    s.add_imm(-88, 2)                     # R2 = dy
    s.mov_l_st_disp(2, 9, 14)             # +0x24 cur_dy
    s.mov_r(2, 3)
    s.cmp_pz(3)
    s.bt("ady_pos")
    s.neg(3, 3)
    s.label("ady_pos")
    s.mov_l_st_disp(3, 10, 14)            # +0x28 cur_ady
    # cur_inv_y = recip[ady]
    s.mov_r(3, 0)
    s.shll2(0)
    s.mov_l_ld_r0(10, 4)
    s.mov_l_st_disp(4, 11, 14)            # +0x2C cur_inv_y

    s.mov_imm(0, 12)                      # x = 0

    s.label("loop_x")
    s.mov_l_imm32(320, 0)
    s.cmp_ge(0, 12)                       # x >= 320?
    s.bf("x_body")
    s.bra("next_y")
    s.nop()
    s.label("x_body")

    # dx = x - 160; adx = abs(dx) -> R5=dx, R6=adx
    s.mov_l_imm32(160, 0)
    s.mov_r(12, 5)
    s.sub_r(0, 5)                         # R5 = dx
    s.mov_r(5, 6)
    s.cmp_pz(6)
    s.bt("adx_pos")
    s.neg(6, 6)
    s.label("adx_pos")

    # 1. Test Front Gate / Inner Chamber: adx < back_half_w AND ady < back_half_h
    s.mov_l_ld_disp(3, 14, 1)             # R1 = back_half_w
    s.cmp_ge(1, 6)                        # adx >= back_half_w?
    s.bt("not_front")
    s.mov_l_ld_disp(4, 14, 2)             # R2 = back_half_h
    s.mov_l_ld_disp(10, 14, 3)            # R3 = ady
    s.cmp_ge(2, 3)                        # ady >= back_half_h?
    s.bt("not_front")

    # Hit front wall box! u = ((dx + back_half_w) * inv_back_w) >> 10
    s.mov_r(5, 2)
    s.add_r(1, 2)                         # dx + back_half_w
    s.mov_l_ld_disp(6, 14, 0)             # inv_back_w
    s.mul_l(0, 2)
    s.sts_macl(2)
    s.mov_imm(-10, 0)
    s.shld(0, 2)                          # R2 = u (0..63)

    # Check y < gate_bottom_y -> Sluice Gate vs Revealed ClasSICK Chamber!
    s.mov_l_ld_disp(8, 14, 3)             # R3 = y
    s.mov_l_ld_disp(5, 14, 4)             # R4 = gate_bottom_y
    s.cmp_ge(4, 3)                        # y >= gate_bottom_y -> inner chamber!
    s.bt("hit_chamber")

    # Hit Sluice Gate (W_SLUICE_GATE): v = ((y + gate_lift - (88 - back_half_h)) * inv_back_h) >> 10
    s.mov_l_ld_disp(2, 14, 0)             # gate_lift
    s.add_r(0, 3)                         # y + gate_lift
    s.mov_l_ld_disp(4, 14, 0)             # back_half_h
    s.add_r(0, 3)
    s.add_imm(-88, 3)                     # y + gate_lift - 88 + back_half_h
    s.mov_l_ld_disp(7, 14, 0)             # inv_back_h
    s.mul_l(0, 3)
    s.sts_macl(3)
    s.mov_imm(-10, 0)
    s.shld(0, 3)                          # R3 = v (0..63)
    s.mov_l_ld_disp(2, 9, 1)              # R1 = gate_tex (W_SLUICE_GATE)
    s.mov_l_imm32(228, 4)                 # bright industrial lighting on gate
    s.bra("sample_tex")
    s.nop()

    s.bra("hit_chamber")
    s.nop()
    s.flush_pool()

    # Revealed illuminated ClasSICK chamber behind rising gate (w_logo is 128x32 miptex)!
    s.label("hit_chamber")
    # u2 (0..127) = (u & 63) * 2; v (0..31) = ((y - gate_bottom_y) * 39) >> 6
    s.mov_r(2, 0)
    s.and_imm_r0(63)
    s.shll(0)
    s.mov_r(0, 2)                         # u2 = 0..126
    s.mov_l_ld_disp(8, 14, 3)             # R3 = y
    s.mov_l_ld_disp(5, 14, 0)             # R0 = gate_bottom_y
    s.sub_r(0, 3)                         # R3 = y - gate_bottom_y (0..51)
    s.mov_imm(39, 0)
    s.mul_l(0, 3)
    s.sts_macl(3)
    s.mov_imm(-6, 0)
    s.shld(0, 3)                          # R3 = v (0..31)
    s.mov_l_ld_disp(5, 9, 1)              # R1 = logo_tex (w_logo 128x32)
    s.mov_l_imm32(255, 4)                 # full illumination!
    s.mov_r(3, 0)
    s.and_imm_r0(31)
    s.shll2(0)
    s.shll2(0)
    s.shll2(0)
    s.shll(0)                             # (v & 31) * 128
    s.add_r(2, 0)                         # R0 = 128-stride tex_off inside 128x32 w_logo
    s.bra("sample_tex_by_r0")
    s.nop()

    # 2. Not front box -> compare frustum diagonal: adx * 11 >= ady * 18 -> Side Wall vs Floor/Ceiling
    s.label("not_front")
    s.mov_imm(11, 0)
    s.mul_l(0, 6)
    s.sts_macl(1)                         # R1 = adx * 11
    s.mov_l_ld_disp(10, 14, 2)            # R2 = ady
    s.mov_imm(18, 0)
    s.mul_l(0, 2)
    s.sts_macl(2)                         # R2 = ady * 18
    s.cmp_ge(2, 1)                        # adx*11 >= ady*18?
    s.bt("hit_side_wall")
    s.bra("hit_floor_ceil")
    s.nop()
    s.label("hit_side_wall")

    # Side Wall (Left if dx < 0, Right if dx >= 0)
    s.mov_r(6, 0)
    s.shll2(0)
    s.mov_l_ld_r0(10, 7)                  # R7 = inv_x = recip[adx]
    # z_raw = ((160 * inv_x) >> 11) + player_z
    s.mov_l_imm32(160, 0)
    s.mul_l(0, 7)
    s.sts_macl(2)
    s.mov_imm(-11, 0)
    s.shld(0, 2)
    s.mov_l_ld_disp(1, 14, 0)             # player_z
    s.add_r(0, 2)                         # R2 = u_raw (perspective depth)
    # v = 32 + ((dy * 52 * inv_x) >> 16)
    s.mov_l_ld_disp(9, 14, 3)             # R3 = dy
    s.mov_imm(52, 0)
    s.mul_l(0, 3)
    s.sts_macl(3)
    s.mul_l(7, 3)
    s.sts_macl(3)
    s.mov_imm(-16, 0)
    s.shad(0, 3)
    s.add_imm(32, 3)                      # R3 = v (0..63)

    # Distance fog shade: min(248, 84 + adx)
    s.mov_r(6, 4)
    s.add_imm(84, 4)
    s.mov_l_imm32(248, 0)
    s.cmp_gt(0, 4)
    s.bf("wall_shade_ok")
    s.mov_r(0, 4)
    s.label("wall_shade_ok")

    # Poster bay along the corridor: u_raw in [44..75] and v in [14..49] -> W_CURT (left) / W_DOT (right)!
    s.mov_l_ld_disp(1, 9, 1)              # default R1 = wall_tex (W_SLUICE_WALL)
    s.mov_imm(44, 0)
    s.cmp_ge(0, 2)                        # u_raw >= 44?
    s.bf("wall_done")
    s.mov_imm(76, 0)
    s.cmp_ge(0, 2)                        # u_raw >= 76?
    s.bt("wall_done")
    s.mov_imm(14, 0)
    s.cmp_ge(0, 3)                        # v >= 14?
    s.bf("wall_done")
    s.mov_imm(50, 0)
    s.cmp_ge(0, 3)                        # v >= 50?
    s.bt("wall_done")
    # Inside ClasSICK wall poster! Remap u = (u_raw - 44) << 1, v = (v - 14) * 2 (approx 0..63)
    s.add_imm(-44, 2)
    s.shll(2)
    s.add_imm(-14, 3)
    s.shll(3)
    s.cmp_pz(5)                           # dx >= 0 -> Right wall (W_DOT), dx < 0 -> Left wall (W_CURT)
    s.bt("right_poster")
    s.mov_l_ld_disp(3, 9, 1)              # R1 = curt_tex (W_CURT)
    s.bra("poster_lit")
    s.nop()
    s.label("right_poster")
    s.mov_l_ld_disp(4, 9, 1)              # R1 = dot_tex (W_DOT)
    s.label("poster_lit")
    s.add_imm(28, 4)                      # slight poster highlight
    s.mov_l_imm32(255, 0)
    s.cmp_gt(0, 4)
    s.bf("wall_done")
    s.mov_r(0, 4)

    s.label("wall_done")
    s.bra("sample_tex")
    s.nop()
    s.flush_pool()

    # 3. Ceiling (dy < 0) or Sluice Water Channel / Floor (dy >= 0)
    s.label("hit_floor_ceil")
    s.mov_l_ld_disp(11, 14, 7)            # R7 = cur_inv_y = recip[ady]
    # z = ((96 * inv_y) >> 11) + player_z -> R3
    s.mov_imm(96, 0)
    s.mul_l(0, 7)
    s.sts_macl(3)
    s.mov_imm(-11, 0)
    s.shld(0, 3)
    s.mov_l_ld_disp(1, 14, 0)             # player_z
    s.add_r(0, 3)                         # R3 = z (perspective depth along corridor)

    # lateral u = 32 + ((dx * 28 * inv_y) >> 16) -> R2
    s.mov_imm(28, 0)
    s.mul_l(0, 5)
    s.sts_macl(2)
    s.mul_l(7, 2)
    s.sts_macl(2)
    s.mov_imm(-16, 0)
    s.shad(0, 2)
    s.add_imm(32, 2)                      # R2 = u (centered at 32)

    # Distance shade: 56 + ady * 2
    s.mov_l_ld_disp(10, 14, 4)            # R4 = ady
    s.shll(4)
    s.add_imm(56, 4)
    s.mov_l_imm32(236, 0)
    s.cmp_gt(0, 4)
    s.bf("fc_shade_ok")
    s.mov_r(0, 4)
    s.label("fc_shade_ok")

    s.mov_l_ld_disp(9, 14, 0)             # dy
    s.cmp_pz(0)                           # dy >= 0 -> Floor!
    s.bt("hit_floor")

    # Ceiling: industrial stone + glowing overhead light panels down center (u in [26..38] and (z&15) < 5)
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
    # Warm industrial overhead lamp RGB
    s.mov_l_imm32(252, 5)
    s.mov_l_imm32(236, 6)
    s.mov_l_imm32(180, 7)
    s.bra("write_rgb")
    s.nop()

    s.label("ceil_stone")
    s.mov_l_ld_disp(1, 9, 1)              # wall_tex (W_SLUICE_WALL)
    s.shlr(4)                             # darker vaulted ceiling
    s.add_imm(24, 4)
    s.bra("sample_tex")
    s.nop()

    # Floor: center sluice water channel (u in [20..44]) + amber pressure plate near gate + stone walkways!
    s.label("hit_floor")
    s.mov_imm(20, 0)
    s.cmp_ge(0, 2)
    s.bf("floor_stone")
    s.mov_imm(44, 0)
    s.cmp_ge(0, 2)
    s.bt("floor_stone")

    # Pressure plate slab across walkway right in front of gate (z in [54..66])
    s.mov_imm(54, 0)
    s.cmp_ge(0, 3)
    s.bf("sluice_water")
    s.mov_imm(68, 0)
    s.cmp_ge(0, 3)
    s.bt("sluice_water")
    # Pressure plate! Amber in Area A, bright glowing emerald in Area B!
    s.mov_l_ld_disp(2, 14, 0)             # gate_lift
    s.cmp_pl(0)
    s.bt("plate_active")
    s.mov_l_imm32(236, 5)                 # Amber pressure plate
    s.mov_l_imm32(156, 6)
    s.mov_l_imm32(36, 7)
    s.bra("write_rgb")
    s.nop()
    s.label("plate_active")
    s.mov_l_imm32(56, 5)                  # Glowing emerald activated plate
    s.mov_l_imm32(232, 6)
    s.mov_l_imm32(120, 7)
    s.bra("write_rgb")
    s.nop()

    s.bra("sluice_water")
    s.nop()
    s.flush_pool()

    # Shimmering teal-cyan Sluice water channel!
    s.label("sluice_water")
    s.mov_r(2, 0)
    s.xor_r(3, 0)
    s.and_imm_r0(7)
    s.shll2(0)                            # ripple highlight 0..28
    s.mov_imm(18, 5)                      # R
    s.add_r(0, 5)
    s.mov_imm(92, 6)                      # G
    s.add_r(0, 6)
    s.mov_l_imm32(138, 7)                 # B
    s.add_r(0, 7)
    # Apply distance shade R4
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
    s.mov_l_ld_disp(1, 9, 1)              # wall_tex
    s.bra("sample_tex")
    s.nop()

    # =========================================================================
    # Common Texel Fetch + Palette Lookup + Shade -> RGB24 Write to VRAM
    # Inputs: R1=tex_ptr (64x64), R2=u, R3=v, R4=shade (0..255)
    # =========================================================================
    s.label("sample_tex")
    s.mov_r(2, 0)
    s.and_imm_r0(63)
    s.mov_r(0, 2)                         # u &= 63
    s.mov_r(3, 0)
    s.and_imm_r0(63)
    s.shll2(0)
    s.shll2(0)
    s.shll2(0)                            # (v & 63) * 64
    s.add_r(2, 0)                         # R0 = tex_off
    s.label("sample_tex_by_r0")
    s.mov_b_ld_r0(1, 5)                   # R5 = pal_idx (sign-ext)
    s.extu_b(5, 5)                        # R5 = pal_idx (0..255)
    # pal_off = R5 * 3
    s.mov_r(5, 0)
    s.add_r(5, 0)
    s.add_r(5, 0)                         # R0 = pal_idx * 3
    s.mov_b_ld_r0(11, 5)
    s.extu_b(5, 5)                        # R
    s.add_imm(1, 0)
    s.mov_b_ld_r0(11, 6)
    s.extu_b(6, 6)                        # G
    s.add_imm(1, 0)
    s.mov_b_ld_r0(11, 7)
    s.extu_b(7, 7)                        # B

    # Shade RGB by R4 (0..255)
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

    s.add_imm(1, 12)                      # x++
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


def build_m68k_sluice_v2(abi):
    """68000 boot coordinator: PVS/R_MarkLeaves + WAD2 ClasSICK HUD on Genesis VDP + releases SH-4 + drives 3 audio CPUs."""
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

    a = Asm68k(abi["m68k_boot_rom_base"], abi["m68k_boot_rom_size"])
    a.reset_vectors(RAM_BASE + abi["m68k_work_ram_size"] - 4, "reset_entry")

    # Embed 256-byte WAD2 -> Genesis 4bpp CRAM LUT in ROM
    a.label("lut_table")
    a.emit_bytes(build_pal256_to_cram4_lut(), "DC.B pal256->cram4 LUT (256 bytes)")

    # =========================================================================
    # Subroutine: Quake_DecompressVis_Checked (same validated PVS engine as v1)
    # =========================================================================
    a.label("Quake_DecompressVis_Checked")
    a.move_l_an_dn(0, 1)
    a.tst_l(1)
    a.bcc("bne", "pvs_has_input")
    a.moveq(3, 2)
    a.label("pvs_null_loop")
    a.move_b_imm_postinc(0xFF, 1)
    a.dbra(2, "pvs_null_loop")
    a.moveq(0, 7)
    a.rts()

    a.label("pvs_has_input")
    a.move_l_an_dn(2, 6)
    a.movea_l_dn(6, 3)
    a.clr_l(1)
    a.clr_l(2)
    a.label("pvs_loop")
    a.cmpi_l(4, 2)
    a.bcc("bge", "pvs_commit")
    a.cmp_l(0, 1)
    a.bcc("bge", "pvs_err_trunc")
    a.clr_l(3)
    a.move_b_postinc_dn(0, 3)
    a.addq_l(1, 1)
    a.tst_b(3)
    a.bcc("beq", "pvs_zero_run")
    a.move_b_dn_postinc(3, 3)
    a.addq_l(1, 2)
    a.bcc("bra", "pvs_loop")

    a.label("pvs_zero_run")
    a.cmp_l(0, 1)
    a.bcc("bge", "pvs_err_trunc")
    a.clr_l(4)
    a.move_b_postinc_dn(0, 4)
    a.addq_l(1, 1)
    a.tst_b(4)
    a.bcc("beq", "pvs_err_zero")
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
    a.movea_l_dn(6, 3)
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
    # =========================================================================
    a.label("Quake_R_MarkLeaves")
    a.move_l_abs_dn(ADDR_VIEWLEAF, 0)
    a.move_l_abs_dn(ADDR_OLDVIEWLEAF, 1)
    a.cmp_l(1, 0)
    a.bcc("bne", "ml_recompute")
    a.move_l_abs_dn(ADDR_REUSE_COUNT, 2)
    a.addq_l(1, 2)
    a.move_l_dn_abs(2, ADDR_REUSE_COUNT)
    a.rts()

    a.label("ml_recompute")
    a.move_l_abs_dn(ADDR_VISFRAMECOUNT, 2)
    a.addq_l(1, 2)
    a.move_l_dn_abs(2, ADDR_VISFRAMECOUNT)
    a.move_l_dn_abs(0, ADDR_OLDVIEWLEAF)

    a.move_w_imm_abs(1, bank_reg)  # Select Dreamcast SDRAM Bank 1 (PVS rows)
    a.cmpi_l(1, 0)
    a.bcc("bne", "ml_area_b")
    a.movea_l_imm(ADDR_PVS_AREA_A, 0)
    a.moveq(4, 0)
    a.bcc("bra", "ml_do_decomp")
    a.label("ml_area_b")
    a.movea_l_imm(ADDR_PVS_AREA_B, 0)
    a.moveq(3, 0)

    a.label("ml_do_decomp")
    a.movea_l_imm(ADDR_PVS_OUT, 1)
    a.movea_l_imm(ADDR_PVS_SCRATCH, 2)
    a.bsr("Quake_DecompressVis_Checked")

    a.move_l_abs_dn(ADDR_VISFRAMECOUNT, 6)
    a.moveq(0, 0)
    a.label("ml_leaf_loop")
    a.cmpi_l(32, 0)
    a.bcc("bge", "ml_build_surf")
    a.move_l_dn_dn(0, 1)
    a.lsr_l(3, 1)
    a.movea_l_imm(ADDR_PVS_OUT, 0)
    a.adda_l(1, 0)
    a.clr_l(2)
    a.move_b_postinc_dn(0, 2)
    a.move_l_dn_dn(0, 3)
    a.andi_l(7, 3)
    a.moveq(1, 4)
    a.lsl_l_reg(3, 4)
    a.and_l(4, 2)
    a.tst_l(2)
    a.bcc("beq", "ml_next_leaf")
    a.move_l_dn_dn(0, 5)
    a.addq_l(4, 5)
    a.label("ml_walk_anc")
    a.tst_l(5)
    a.bcc("bmi", "ml_next_leaf")
    a.move_l_dn_dn(5, 3)
    a.add_l(3, 3)
    a.movea_l_imm(ADDR_NODE_VISFRAME, 1)
    a.adda_l(3, 1)
    a.clr_l(4)
    a.move_w_ind_dn(1, 4)
    a.cmp_l(6, 4)
    a.bcc("beq", "ml_next_leaf")
    a.move_w_dn_ind(6, 1)
    a.movea_l_imm(ADDR_NODE_PARENT, 2)
    a.adda_l(3, 2)
    a.move_w_ind_dn(2, 5)
    a.ext_l(5)
    a.bcc("bra", "ml_walk_anc")
    a.label("ml_next_leaf")
    a.addq_l(1, 0)
    a.bcc("bra", "ml_leaf_loop")

    a.label("ml_build_surf")
    a.clr_l(7)
    for node_idx, bit in [(4, 0), (5, 1), (6, 2), (35, 3)]:
        a.clr_l(4)
        a.move_w_abs_dn(ADDR_NODE_VISFRAME + node_idx * 2, 4)
        a.cmp_l(6, 4)
        a.bcc("bne", f"ml_skip_s{bit}")
        a.ori_l(1 << bit, 7)
        a.label(f"ml_skip_s{bit}")
    a.move_l_dn_abs(7, ADDR_SURFACE_MASK)
    a.rts()

    # =========================================================================
    # Subroutine: Draw_ClasSICK_HUD (paints rows 22..27 on Genesis VDP Plane A!)
    # Input: D0 = area_id (0=Area A CuRT + amber bar, 1=Area B Dot + emerald bar)
    # =========================================================================
    a.label("Draw_ClasSICK_HUD")
    a.move_l_dn_dn(0, 5)  # save area_id in D5

    # 1. Fill HUD background rows 22..27 (40 cols) with tile 1 (riveted gunmetal) and top bevel tile 2 on row 22
    for row in range(22, 28):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + row * 128)
        tile_word = 0x0002 if row == 22 else 0x0001
        a.moveq(39, 6)
        a.label(f"hud_bg_{row}")
        a.move_w_imm_abs(tile_word, vdp_data)
        a.dbra(6, f"hud_bg_{row}")

    # 2. Place active portrait (3x3 tiles at rows 24..26, cols 2..4):
    #    Area A -> FACE1 CuRT (tile base 4), Area B -> FACE2 Dot (tile base 13)
    a.moveq(4, 2)
    a.tst_l(5)
    a.bcc("beq", "hud_port_ok")
    a.moveq(13, 2)
    a.label("hud_port_ok")
    for tr in range(3):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + ((24 + tr) * 64 + 2) * 2)
        for tc in range(3):
            a.move_w_dn_abs(2, vdp_data)
            a.addq_l(1, 2)

    # 3. Place companion cast portraits on the right (Chip=FACE3 tile 22, Wes=FACE4 tile 31, Seymour=FACE5 tile 40)
    for col_start, tile_base in [(25, 22), (30, 31), (35, 40)]:
        t = tile_base
        for tr in range(3):
            emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + ((24 + tr) * 64 + col_start) * 2)
            for tc in range(3):
                a.move_w_imm_abs(t, vdp_data)
                t += 1

    # 4. Draw central Sluice Gate / Health status bar (rows 24..25, cols 7..22):
    #    Area A: 6 amber tiles (tile 3) + 10 dark tiles (tile 1)
    #    Area B: 16 bright emerald tiles (tile 49)
    a.tst_l(5)
    a.bcc("bne", "hud_bar_b")
    for row in (24, 25):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + (row * 64 + 7) * 2)
        for _ in range(6):
            a.move_w_imm_abs(0x0003, vdp_data)
        for _ in range(10):
            a.move_w_imm_abs(0x0001, vdp_data)
    a.rts()

    a.label("hud_bar_b")
    for row in (24, 25):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + (row * 64 + 7) * 2)
        for _ in range(16):
            a.move_w_imm_abs(0x0031, vdp_data)  # tile 49 = emerald bar
    a.rts()

    # =========================================================================
    # Reset Entry: Boot Coordinator Sequence
    # =========================================================================
    a.label("reset_entry")
    a.move_l_imm_abs(0x534C5532, ADDR_STATE_MAGIC)  # 'SLU2'
    a.move_l_imm_abs(0, ADDR_PLAYER_POS)
    a.move_l_imm_abs(1, ADDR_VIEWLEAF)
    a.move_l_imm_abs(0, ADDR_OLDVIEWLEAF)
    a.move_l_imm_abs(0, ADDR_VISFRAMECOUNT)
    a.move_l_imm_abs(0, ADDR_SURFACE_MASK)
    a.move_l_imm_abs(0, ADDR_GATE_TRIGGERED)
    a.move_l_imm_abs(0, ADDR_SPC_ACK_BYTE)
    a.move_l_imm_abs(0, ADDR_Z80_ACK_BYTE)
    a.move_l_imm_abs(0, ADDR_NES_ACK_BYTE)
    a.move_l_imm_abs(0, ADDR_SH4_RELEASED)
    a.move_l_imm_abs(0, ADDR_LAST_INPUT_CMD)
    a.move_l_imm_abs(0, ADDR_INPUT_CONSUMED)
    a.move_l_imm_abs(0, ADDR_REUSE_COUNT)
    a.move_l_imm_abs(0, ADDR_SELFTEST_FLAGS)

    # Clear node visframes & initialize BSP parent table
    for n in range(36):
        a.move_w_imm_abs(0, ADDR_NODE_VISFRAME + n * 2)
    parents = [-1, 0, 0, 1] + [1, 2, 1, 3, 2, 1] + [3] * 25 + [2]
    for n, p in enumerate(parents):
        a.move_w_imm_abs(p & 0xFFFF, ADDR_NODE_PARENT + n * 2)

    # Copy 256-byte WAD2->Genesis CRAM LUT to RAM
    a.movea_l_label("lut_table", 0)
    a.movea_l_imm(ADDR_PAL_LUT, 1)
    a.moveq(63, 2)
    a.label("copy_lut")
    a.move_l_postinc_dn(0, 3)
    a.move_l_dn_postinc(3, 1)
    a.dbra(2, "copy_lut")

    # Initialize Genesis VDP & load 16-color ClasSICK HUD CRAM palette
    a.move_w_imm_abs(0x8230, vdp_ctrl)  # Plane A = 0xC000
    a.move_w_imm_abs(0x8700, vdp_ctrl)  # BG = color 0
    a.move_w_imm_abs(0x8F02, vdp_ctrl)  # Auto-inc = 2
    emit_vdp_set_cram_write(a, vdp_ctrl, 0)
    for r, g, b in GENESIS_HUD_PALETTE_RGB:
        a.move_w_imm_abs(rgb_to_genesis_cram(r, g, b), vdp_data)

    # Upload solid HUD UI tiles:
    # Tile 0: dark BG, Tile 1: gunmetal panel (col 13 + col 1 border), Tile 2: top bevel (col 11/5),
    # Tile 3: amber bar (col 10), Tile 49 (0x31): emerald bar (col 15)
    emit_vdp_set_vram_write(a, vdp_ctrl, 0x0000)
    for _ in range(8):
        a.move_l_imm_abs(0x00000000, vdp_data)  # Tile 0
    # Tile 1: dark gunmetal HUD plate
    a.move_l_imm_abs(0x11111111, vdp_data)
    for _ in range(6):
        a.move_l_imm_abs(0x1DDDDDD1, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)
    # Tile 2: top metallic bevel
    a.move_l_imm_abs(0x55555555, vdp_data)
    a.move_l_imm_abs(0xBBBBBBBB, vdp_data)
    for _ in range(5):
        a.move_l_imm_abs(0xDDDDDDDD, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)
    # Tile 3: amber status bar segment
    a.move_l_imm_abs(0x11111111, vdp_data)
    for _ in range(6):
        a.move_l_imm_abs(0x1AAAAAA1, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)
    # Tile 49 (0x31 * 32 = 0x0620): bright emerald status bar segment
    emit_vdp_set_vram_write(a, vdp_ctrl, 49 * 32)
    a.move_l_imm_abs(0x11111111, vdp_data)
    for _ in range(6):
        a.move_l_imm_abs(0x1FFFFFF1, vdp_data)
    a.move_l_imm_abs(0x11111111, vdp_data)

    # Parse classick_quake.wad in Dreamcast SDRAM Banks 2-3 to locate FACE1..FACE5!
    a.move_w_imm_abs(2, bank_reg)
    a.movea_l_imm(XFER_BASE + 4, 0)
    emit_le32_read(a, 0, 1, 2)  # D1 = numlumps
    emit_le32_read(a, 0, 3, 2)  # D3 = infotableofs (in Bank 3 >= 0x10000)
    a.move_w_imm_abs(3, bank_reg)
    a.andi_l(0xFFFF, 3)
    a.movea_l_imm(XFER_BASE, 0)
    a.adda_l(3, 0)              # A0 = directory cursor in Bank 3
    a.movea_l_imm(ADDR_FACE_FILEPOS, 4)
    a.clr_l(6)                  # D6 = faces_loaded

    a.label("wad_scan")
    a.tst_l(1)
    a.bcc("beq", "wad_scan_done")
    a.move_l_an_dn(0, 5)
    a.movea_l_dn(5, 2)
    emit_le32_read(a, 2, 7, 2)  # D7 = filepos
    a.movea_l_dn(5, 2)
    a.moveq(16, 2)
    a.adda_l(2, 2)
    a.move_l_postinc_dn(2, 3)   # first 4 chars of lump name (big-endian 'face' = 0x66616365)
    a.cmpi_l(0x66616365, 3)
    a.bcc("bne", "wad_scan_next")
    a.move_l_dn_postinc(7, 4)
    a.addq_l(1, 6)
    a.label("wad_scan_next")
    a.moveq(32, 2)
    a.adda_l(2, 0)
    a.subq_l(1, 1)
    a.bcc("bra", "wad_scan")

    a.label("wad_scan_done")
    a.move_l_dn_abs(6, ADDR_WAD_FACES_LOADED)

    # Decode FACE1..FACE5 (each 24x24 qpic_t at Bank 2) into VDP tiles 4..48!
    a.move_w_imm_abs(2, bank_reg)
    emit_vdp_set_vram_write(a, vdp_ctrl, 4 * 32)  # Start at Tile 4 (45 tiles total)
    a.movea_l_imm(ADDR_FACE_FILEPOS, 4)
    a.moveq(4, 7)  # 5 faces (DBRA)
    a.label("face_loop")
    a.move_l_postinc_dn(4, 5)
    a.addq_l(8, 5)  # skip 8-byte qpic_t header -> 24x24 pixels
    a.movea_l_imm(XFER_BASE, 1)
    a.adda_l(5, 1)  # A1 = face pixel base
    a.moveq(0, 5)   # tile_row 0..2
    a.label("tr_loop")
    a.moveq(0, 6)   # tile_col 0..2
    a.label("tc_loop")
    a.moveq(0, 2)   # py 0..7
    a.label("py_loop")
    # row_off = (tile_row*8 + py)*24 + tile_col*8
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
    a.adda_l(0, 0)  # A0 = pixel row start (8 bytes)

    # Pack 8 pixels -> 2x uint16 words via RAM LUT
    for word_i in range(2):
        a.clr_l(3)
        for pix_i in range(4):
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

    # Paint initial Area A ClasSICK HUD on Genesis VDP
    a.moveq(0, 0)
    a.bsr("Draw_ClasSICK_HUD")

    # Run Quake PVS self-test (Area A + malformed rejection) & initial R_MarkLeaves
    a.move_w_imm_abs(1, bank_reg)
    a.move_l_imm_abs(0xAAAAAAAA, ADDR_PVS_GUARDED)
    a.move_l_imm_abs(0xCCCCCCCC, ADDR_PVS_GUARDED + 4)
    a.move_l_imm_abs(0x55555555, ADDR_PVS_GUARDED + 8)
    a.movea_l_imm(ADDR_PVS_MAL_TRUNC, 0)
    a.moveq(2, 0)
    a.movea_l_imm(ADDR_PVS_GUARDED + 4, 1)
    a.movea_l_imm(ADDR_PVS_SCRATCH, 2)
    a.bsr("Quake_DecompressVis_Checked")
    a.cmpi_l(-3, 7)
    a.bcc("bne", "st_after_trunc")
    a.move_l_abs_dn(ADDR_SELFTEST_FLAGS, 6)
    a.ori_l(1, 6)
    a.move_l_dn_abs(6, ADDR_SELFTEST_FLAGS)
    a.label("st_after_trunc")
    a.bsr("Quake_R_MarkLeaves")

    # Initialize shared Dreamcast SDRAM Bank 0 mailbox (Area A = 0, Gate = 0)
    a.move_w_imm_abs(0, bank_reg)
    a.move_b_imm_abs(0x00, XFER_BASE + 0x2001)
    a.move_b_imm_abs(0x00, XFER_BASE + 0x2002)
    a.move_b_imm_abs(0x00, XFER_BASE + 0x2003)

    # RELEASE DREAMCAST SH-4 FROM HARDWARE RESET! (board.sh4_reset_ctrl @ 0x400020)
    a.move_w_imm_abs(0x0001, sh4_rst)
    a.move_l_imm_abs(1, ADDR_SH4_RELEASED)

    # Dispatch initial Area A ambient audio cues to Z80A and NES 2A03
    a.move_b_imm_abs(0x01, z80_mbox)
    a.move_b_imm_abs(0x01, nes_mbox)

    # =========================================================================
    # Main Coordination Loop
    # =========================================================================
    a.label("main_loop")
    # Capture latest Z80A & NES 2A03 mailbox acks
    a.clr_l(0)
    a.move_b_abs_dn(z80_mbox, 0)
    a.tst_b(0)
    a.bcc("beq", "skip_z80_ack")
    a.move_l_dn_abs(0, ADDR_Z80_ACK_BYTE)
    a.label("skip_z80_ack")

    a.clr_l(0)
    a.move_b_abs_dn(nes_mbox, 0)
    a.tst_b(0)
    a.bcc("beq", "skip_nes_ack")
    a.move_l_dn_abs(0, ADDR_NES_ACK_BYTE)
    a.label("skip_nes_ack")

    a.clr_l(0)
    a.move_b_abs_dn(spc_p0, 0)
    a.tst_b(0)
    a.bcc("beq", "skip_spc_ack")
    a.move_l_dn_abs(0, ADDR_SPC_ACK_BYTE)
    a.label("skip_spc_ack")

    # Poll Atari 2600 6507 handshake latch
    a.clr_l(0)
    a.move_b_abs_dn(in_stat, 0)
    a.andi_l(1, 0)
    a.tst_l(0)
    a.bcc("beq", "main_loop")

    a.clr_l(1)
    a.move_b_abs_dn(in_data, 1)
    a.move_b_imm_abs(1, in_ack)
    a.move_l_dn_abs(1, ADDR_LAST_INPUT_CMD)
    a.move_l_abs_dn(ADDR_INPUT_CONSUMED, 2)
    a.addq_l(1, 2)
    a.move_l_dn_abs(2, ADDR_INPUT_CONSUMED)

    a.andi_l(0x10, 1)
    a.tst_l(1)
    a.bcc("beq", "main_loop")

    # Player moved forward -> advance into Area B!
    a.move_l_abs_dn(ADDR_PLAYER_POS, 3)
    a.addq_l(1, 3)
    a.move_l_dn_abs(3, ADDR_PLAYER_POS)
    a.move_l_abs_dn(ADDR_GATE_TRIGGERED, 4)
    a.tst_l(4)
    a.bcc("bne", "main_loop")

    # Trigger Area B transition across ALL 6 CPUs & 5 Sound Chips!
    a.move_l_imm_abs(2, ADDR_VIEWLEAF)
    a.move_l_imm_abs(1, ADDR_GATE_TRIGGERED)
    a.bsr("Quake_R_MarkLeaves")

    # 1. Update Genesis VDP HUD to Dot (FACE2) + bright emerald bar
    a.moveq(1, 0)
    a.bsr("Draw_ClasSICK_HUD")

    # 2. Notify Dreamcast SH-4 via shared SDRAM Bank 0 mailbox -> triggers 3D gate-open render!
    a.move_w_imm_abs(0, bank_reg)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2001)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2002)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2003)

    # 3. Dispatch gate-activation audio cues to SNES SPC700 (0x5A), Genesis Z80A (0x02), and NES 2A03 (0x02)!
    a.move_b_imm_abs(0x5A, spc_p0)
    a.move_b_imm_abs(0x02, z80_mbox)
    a.move_b_imm_abs(0x02, nes_mbox)
    a.bcc("bra", "main_loop")

    return a.link()


def build_all_v2(out_dir: Path, wad_path: Path = DEFAULT_WAD_PATH):
    out_dir.mkdir(parents=True, exist_ok=True)
    contract = json.loads(CONTRACT_V2_PATH.read_text(encoding="utf-8"))
    abi = contract["guest_abi"]

    # Ensure classick_quake.wad exists
    if not wad_path.exists():
        assets_repo = Path(r"C:\Repos\ClasSICK-Assets")
        build_wad(assets_repo, wad_path.parent)
    wad_bytes = wad_path.read_bytes()

    m68k_rom = build_m68k_sluice_v2(abi)
    a2600_rom = build_a2600_sluice(abi).link("reset")
    spc_asm, spc_brr = build_spc700_sluice(abi)
    spc_aram = spc_asm.link_aram("entry", brr_blocks=spc_brr)
    z80_bin = build_z80_sound_driver(abi)
    nes_rom = build_nes_sound_driver(abi)
    sh4_code = build_sh4_sluice_3d()

    # Build Dreamcast 16 MiB SDRAM image prefix (Banks 0..3 = 256 KiB):
    # - 0x00000..0x01FFF: SH-4 executable code
    # - 0x02000..0x02FFF: Shared mailbox & render telemetry (zeroed)
    # - 0x04000..0x043FF: 164 x uint32 LE perspective reciprocal table (65536 // max(d, 1))
    # - 0x10000..0x1003F: Quake PVS rows (Bank 1)
    # - 0x20000..0x3FFFF: Full live classick_quake.wad (Banks 2-3)
    dc_sdram = bytearray(0x40000)
    dc_sdram[0:len(sh4_code)] = sh4_code
    for d in range(164):
        val = 65536 if d == 0 else (65536 // d)
        struct.pack_into("<I", dc_sdram, 0x4000 + d * 4, val)
    # Bank 1 PVS rows
    pvs_rows = {
        0x00: bytes([0x05, 0x00, 0x02, 0x80]),
        0x10: bytes([0x02, 0x00, 0x03]),
        0x20: bytes([0x05, 0x00]),
        0x28: bytes([0x00, 0x00]),
        0x30: bytes([0x00, 0x05]),
    }
    for off, payload in pvs_rows.items():
        dc_sdram[0x10000 + off:0x10000 + off + len(payload)] = payload
    # Banks 2-3: live classick_quake.wad
    dc_sdram[0x20000:0x20000 + len(wad_bytes)] = wad_bytes

    files = {
        "m68k_sluice_v2.rom": m68k_rom,
        "a2600_sluice_v2.rom": a2600_rom,
        "snes_spc_sluice_v2.aram": spc_aram,
        "genesis_z80_sluice_v2.bin": z80_bin,
        "nes_2a03_sluice_v2.rom": nes_rom,
        "dreamcast_sdram_v2.bin": bytes(dc_sdram),
    }
    for name, data in files.items():
        (out_dir / name).write_bytes(data)

    manifest = {
        "schema_version": "boothush.guest_images.v1",
        "board_id": contract["board_id"],
        "board_lock_sha256": contract["board_lock_sha256"],
        "images": [
            {"target_id": "genesis.boot_rom_128k", "path": "m68k_sluice_v2.rom", "offset": 0, "min_bytes": 64},
            {"target_id": "atari2600.boot_rom_4k", "path": "a2600_sluice_v2.rom", "offset": 0, "min_bytes": 4096},
            {"target_id": "snes.aram_64k", "path": "snes_spc_sluice_v2.aram", "offset": 0, "entry_pc": abi["spc700_driver_entry"]},
            {"target_id": "genesis.z80_sram_8k", "path": "genesis_z80_sluice_v2.bin", "offset": 0, "entry_pc": 0},
            {"target_id": "nes.boot_rom_32k", "path": "nes_2a03_sluice_v2.rom", "offset": 0, "min_bytes": 32768},
            {
                "target_id": "dreamcast.main_ram_16m",
                "path": "dreamcast_sdram_v2.bin",
                "offset": 0,
                "sh4_entry": SH4_SDRAM_BASE,
                "sh4_sp": SH4_SDRAM_BASE + 0x00FFF000,
                "auto_start": False,
            },
        ],
    }
    man_path = out_dir / "sluice_v2.images.json"
    man_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    # Input replay files: Area A (no input) & Area B (joystick UP/forward at t = 12 ms)
    inp_a = {"schema_version": "boothush.input_replay.v1", "events": []}
    inp_b = {
        "schema_version": "boothush.input_replay.v1",
        "events": [
            {"time_ns": 100_000_000, "device_id": "atari2600.riot_6532", "pin": "swcha", "value": 0xEF},
        ],
    }
    (out_dir / "input_area_a.json").write_text(json.dumps(inp_a, indent=2) + "\n", encoding="utf-8")
    (out_dir / "input_area_b.json").write_text(json.dumps(inp_b, indent=2) + "\n", encoding="utf-8")
    return man_path


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--out-dir", type=Path, default=ROOT / "out" / "sluice-v2-guest")
    args = ap.parse_args()
    p = build_all_v2(args.out_dir)
    print(f"Built 6-CPU / 5-Sound-Chip ClasSICK Quake Sluice v2 suite at {p}")
