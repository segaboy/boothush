#!/usr/bin/env python3
"""Build the IDEA-0002 v3 13-CPU / 10-Sound-Chip ClasSICK Quake 'The Sluice v3' guest suite."""
import argparse
import json
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))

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
    ADDR_PVS_GUARDED,
    ADDR_PVS_MAL_TRUNC,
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
from build_sluice_v2_guest import (
    ADDR_FACE_FILEPOS,
    ADDR_NES_ACK_BYTE,
    ADDR_PAL_LUT,
    ADDR_SH4_RELEASED,
    ADDR_WAD_FACES_LOADED,
    ADDR_Z80_ACK_BYTE,
    DEFAULT_WAD_PATH,
    GENESIS_HUD_PALETTE_RGB,
    SH4_SDRAM_BASE,
    build_nes_sound_driver,
    build_pal256_to_cram4_lut,
    build_sh4_sluice_3d,
    build_z80_sound_driver,
    emit_le32_read,
    rgb_to_genesis_cram,
)
from guest_asm import Asm68k, Asm6502, AsmGb, AsmMips, AsmSh4, AsmZ80

CONTRACT_V3_PATH = ROOT / "boards" / "idea0002-full-v3.generated.json"

# Extra v3 68000 work RAM ack slots (0x100050..0x10006B)
ADDR_V3_ACKS_BASE = RAM_BASE + 0x0050  # 7 x uint32: ps1, n64, 32x, saturn, gb, 5200, sms


def build_ps1_r3000a_worker():
    """PlayStation 1 MIPS R3000A (LE): polls 0x1F802000, keys on PS1 SPU reverb chime, writes PS1! telemetry, acks 0x71."""
    m = AsmMips(0x00000000, big_endian=False)
    m.li32(8, 0x1F802000)   # $t0 = mailbox
    m.li32(9, 0x1F801C00)   # $t1 = PS1 SPU base
    m.addiu(10, 0, 2)       # $t2 = expected cmd 2

    m.label("poll")
    m.lbu(11, 0, 8)
    m.beq(11, 10, "on_gate")
    m.nop()
    m.wait()
    m.j("poll")
    m.nop()

    m.label("on_gate")
    # Program PS1 SPU Voice 0 & Voice 1 crystal reverb chime + KON
    m.addiu(12, 0, 0x4800)  # volL
    m.sh(12, 0x000, 9)      # V0 volL
    m.sh(12, 0x002, 9)      # V0 volR
    m.addiu(12, 0, 0x1400)  # pitch (~275 Hz * 1.25)
    m.sh(12, 0x004, 9)      # V0 pitch
    m.addiu(12, 0, 0x3800)
    m.sh(12, 0x010, 9)      # V1 volL
    m.sh(12, 0x012, 9)      # V1 volR
    m.addiu(12, 0, 0x1B00)  # fifth harmony
    m.sh(12, 0x014, 9)      # V1 pitch
    m.addiu(12, 0, 0x0003)  # KON V0 + V1
    m.sh(12, 0x188, 9)
    # Store 'PS1!' (0x50533121) at ps1.main_ram_2m offset 0x1000
    m.li32(13, 0x00001000)
    m.li32(14, 0x50533121)
    m.sw(14, 0, 13)
    # Ack 0x71 back to 68000
    m.addiu(12, 0, 0x71)
    m.sb(12, 0, 8)

    m.label("idle")
    m.wait()
    m.j("idle")
    m.nop()
    return m.link()


def build_n64_vr4300_worker():
    """Nintendo 64 MIPS VR4300 (BE): polls 0x1F802000, computes Sluice physics telemetry in RDRAM, acks 0x72."""
    m = AsmMips(0x00000000, big_endian=True)
    m.li32(8, 0x1F802000)
    m.addiu(10, 0, 2)

    m.label("poll")
    m.lbu(11, 0, 8)
    m.beq(11, 10, "on_gate")
    m.nop()
    m.wait()
    m.j("poll")
    m.nop()

    m.label("on_gate")
    m.li32(13, 0x00001000)
    m.li32(14, 0x4E363421)  # 'N64!'
    m.sw(14, 0, 13)
    m.addiu(15, 0, 24 * 24) # player_z^2 = 576
    m.sw(15, 4, 13)
    m.addiu(12, 0, 0x72)
    m.sb(12, 0, 8)

    m.label("idle")
    m.wait()
    m.j("idle")
    m.nop()
    return m.link()


