#!/usr/bin/env python3
"""Build the IDEA-0002 v4 ALL-26-CONSOLE (30 CPUs / 26 Sound Chips) ClasSICK Quake 'The Sluice v4' guest suite."""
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
from build_sluice_v3_guest import (
    ADDR_V3_ACKS_BASE,
    build_32x_sh2_worker,
    build_atari5200_6502c_worker,
    build_gb_lr35902_worker,
    build_ps1_r3000a_worker,
    build_saturn_sh2_worker,
    build_sms_z80_worker,
)
from guest_asm import Asm68k, Asm6502, AsmGb, AsmMips, AsmZ80

CONTRACT_V4_PATH = ROOT / "boards" / "idea0002-full-v4.generated.json"
ADDR_V4_ACKS_BASE = RAM_BASE + 0x0400  # 17 x uint32 acks for all 17 new v4 CPUs (0x80..0x90)


def build_n64_vr4300_v4_worker():
    """N64 MIPS VR4300 (BE): polls mailbox, drives N64 AI audio at 0x04500000, writes N64! telemetry, acks 0x72."""
    m = AsmMips(0x00000000, big_endian=True)
    m.li32(8, 0x1F802000)   # mailbox
    m.li32(9, 0x04500000)   # n64.ai
    m.addiu(10, 0, 2)

    m.label("poll")
    m.lbu(11, 0, 8)
    m.beq(11, 10, "on_gate")
    m.nop()
    m.wait()
    m.j("poll")
    m.nop()

    m.label("on_gate")
    # Program N64 AI ConsoleDspAudio: enable(0x80) | wave=0 | vol=0xD0 | freq=392 Hz
    m.li32(12, 0x80D00188)
    m.sw(12, 0, 9)
    m.li32(13, 0x00001000)
    m.li32(14, 0x4E363421)  # 'N64!'
    m.sw(14, 0, 13)
    m.addiu(12, 0, 0x72)
    m.sb(12, 0, 8)

    m.label("idle")
    m.wait()
    m.j("idle")
    m.nop()
    return m.link()


def build_arm32_dsp_worker(mbox_addr: int, dsp_addr: int, freq_hz: int, vol: int, ack_byte: int, big_endian: bool = False):
    """Real ARM32 machine code for 3DO ARM60 (BE) and Dreamcast AICA ARM7DI (LE)."""
    fmt = ">I" if big_endian else "<I"
    # Instructions (0..10) followed by 3 literal pool words at indices 11..13 (PC+8 offset!)
    #  0 (0x00): LDR R0,[PC,#36]  -> pool[0] = mbox_addr  (0x00+8+36 = 0x2C = 11*4)
    #  1 (0x04): LDR R1,[PC,#36]  -> pool[1] = dsp_addr   (0x04+8+36 = 0x30 = 12*4)
    #  2 (0x08): LDRB R2,[R0]
    #  3 (0x0C): CMP R2,#2
    #  4 (0x10): BEQ +1           -> target = 0x10+8+4 = 0x1C (idx 7)
    #  5 (0x14): SWI #0           (64-cycle standby wait)
    #  6 (0x18): B -6             -> target = 0x18+8-24 = 0x08 (idx 2)
    #  7 (0x1C): LDR R3,[PC,#16]  -> pool[2] = dsp_val    (0x1C+8+16 = 0x34 = 13*4)
    #  8 (0x20): STR R3,[R1]
    #  9 (0x24): MOV R2,#ack
    # 10 (0x28): STRB R2,[R0]
    # 11 (0x2C): SWI #0
    # 12 (0x30): B -3             -> target = 0x30+8-12 = 0x2C (idx 11)
    # Pool starts at idx 13 (0x34):
    #  0x00+8+44 = 0x34 (idx 13), 0x04+8+44 = 0x38 (idx 14), 0x1C+8+24 = 0x3C (idx 15)
    dsp_val = 0x80000000 | ((vol & 0xFF) << 16) | (freq_hz & 0xFFFF)
    words = [
        0xE59F002C,                   # 0:  LDR R0,[PC,#44] -> 0x34 (mbox)
        0xE59F102C,                   # 1:  LDR R1,[PC,#44] -> 0x38 (dsp)
        0xE5D02000,                   # 2:  LDRB R2,[R0]
        0xE3520002,                   # 3:  CMP R2,#2
        0x0A000001,                   # 4:  BEQ on_gate (idx 7)
        0xEF000000,                   # 5:  SWI #0
        0xEAFFFFFA,                   # 6:  B poll (idx 2)
        0xE59F3018,                   # 7:  LDR R3,[PC,#24] -> 0x3C (dsp_val)
        0xE5813000,                   # 8:  STR R3,[R1]
        0xE3A02000 | (ack_byte & 0xFF),  # 9: MOV R2,#ack
        0xE5C02000,                   # 10: STRB R2,[R0]
        0xEF000000,                   # 11: SWI #0 (idle)
        0xEAFFFFFD,                   # 12: B idle (idx 11)
        mbox_addr & 0xFFFFFFFF,       # 13 (0x34)
        dsp_addr & 0xFFFFFFFF,        # 14 (0x38)
        dsp_val & 0xFFFFFFFF,         # 15 (0x3C)
    ]
    return b"".join(struct.pack(fmt, w) for w in words)