def build_32x_sh2_worker():
    """Sega 32X SH-2 Master (BE): polls 0x20004050, drives 32X PWM hydraulic servo audio, stores 32X!, acks 0x73."""
    s = AsmSh4(0x06000000, max_size=0x1000, big_endian=True)
    s.mov_l_imm32(0x20004050, 8)  # R8 = mailbox
    s.mov_l_imm32(0x20004030, 9)  # R9 = PWM audio base
    s.mov_imm(2, 10)

    s.label("poll")
    s.mov_b_ld(8, 1)
    s.extu_b(1, 1)
    s.cmp_eq(10, 1)
    s.bt("on_gate")
    s.sleep()
    s.bra("poll")
    s.nop()

    s.label("on_gate")
    # Program 32X PWM: ctrl=5, cycle=0x0380, mono=0x01C0
    s.mov_imm(5, 2)
    s.mov_w_st(2, 9)              # +0 ctrl
    s.add_imm(2, 9)
    s.mov_l_imm32(0x0380, 2)
    s.mov_w_st(2, 9)              # +2 cycle
    s.add_imm(6, 9)
    s.mov_l_imm32(0x01C0, 2)
    s.mov_w_st(2, 9)              # +8 mono pulse
    # Store '32X!' at 0x06001000
    s.mov_l_imm32(0x06001000, 3)
    s.mov_l_imm32(0x33325821, 4)
    s.mov_l_st(4, 3)
    # Ack 0x73
    s.mov_imm(0x73, 2)
    s.mov_b_st(2, 8)

    s.label("idle")
    s.sleep()
    s.bra("idle")
    s.nop()
    return s.link()


def build_saturn_sh2_worker():
    """Sega Saturn SH-2 Master (BE): polls 0x25000000, computes vis-surface signature SAT! in High WRAM, acks 0x74."""
    s = AsmSh4(0x06000000, max_size=0x1000, big_endian=True)
    s.mov_l_imm32(0x25000000, 8)
    s.mov_imm(2, 10)

    s.label("poll")
    s.mov_b_ld(8, 1)
    s.extu_b(1, 1)
    s.cmp_eq(10, 1)
    s.bt("on_gate")
    s.sleep()
    s.bra("poll")
    s.nop()

    s.label("on_gate")
    s.mov_l_imm32(0x06001000, 3)
    s.mov_l_imm32(0x53415421, 4)  # 'SAT!'
    s.mov_l_st(4, 3)
    s.mov_imm(0x74, 2)
    s.mov_b_st(2, 8)

    s.label("idle")
    s.sleep()
    s.bra("idle")
    s.nop()
    return s.link()


def build_gb_lr35902_worker():
    """Game Boy LR35902: polls 0xFE00, fires Game Boy DMG APU sonar pulse chord, acks 0x75."""
    g = AsmGb(0xC000)
    g.di()
    g.ld_sp_imm(0xDFF0)
    g.apu_write(0xFF26, 0x80)  # Master APU enable

    g.label("poll")
    g.ld_a_mem(0xFE00)
    g.cp_imm(0x02)
    g.jr_nz("poll")

    # Pulse 1 (50% duty, vol 9, ~730 Hz) + Pulse 2 (25% duty, vol 7, ~980 Hz)
    g.apu_write(0xFF11, 0x80)
    g.apu_write(0xFF12, 0x90)
    g.apu_write(0xFF13, 0x4C)
    g.apu_write(0xFF14, 0x87)
    g.apu_write(0xFF16, 0x40)
    g.apu_write(0xFF17, 0x70)
    g.apu_write(0xFF18, 0x7A)
    g.apu_write(0xFF19, 0x87)
    # Ack 0x75
    g.ld_a_imm(0x75)
    g.ld_mem_a(0xFE00)

    g.label("idle")
    g.jr("idle")
    return g.link()