def build_m68k_dsp_worker(init_sp: int, mbox_addr: int, dsp_addr: int, freq_hz: int, vol: int, wave: int, ack_byte: int):
    """Real Motorola 68000 worker (Jaguar, Sega CD, Neo Geo, Saturn 68EC000) driving ConsoleDspAudio."""
    a = Asm68k(0, 0x1000)
    a.reset_vectors(init_sp, "start")
    a.label("start")
    a.label("poll")
    a.clr_l(0)
    a.move_b_abs_dn(mbox_addr, 0)
    a.cmpi_b(2, 0)
    a.bcc("bne", "poll")
    a.move_w_imm_abs(freq_hz & 0xFFFF, dsp_addr)
    a.move_w_imm_abs(0x8000 | ((wave & 3) << 8) | (vol & 0xFF), dsp_addr + 2)
    a.move_b_imm_abs(ack_byte, mbox_addr)
    a.label("idle")
    a.nop()
    a.bcc("bra", "idle")
    return a.link()


def build_8048_o2_worker(ack_byte: int):
    """Real Intel MCS-48 (8048) machine code for Magnavox Odyssey 2 (odyssey2.cpu_8048 -> vdc_sound)."""
    # 0x00: MOV R0,#0x80 (mailbox at 0x0180)
    # 0x02: MOVX A,@R0
    # 0x03: XRL A,#2
    # 0x05: JNZ 0x02
    # 0x07: MOV R1,#0xA0 (vdc_sound 0x01A0..0x01A3)
    # ... write pattern 0x55, 0xAA, 0xCC, ctrl 0xAC (enable+fast+vol 12)
    # ... MOVX @R0,A (ack)
    # ... JMP idle
    code = bytearray([
        0xB8, 0x80,        # 0x00: MOV R0,#0x80
        0x80,              # 0x02: MOVX A,@R0
        0xD3, 0x02,        # 0x03: XRL A,#2
        0x96, 0x02,        # 0x05: JNZ 0x02
        0xB9, 0xA0, 0x23, 0x55, 0x91,  # 0x07: shift_lo = 0x55
        0xB9, 0xA1, 0x23, 0xAA, 0x91,  # 0x0C: shift_mid = 0xAA
        0xB9, 0xA2, 0x23, 0xCC, 0x91,  # 0x11: shift_hi = 0xCC
        0xB9, 0xA3, 0x23, 0xAC, 0x91,  # 0x16: ctrl = 0xAC (on, fast, vol=12)
        0x23, ack_byte & 0xFF, 0x90,   # 0x1B: MOVX @R0,ack
        0x04, 0x1E,                    # 0x1E: JMP 0x1E (idle)
    ])
    return bytes(code)


def build_cp1610_intv_worker(ack_byte: int):
    """Real GI CP1610 16-bit big-endian words for Intellivision (intellivision.cpu_cp1610 -> AY-3-8914)."""
    # Word 0x0200 = byte 0x0400 (mailbox); Words 0x0180..0x018F = bytes 0x0300..0x031E (AY-3-8914 regs 0..15)
    words = [
        0x0280, 0x0200,  # 0:  MVI 0x0200,R0 (poll mailbox)
        0x03B8, 0x0002,  # 2:  CMPI #2,R0
        0x020C, 0x0000,  # 4:  BNEQ 0
        0x02B8, 0x00A0,  # 6:  MVII #0x00A0,R0 (Ch0 period lo -> ~350 Hz)
        0x0240, 0x0180,  # 8:  MVO R0,0x0180 (AY reg 0)
        0x02B8, 0x003E,  # 10: MVII #0x003E,R0 (enable Ch0 tone)
        0x0240, 0x0188,  # 12: MVO R0,0x0188 (AY reg 8)
        0x02B8, 0x000C,  # 14: MVII #0x000C,R0 (Ch0 vol=12)
        0x0240, 0x018B,  # 16: MVO R0,0x018B (AY reg 11)
        0x02B8, ack_byte & 0xFF,  # 18: MVII #ack,R0
        0x0240, 0x0200,  # 20: MVO R0,0x0200 (ack)
        0x0200, 0x0016,  # 22: B 22 (idle)
    ]
    return b"".join(struct.pack(">H", w) for w in words)


def build_v30mz_wsc_worker(ack_byte: int):
    """Real NEC V30MZ (x86-186) machine code for WonderSwan Color (wsc.cpu_v30mz -> sphinx_audio)."""
    # 0x00: MOV AL,[0xE900] (A0 00 E9)
    # 0x03: CMP AL,2 (3C 02)
    # 0x05: JNZ -7 -> 0x00 (75 F9)
    # 0x07: write sphinx_audio @ 0xFF80..0xFF84 (sel=0, freq=0x00D0, on+vol=28)
    code = bytearray([
        0xA0, 0x00, 0xE9,  # 0x00: MOV AL,[0xE900]
        0x3C, 0x02,        # 0x03: CMP AL,2
        0x75, 0xF9,        # 0x05: JNZ 0x00
        0xB0, 0x00, 0xA2, 0x80, 0xFF,  # sel=0
        0xB0, 0xD0, 0xA2, 0x82, 0xFF,  # freq_lo=0xD0
        0xB0, 0x00, 0xA2, 0x83, 0xFF,  # freq_hi=0
        0xB0, 0x9C, 0xA2, 0x84, 0xFF,  # on + vol=28
        0xB0, ack_byte & 0xFF, 0xA2, 0x00, 0xE9,  # ack
        0xF4,              # HLT
    ])
    return bytes(code)


def build_tlcs900h_ngpc_worker(ack_byte: int):
    """Real Toshiba TLCS-900/H machine code for NGPC (ngpc.cpu_tlcs900h -> t6w28_psg)."""
    code = bytearray([
        0xC1, 0x00, 0x60,  # 0x00: LD A,(0x6000)
        0xCF, 0x02,        # 0x03: CP A,2
        0x6E, 0xF9,        # 0x05: JR NZ,0x00
        0x20, 0x86, 0xF1, 0x11, 0x7F,  # PSG ch0 lo
        0x20, 0x0B, 0xF1, 0x11, 0x7F,  # PSG ch0 hi (~600 Hz)
        0x20, 0x93, 0xF1, 0x11, 0x7F,  # PSG ch0 atten=3
        0x20, ack_byte & 0xFF, 0xF1, 0x00, 0x60,  # ack
        0x68, 0xFE,        # JR $ (idle)
    ])
    return bytes(code)


def build_6502_generic_worker(audio_kind: str, ack_byte: int):
    """Real 6502/65SC02/HuC6280/65C816 worker for Atari 7800, PC Engine, SNES 5A22, and Atari Lynx."""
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

    if audio_kind == "tia7800":
        a.lda_imm(0x04); a.sta_abs(0xE815)  # AUDC0 pure tone
        a.lda_imm(0x14); a.sta_abs(0xE817)  # AUDF0
        a.lda_imm(0x0A); a.sta_abs(0xE819)  # AUDV0
    elif audio_kind == "pce_psg":
        a.lda_imm(0x00); a.sta_abs(0xE800)  # sel=0
        a.lda_imm(0xB0); a.sta_abs(0xE802)  # freq_lo
        a.lda_imm(0x00); a.sta_abs(0xE803)  # freq_hi
        a.lda_imm(0x9C); a.sta_abs(0xE804)  # on + vol=28
    elif audio_kind == "lynx_mikey":
        a.lda_imm(0x70); a.sta_abs(0xFD20)  # Ch0 vol=112
        a.lda_imm(0x88); a.sta_abs(0xFD24)  # Ch0 reload (~456 Hz)
        a.lda_imm(0x18); a.sta_abs(0xFD25)  # Ch0 enable
    elif audio_kind == "snes_5a22":
        # Store '5A22' signature into snes.wram_128k at $0800
        for off, ch in enumerate(b"5A22"):
            a.lda_imm(ch); a.sta_abs(0x0800 + off)

    a.lda_imm(ack_byte)
    a.sta_abs(0xE900)
    a.label("idle")
    a.jmp("idle")
    return a.link("start")[:0x200]