def build_atari5200_6502c_worker():
    """Atari 5200 6502C: polls $E900, drives Atari POKEY C012294 pure tone + poly rumble, acks 0x76."""
    a = Asm6502(0x0200, rom_size=0x0400)
    a.label("start")
    a.sei()
    a.cld()
    a.ldx_imm(0xFF)
    a.txs()

    a.label("poll")
    a.lda_abs(0xE900)
    a.cmp_imm(0x02)
    a.bne("poll")

    # POKEY Ch0 pure tone (~310 Hz, vol 9) + Ch1 poly engine rumble (vol 6)
    a.lda_imm(0x66)
    a.sta_abs(0xE800)  # AUDF1
    a.lda_imm(0xA9)
    a.sta_abs(0xE801)  # AUDC1 (pure tone + vol 9)
    a.lda_imm(0x30)
    a.sta_abs(0xE802)  # AUDF2
    a.lda_imm(0x86)
    a.sta_abs(0xE803)  # AUDC2 (poly noise + vol 6)
    a.lda_imm(0x76)
    a.sta_abs(0xE900)  # Ack 0x76

    a.label("idle")
    a.jmp("idle")
    return a.link("start")[:0x200]


def build_sms_z80_worker():
    """Master System Z80A: polls 0x6000, drives SMS SN76489 PSG bright arpeggio chime, acks 0x77."""
    z = AsmZ80(0x0000, 0x2000)
    z.di()
    z.ld_sp_imm(0x1FF0)
    z.psg_write(0x9F)
    z.psg_write(0xBF)
    z.psg_write(0xDF)
    z.psg_write(0xFF)

    z.label("poll")
    z.ld_a_mem(0x6000)
    z.cp_imm(0x02)
    z.jr_nz("poll")

    # Bright SMS PSG harmonic triad (Ch0 ~780 Hz + Ch1 ~980 Hz)
    z.psg_write(0x8F)  # Ch0 period lo=F
    z.psg_write(0x08)  # period=0x08F
    z.psg_write(0x94)  # atten=4
    z.psg_write(0xA2)  # Ch1 period lo=2
    z.psg_write(0x07)  # period=0x072
    z.psg_write(0xB5)  # atten=5
    z.ld_a_imm(0x77)
    z.ld_mem_a(0x6000)

    z.label("idle")
    z.jr("idle")
    return z.link()


def build_m68k_sluice_v3(abi):
    """68000 boot coordinator expanded for v3: coordinates all 12 peer CPUs & 10 sound chips."""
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
    v3_mboxes = [
        abi["m68k_ps1_mbox_addr"],
        abi["m68k_n64_mbox_addr"],
        abi["m68k_32x_mbox_addr"],
        abi["m68k_saturn_mbox_addr"],
        abi["m68k_gb_mbox_addr"],
        abi["m68k_5200_mbox_addr"],
        abi["m68k_sms_mbox_addr"],
    ]

    a = Asm68k(abi["m68k_boot_rom_base"], abi["m68k_boot_rom_size"])
    a.reset_vectors(RAM_BASE + abi["m68k_work_ram_size"] - 4, "reset_entry")

    a.label("lut_table")
    a.emit_bytes(build_pal256_to_cram4_lut(), "DC.B pal256->cram4 LUT")

    # Quake_DecompressVis_Checked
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

    # Quake_R_MarkLeaves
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
    a.move_w_imm_abs(1, bank_reg)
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

    # Draw_ClasSICK_HUD
    a.label("Draw_ClasSICK_HUD")
    a.move_l_dn_dn(0, 5)
    for row in range(22, 28):
        emit_vdp_set_vram_write(a, vdp_ctrl, 0xC000 + row * 128)
        tile_word = 0x0002 if row == 22 else 0x0001
        a.moveq(39, 6)
        a.label(f"hud_bg_{row}")
        a.move_w_imm_abs(tile_word, vdp_data)
        a.dbra(6, f"hud_bg_{row}")
    a.moveq(4, 2)
    a.tst_l(5)
    a.bcc("beq", "hud_port_ok")
    a.moveq(13, 2)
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
            a.move_w_imm_abs(0x0031, vdp_data)
    a.rts()

    # Reset Entry
    a.label("reset_entry")
    a.move_l_imm_abs(0x534C5533, ADDR_STATE_MAGIC)  # 'SLU3'
    for addr in [
        ADDR_PLAYER_POS, ADDR_OLDVIEWLEAF, ADDR_VISFRAMECOUNT, ADDR_SURFACE_MASK,
        ADDR_GATE_TRIGGERED, ADDR_SPC_ACK_BYTE, ADDR_Z80_ACK_BYTE, ADDR_NES_ACK_BYTE,
        ADDR_SH4_RELEASED, ADDR_LAST_INPUT_CMD, ADDR_INPUT_CONSUMED, ADDR_REUSE_COUNT,
        ADDR_SELFTEST_FLAGS,
    ] + [ADDR_V3_ACKS_BASE + i * 4 for i in range(7)]:
        a.move_l_imm_abs(0, addr)
    a.move_l_imm_abs(1, ADDR_VIEWLEAF)

    for n in range(36):
        a.move_w_imm_abs(0, ADDR_NODE_VISFRAME + n * 2)
    parents = [-1, 0, 0, 1] + [1, 2, 1, 3, 2, 1] + [3] * 25 + [2]
    for n, p in enumerate(parents):
        a.move_w_imm_abs(p & 0xFFFF, ADDR_NODE_PARENT + n * 2)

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
        a.move_l_imm_abs(0x00000000, vdp_data)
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

    # Parse classick_quake.wad in Dreamcast SDRAM Banks 2-3 for face1..face5
    a.move_w_imm_abs(2, bank_reg)
    a.movea_l_imm(XFER_BASE + 4, 0)
    emit_le32_read(a, 0, 1, 2)
    emit_le32_read(a, 0, 3, 2)
    a.move_w_imm_abs(3, bank_reg)
    a.andi_l(0xFFFF, 3)
    a.movea_l_imm(XFER_BASE, 0)
    a.adda_l(3, 0)
    a.movea_l_imm(ADDR_FACE_FILEPOS, 4)
    a.clr_l(6)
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
    a.addq_l(1, 6)
    a.label("wad_scan_next")
    a.moveq(32, 2)
    a.adda_l(2, 0)
    a.subq_l(1, 1)
    a.bcc("bra", "wad_scan")
    a.label("wad_scan_done")
    a.move_l_dn_abs(6, ADDR_WAD_FACES_LOADED)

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

    a.moveq(0, 0)
    a.bsr("Draw_ClasSICK_HUD")
    a.bsr("Quake_R_MarkLeaves")

    # Zero shared Dreamcast Bank 0 mailbox, release SH-4 from hardware reset, start ambient Z80A + NES
    a.move_w_imm_abs(0, bank_reg)
    a.move_b_imm_abs(0x00, XFER_BASE + 0x2001)
    a.move_b_imm_abs(0x00, XFER_BASE + 0x2002)
    a.move_b_imm_abs(0x00, XFER_BASE + 0x2003)
    a.move_w_imm_abs(0x0001, sh4_rst)
    a.move_l_imm_abs(1, ADDR_SH4_RELEASED)
    a.move_b_imm_abs(0x01, z80_mbox)
    a.move_b_imm_abs(0x01, nes_mbox)

    # Main Loop: collect all 10 peer CPU acks & poll Atari 2600 6507 latch
    a.label("main_loop")
    for tag, mbox, dst in [
        ("z80", z80_mbox, ADDR_Z80_ACK_BYTE),
        ("nes", nes_mbox, ADDR_NES_ACK_BYTE),
        ("spc", spc_p0, ADDR_SPC_ACK_BYTE),
    ] + [(f"v3_{i}", mb, ADDR_V3_ACKS_BASE + i * 4) for i, mb in enumerate(v3_mboxes)]:
        a.clr_l(0)
        a.move_b_abs_dn(mbox, 0)
        a.tst_b(0)
        a.bcc("beq", f"skip_{tag}")
        a.move_l_dn_abs(0, dst)
        a.label(f"skip_{tag}")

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

    a.move_l_abs_dn(ADDR_PLAYER_POS, 3)
    a.addq_l(1, 3)
    a.move_l_dn_abs(3, ADDR_PLAYER_POS)
    a.move_l_abs_dn(ADDR_GATE_TRIGGERED, 4)
    a.tst_l(4)
    a.bcc("bne", "main_loop")

    # Area B Transition across ALL 13 CPUs & ALL 10 SOUND CHIPS!
    a.move_l_imm_abs(2, ADDR_VIEWLEAF)
    a.move_l_imm_abs(1, ADDR_GATE_TRIGGERED)
    a.bsr("Quake_R_MarkLeaves")
    a.moveq(1, 0)
    a.bsr("Draw_ClasSICK_HUD")
    a.move_w_imm_abs(0, bank_reg)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2001)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2002)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2003)

    # Dispatch Area B commands to SPC700, Z80A, NES 2A03, PS1, N64, 32X, Saturn, Game Boy, Atari 5200, SMS!
    a.move_b_imm_abs(0x5A, spc_p0)
    a.move_b_imm_abs(0x02, z80_mbox)
    a.move_b_imm_abs(0x02, nes_mbox)
    for mb in v3_mboxes:
        a.move_b_imm_abs(0x02, mb)
    a.bcc("bra", "main_loop")

    return a.link()