def build_z80_psg_worker(period_lo_cmd: int, period_hi: int, ack_byte: int):
    """Real Z80A worker for ColecoVision & Game Gear driving SN76489 PSG."""
    z = AsmZ80(0x0000, 0x0400)
    z.di()
    z.ld_sp_imm(0x03F0)
    z.psg_write(0x9F); z.psg_write(0xBF); z.psg_write(0xDF); z.psg_write(0xFF)
    z.label("poll")
    z.ld_a_mem(0x6000)
    z.cp_imm(0x02)
    z.jr_nz("poll")
    z.psg_write(period_lo_cmd)
    z.psg_write(period_hi)
    z.psg_write(0x93)
    z.ld_a_imm(ack_byte)
    z.ld_mem_a(0x6000)
    z.label("idle")
    z.jr("idle")
    return z.link()


def build_gbc_worker(ack_byte: int):
    """Real Sharp LR35902 worker for Game Boy Color (gbc.cpu_cgb -> gbc.apu_cgb)."""
    g = AsmGb(0xC000)
    g.di()
    g.ld_sp_imm(0xDFF0)
    g.apu_write(0xFF26, 0x80)
    g.label("poll")
    g.ld_a_mem(0xFE00)
    g.cp_imm(0x02)
    g.jr_nz("poll")
    g.apu_write(0xFF11, 0x80)
    g.apu_write(0xFF12, 0xA0)
    g.apu_write(0xFF13, 0x20)
    g.apu_write(0xFF14, 0x87)
    g.ld_a_imm(ack_byte)
    g.ld_mem_a(0xFE00)
    g.label("idle")
    g.jr("idle")
    return g.link()


def build_m68k_sluice_v4(abi):
    """68000 boot coordinator expanded to coordinate ALL 29 peer CPUs across ALL 26 consoles!"""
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
    v4_mboxes = list(abi["m68k_v4_mbox_addrs"])

    a = Asm68k(abi["m68k_boot_rom_base"], abi["m68k_boot_rom_size"])
    a.reset_vectors(RAM_BASE + abi["m68k_work_ram_size"] - 4, "reset_entry")

    a.label("lut_table")
    a.emit_bytes(build_pal256_to_cram4_lut(), "DC.B lut")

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
    a.move_l_imm_abs(0x534C5534, ADDR_STATE_MAGIC)  # 'SLU4'
    for addr in (
        [ADDR_GATE_TRIGGERED, ADDR_SPC_ACK_BYTE, ADDR_Z80_ACK_BYTE, ADDR_NES_ACK_BYTE, ADDR_SH4_RELEASED]
        + [ADDR_V3_ACKS_BASE + i * 4 for i in range(7)]
        + [ADDR_V4_ACKS_BASE + i * 4 for i in range(len(v4_mboxes))]
    ):
        a.move_l_imm_abs(0, addr)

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

    a.moveq(0, 0)
    a.bsr("Draw_ClasSICK_HUD")
    a.move_w_imm_abs(0, bank_reg)
    a.move_b_imm_abs(0, XFER_BASE + 0x2001)
    a.move_b_imm_abs(0, XFER_BASE + 0x2002)
    a.move_b_imm_abs(0, XFER_BASE + 0x2003)
    a.move_w_imm_abs(0x0001, sh4_rst)
    a.move_l_imm_abs(1, ADDR_SH4_RELEASED)
    a.move_b_imm_abs(0x01, z80_mbox)
    a.move_b_imm_abs(0x01, nes_mbox)

    # Main loop: collect acks from ALL 27 peer mailbox CPUs & watch Atari 2600 latch!
    a.label("main_loop")
    all_polls = (
        [("z80", z80_mbox, ADDR_Z80_ACK_BYTE), ("nes", nes_mbox, ADDR_NES_ACK_BYTE), ("spc", spc_p0, ADDR_SPC_ACK_BYTE)]
        + [(f"v3_{i}", mb, ADDR_V3_ACKS_BASE + i * 4) for i, mb in enumerate(v3_mboxes)]
        + [(f"v4_{i}", mb, ADDR_V4_ACKS_BASE + i * 4) for i, mb in enumerate(v4_mboxes)]
    )
    for tag, mb, dst in all_polls:
        a.clr_l(0)
        a.move_b_abs_dn(mb, 0)
        a.tst_b(0)
        a.bcc("beq", f"sk_{tag}")
        a.move_l_dn_abs(0, dst)
        a.label(f"sk_{tag}")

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

    # AREA B: FIRE ALL 30 CPUS & ALL 26 SOUND CHIPS ACROSS ALL 26 CONSOLES!!
    a.move_l_imm_abs(1, ADDR_GATE_TRIGGERED)
    a.moveq(1, 0)
    a.bsr("Draw_ClasSICK_HUD")
    a.move_w_imm_abs(0, bank_reg)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2001)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2002)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2003)
    a.move_b_imm_abs(0x5A, spc_p0)
    a.move_b_imm_abs(0x02, z80_mbox)
    a.move_b_imm_abs(0x02, nes_mbox)
    for mb in v3_mboxes + v4_mboxes:
        a.move_b_imm_abs(0x02, mb)
    a.bcc("bra", "main_loop")

    return a.link()