def build_all_v3(out_dir: Path, wad_path: Path = DEFAULT_WAD_PATH):
    out_dir.mkdir(parents=True, exist_ok=True)
    contract = json.loads(CONTRACT_V3_PATH.read_text(encoding="utf-8"))
    abi = contract["guest_abi"]

    if not wad_path.exists():
        build_wad(Path(r"C:\Repos\ClasSICK-Assets"), wad_path.parent)
    wad_bytes = wad_path.read_bytes()

    m68k_rom = build_m68k_sluice_v3(abi)
    a2600_rom = build_a2600_sluice(abi).link("reset")
    spc_asm, spc_brr = build_spc700_sluice(abi)
    spc_aram = spc_asm.link_aram("entry", brr_blocks=spc_brr)
    z80_bin = build_z80_sound_driver(abi)
    nes_rom = build_nes_sound_driver(abi)
    sh4_code = build_sh4_sluice_3d()

    dc_sdram = bytearray(0x40000)
    dc_sdram[0:len(sh4_code)] = sh4_code
    for d in range(164):
        struct.pack_into("<I", dc_sdram, 0x4000 + d * 4, 65536 if d == 0 else (65536 // d))
    for off, payload in {
        0x00: bytes([0x05, 0x00, 0x02, 0x80]),
        0x10: bytes([0x02, 0x00, 0x03]),
        0x20: bytes([0x05, 0x00]),
    }.items():
        dc_sdram[0x10000 + off:0x10000 + off + len(payload)] = payload
    dc_sdram[0x20000:0x20000 + len(wad_bytes)] = wad_bytes

    files = {
        "m68k_sluice_v3.rom": m68k_rom,
        "a2600_sluice_v3.rom": a2600_rom,
        "snes_spc_sluice_v3.aram": spc_aram,
        "genesis_z80_sluice_v3.bin": z80_bin,
        "nes_2a03_sluice_v3.rom": nes_rom,
        "dreamcast_sdram_v3.bin": bytes(dc_sdram),
        "ps1_r3000a_v3.bin": build_ps1_r3000a_worker(),
        "n64_vr4300_v3.bin": build_n64_vr4300_worker(),
        "sega32x_sh2_v3.bin": build_32x_sh2_worker(),
        "saturn_sh2_v3.bin": build_saturn_sh2_worker(),
        "gameboy_lr35902_v3.bin": build_gb_lr35902_worker(),
        "atari5200_6502c_v3.bin": build_atari5200_6502c_worker(),
        "sms_z80_v3.bin": build_sms_z80_worker(),
    }
    for name, data in files.items():
        (out_dir / name).write_bytes(data)

    manifest = {
        "schema_version": "boothush.guest_images.v1",
        "board_id": contract["board_id"],
        "board_lock_sha256": contract["board_lock_sha256"],
        "images": [
            {"target_id": "genesis.boot_rom_128k", "path": "m68k_sluice_v3.rom", "offset": 0, "min_bytes": 64},
            {"target_id": "atari2600.boot_rom_4k", "path": "a2600_sluice_v3.rom", "offset": 0, "min_bytes": 4096},
            {"target_id": "snes.aram_64k", "path": "snes_spc_sluice_v3.aram", "offset": 0, "entry_pc": abi["spc700_driver_entry"]},
            {"target_id": "genesis.z80_sram_8k", "path": "genesis_z80_sluice_v3.bin", "offset": 0, "entry_pc": 0},
            {"target_id": "nes.boot_rom_32k", "path": "nes_2a03_sluice_v3.rom", "offset": 0, "min_bytes": 32768},
            {
                "target_id": "dreamcast.main_ram_16m",
                "path": "dreamcast_sdram_v3.bin",
                "offset": 0,
                "sh4_entry": SH4_SDRAM_BASE,
                "sh4_sp": SH4_SDRAM_BASE + 0x00FFF000,
                "auto_start": False,
            },
            {
                "target_id": "ps1.main_ram_2m",
                "path": "ps1_r3000a_v3.bin",
                "offset": 0,
                "cpu_id": "ps1.cpu_r3000a",
                "entry_pc": 0x00000000,
                "init_sp": 0x001FF000,
                "paired_audio_id": "ps1.spu",
            },
            {
                "target_id": "n64.rdram_4m",
                "path": "n64_vr4300_v3.bin",
                "offset": 0,
                "cpu_id": "n64.cpu_vr4300",
                "entry_pc": 0x00000000,
                "init_sp": 0x003FF000,
            },
            {
                "target_id": "sega32x.sdram_256k",
                "path": "sega32x_sh2_v3.bin",
                "offset": 0,
                "cpu_id": "sega32x.cpu_sh2_master",
                "entry_pc": 0x06000000,
                "init_sp": 0x0603F000,
                "paired_audio_id": "sega32x.pwm_audio",
            },
            {
                "target_id": "saturn.work_ram_high_1m",
                "path": "saturn_sh2_v3.bin",
                "offset": 0,
                "cpu_id": "saturn.cpu_sh2_master",
                "entry_pc": 0x06000000,
                "init_sp": 0x060FF000,
            },
            {
                "target_id": "gameboy.wram_8k",
                "path": "gameboy_lr35902_v3.bin",
                "offset": 0,
                "cpu_id": "gameboy.cpu_lr35902",
                "entry_pc": 0xC000,
                "init_sp": 0xDFF0,
                "paired_audio_id": "gameboy.apu_dmg",
            },
            {
                "target_id": "atari5200.ram_16k",
                "path": "atari5200_6502c_v3.bin",
                "offset": 0x0200,
                "cpu_id": "atari5200.cpu_6502c",
                "entry_pc": 0x0200,
                "paired_audio_id": "atari5200.pokey",
            },
            {
                "target_id": "sms.ram_8k",
                "path": "sms_z80_v3.bin",
                "offset": 0,
                "cpu_id": "sms.cpu_z80a",
                "entry_pc": 0x0000,
                "init_sp": 0x1FF0,
                "paired_audio_id": "sms.psg_sn76489",
            },
        ],
    }
    man_path = out_dir / "sluice_v3.images.json"
    man_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

    inp_b = {
        "schema_version": "boothush.input_replay.v1",
        "events": [
            {"time_ns": 100_000_000, "device_id": "atari2600.riot_6532", "pin": "swcha", "value": 0xEF},
        ],
    }
    (out_dir / "input_area_b.json").write_text(json.dumps(inp_b, indent=2) + "\n", encoding="utf-8")
    return man_path


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--out-dir", type=Path, default=ROOT / "out" / "sluice-v3-guest")
    args = ap.parse_args()
    p = build_all_v3(args.out_dir)
    print(f"Built 13-CPU / 10-Sound-Chip ClasSICK Quake Sluice v3 suite at {p}")