def build_all_v4(out_dir: Path, wad_path: Path = DEFAULT_WAD_PATH):
    out_dir.mkdir(parents=True, exist_ok=True)
    contract = json.loads(CONTRACT_V4_PATH.read_text(encoding="utf-8"))
    abi = contract["guest_abi"]

    if not wad_path.exists():
        build_wad(Path(r"C:\Repos\ClasSICK-Assets"), wad_path.parent)
    wad_bytes = wad_path.read_bytes()

    dc_sdram = bytearray(0x40000)
    sh4_code = build_sh4_sluice_3d()
    dc_sdram[0:len(sh4_code)] = sh4_code
    for d in range(256):
        struct.pack_into("<I", dc_sdram, 0x4000 + d * 4, 65536 if d == 0 else (65536 // d))
    dc_sdram[0x20000:0x20000 + len(wad_bytes)] = wad_bytes

    spc_asm, spc_brr = build_spc700_sluice(abi)

    files = {
        "m68k_v4.rom": build_m68k_sluice_v4(abi),
        "a2600_v4.rom": build_a2600_sluice(abi).link("reset"),
        "spc_v4.aram": spc_asm.link_aram("entry", brr_blocks=spc_brr),
        "z80_v4.bin": build_z80_sound_driver(abi),
        "nes_v4.rom": build_nes_sound_driver(abi),
        "dc_sdram_v4.bin": bytes(dc_sdram),
        "ps1_v4.bin": build_ps1_r3000a_worker(),
        "n64_v4.bin": build_n64_vr4300_v4_worker(),
        "s32x_v4.bin": build_32x_sh2_worker(),
        "saturn_sh2_v4.bin": build_saturn_sh2_worker(),
        "gb_v4.bin": build_gb_lr35902_worker(),
        "a5200_v4.bin": build_atari5200_6502c_worker(),
        "sms_v4.bin": build_sms_z80_worker(),
        # 17 new v4 workers completing ALL 26 CONSOLES!
        "a7800_v4.bin": build_6502_generic_worker("tia7800", 0x80),
        "jaguar_v4.bin": build_m68k_dsp_worker(0x1FFFFC, 0xF10000, 0xF1A000, 262, 0xD0, 0, 0x81),
        "o2_v4.bin": build_8048_o2_worker(0x82),
        "intv_v4.bin": build_cp1610_intv_worker(0x83),
        "coleco_v4.bin": build_z80_psg_worker(0x84, 0x0C, 0x84),
        "pce_v4.bin": build_6502_generic_worker("pce_psg", 0x85),
        "snes5a22_v4.bin": build_6502_generic_worker("snes_5a22", 0x86),
        "segacd_v4.bin": build_m68k_dsp_worker(0x07FFFC, 0xFF8000, 0xFF0000, 330, 0xD0, 1, 0x87),
        "neogeo_v4.bin": build_m68k_dsp_worker(0x00FFFC, 0x320000, 0x340000, 196, 0xD0, 0, 0x88),
        "3do_v4.bin": build_arm32_dsp_worker(0x03400000, 0x03401000, 440, 0xD0, 0x89, big_endian=True),
        "sat68k_v4.bin": build_m68k_dsp_worker(0x07FFFC, 0x100800, 0x100000, 523, 0xD0, 0, 0x8A),
        "aica_v4.bin": build_arm32_dsp_worker(0x00802000, 0x00801000, 659, 0xD0, 0x8B, big_endian=False),
        "gbc_v4.bin": build_gbc_worker(0x8C),
        "gg_v4.bin": build_z80_psg_worker(0x8A, 0x09, 0x8D),
        "lynx_v4.bin": build_6502_generic_worker("lynx_mikey", 0x8E),
        "ngpc_v4.bin": build_tlcs900h_ngpc_worker(0x8F),
        "wsc_v4.bin": build_v30mz_wsc_worker(0x90),
    }
    for name, data in files.items():
        (out_dir / name).write_bytes(data)

    manifest = {
        "schema_version": "boothush.guest_images.v1",
        "board_id": contract["board_id"],
        "board_lock_sha256": contract["board_lock_sha256"],
        "images": [
            {"target_id": "genesis.boot_rom_128k", "path": "m68k_v4.rom", "offset": 0, "min_bytes": 64},
            {"target_id": "atari2600.boot_rom_4k", "path": "a2600_v4.rom", "offset": 0, "min_bytes": 4096},
            {"target_id": "snes.aram_64k", "path": "spc_v4.aram", "offset": 0, "entry_pc": abi["spc700_driver_entry"]},
            {"target_id": "genesis.z80_sram_8k", "path": "z80_v4.bin", "offset": 0, "entry_pc": 0},
            {"target_id": "nes.boot_rom_32k", "path": "nes_v4.rom", "offset": 0, "min_bytes": 32768},
            {"target_id": "dreamcast.main_ram_16m", "path": "dc_sdram_v4.bin", "offset": 0, "sh4_entry": SH4_SDRAM_BASE, "sh4_sp": SH4_SDRAM_BASE + 0x00FFF000, "auto_start": False},
            {"target_id": "ps1.main_ram_2m", "path": "ps1_v4.bin", "offset": 0, "cpu_id": "ps1.cpu_r3000a", "entry_pc": 0, "init_sp": 0x001FF000, "paired_audio_id": "ps1.spu"},
            {"target_id": "n64.rdram_4m", "path": "n64_v4.bin", "offset": 0, "cpu_id": "n64.cpu_vr4300", "entry_pc": 0, "init_sp": 0x003FF000, "paired_audio_id": "n64.ai"},
            {"target_id": "sega32x.sdram_256k", "path": "s32x_v4.bin", "offset": 0, "cpu_id": "sega32x.cpu_sh2_master", "entry_pc": 0x06000000, "init_sp": 0x0603F000, "paired_audio_id": "sega32x.pwm_audio"},
            {"target_id": "saturn.work_ram_high_1m", "path": "saturn_sh2_v4.bin", "offset": 0, "cpu_id": "saturn.cpu_sh2_master", "entry_pc": 0x06000000, "init_sp": 0x060FF000},
            {"target_id": "gameboy.wram_8k", "path": "gb_v4.bin", "offset": 0, "cpu_id": "gameboy.cpu_lr35902", "entry_pc": 0xC000, "init_sp": 0xDFF0, "paired_audio_id": "gameboy.apu_dmg"},
            {"target_id": "atari5200.ram_16k", "path": "a5200_v4.bin", "offset": 0x0200, "cpu_id": "atari5200.cpu_6502c", "entry_pc": 0x0200, "paired_audio_id": "atari5200.pokey"},
            {"target_id": "sms.ram_8k", "path": "sms_v4.bin", "offset": 0, "cpu_id": "sms.cpu_z80a", "entry_pc": 0, "init_sp": 0x1FF0, "paired_audio_id": "sms.psg_sn76489"},
            # 17 new v4 CPUs across ALL remaining consoles!
            {"target_id": "atari7800.sram_4k", "path": "a7800_v4.bin", "offset": 0x0200, "cpu_id": "atari7800.cpu_6502c", "entry_pc": 0x0200, "paired_audio_id": "atari7800.tia_audio"},
            {"target_id": "jaguar.dram_2m", "path": "jaguar_v4.bin", "offset": 0, "cpu_id": "jaguar.cpu_m68000", "paired_audio_id": "jaguar.jerry_asic"},
            {"target_id": "odyssey2.ram_ext_128b", "path": "o2_v4.bin", "offset": 0, "cpu_id": "odyssey2.cpu_8048", "entry_pc": 0, "paired_audio_id": "odyssey2.vdc_sound"},
            {"target_id": "intellivision.ram_scratch_240b", "path": "intv_v4.bin", "offset": 0, "cpu_id": "intellivision.cpu_cp1610", "entry_pc": 0, "paired_audio_id": "intellivision.psg_8914"},
            {"target_id": "colecovision.ram_1k", "path": "coleco_v4.bin", "offset": 0, "cpu_id": "colecovision.cpu_z80a", "entry_pc": 0, "init_sp": 0x03F0, "paired_audio_id": "colecovision.psg_sn76489"},
            {"target_id": "pce.ram_8k", "path": "pce_v4.bin", "offset": 0x0200, "cpu_id": "pce.cpu_huc6280", "entry_pc": 0x0200, "paired_audio_id": "pce.psg_huc6280"},
            {"target_id": "snes.wram_128k", "path": "snes5a22_v4.bin", "offset": 0x0200, "cpu_id": "snes.cpu_5a22", "entry_pc": 0x0200},
            {"target_id": "segacd.prg_ram_512k", "path": "segacd_v4.bin", "offset": 0, "cpu_id": "segacd.cpu_m68000_sub", "paired_audio_id": "segacd.pcm_rf5c164"},
            {"target_id": "neogeo.work_ram_64k", "path": "neogeo_v4.bin", "offset": 0, "cpu_id": "neogeo.cpu_m68000", "paired_audio_id": "neogeo.fm_ym2610"},
            {"target_id": "3do.dram_2m", "path": "3do_v4.bin", "offset": 0, "cpu_id": "3do.cpu_arm60", "entry_pc": 0, "init_sp": 0x001FF000, "paired_audio_id": "3do.clio_dspp"},
            {"target_id": "saturn.sound_ram_512k", "path": "sat68k_v4.bin", "offset": 0, "cpu_id": "saturn.cpu_m68ec000", "paired_audio_id": "saturn.scsp_fh1"},
            {"target_id": "dreamcast.audio_ram_2m", "path": "aica_v4.bin", "offset": 0, "cpu_id": "dreamcast.aica_arm7", "entry_pc": 0, "init_sp": 0x001FF000, "paired_audio_id": "dreamcast.aica_dsp"},
            {"target_id": "gbc.wram_32k", "path": "gbc_v4.bin", "offset": 0, "cpu_id": "gbc.cpu_cgb", "entry_pc": 0xC000, "init_sp": 0xDFF0, "paired_audio_id": "gbc.apu_cgb"},
            {"target_id": "gamegear.ram_8k", "path": "gg_v4.bin", "offset": 0, "cpu_id": "gamegear.cpu_z80a", "entry_pc": 0, "init_sp": 0x1FF0, "paired_audio_id": "gamegear.psg_stereo"},
            {"target_id": "lynx.dram_64k", "path": "lynx_v4.bin", "offset": 0x0200, "cpu_id": "lynx.mikey_cpu", "entry_pc": 0x0200, "paired_audio_id": "lynx.mikey_audio"},
            {"target_id": "ngpc.ram_12k", "path": "ngpc_v4.bin", "offset": 0, "cpu_id": "ngpc.cpu_tlcs900h", "entry_pc": 0, "paired_audio_id": "ngpc.t6w28_psg"},
            {"target_id": "wsc.sram_64k", "path": "wsc_v4.bin", "offset": 0, "cpu_id": "wsc.cpu_v30mz", "entry_pc": 0, "init_sp": 0x3FF0, "paired_audio_id": "wsc.sphinx_audio"},
        ],
    }
    man_path = out_dir / "sluice_v4.images.json"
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
    ap.add_argument("--out-dir", type=Path, default=ROOT / "out" / "sluice-v4-guest")
    args = ap.parse_args()
    p = build_all_v4(args.out_dir)
    print(f"Built ALL-26-CONSOLE (30 CPUs / 26 Sound Chips) Sluice v4 suite at {p}")
