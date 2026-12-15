#!/usr/bin/env python3
"""Build the IDEA-0002 v5 FULL BOARD + CARTRIDGE ADD-ON BAY guest suite!

Exercises ALL 26 consoles (33 cooperating CPUs, 34 live hardware sound chips, 5 hardware math/decompression
coprocessors, and ALL cartridge expansion RAM modules):
  - Genesis SVP (SSP1601) 3D rotation + 128 KiB SVP DRAM
  - SNES Super FX GSU-2 RISC (MULT + COLOR + PLOT + LOOP into 64 KiB Super FX RAM)
  - SNES NEC DSP-1 (SIN/COS trig), Capcom Cx4 (3D wireframe distance), S-DD1 (decompression),
    Nintendo SA-1 (10.74 MHz 65C816 + 2 KiB I-RAM), SETA ST018 (21.48 MHz ARMv3 + 16 KiB RAM),
    Sharp SPC7110 (32-bit hardware mul/div)
  - NES Konami VRC6, Konami VRC7 (YM2413 OPLL FM), Sunsoft 5B (YM2149F), Namco 163 Wavetable,
    Nintendo MMC5 Audio + 1 KiB ExRAM
  - Atari 2600 Pitfall II DPC 3-channel music + SuperChip SARA 128 B RAM
  - Master System Yamaha YM2413 FM Sound Unit
  - Expansion RAM Cartridges: N64 4 MiB Expansion Pak, Saturn 4 MiB RAM Cart, PC Engine 2 MiB Arcade Card Pro
"""
import argparse
import json
from pathlib import Path
import struct
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))

from build_classick_wad import read_sluice_wad
from build_st018_pvs import build_st018_pvs
from build_sluice_guest import (
    ADDR_GATE_TRIGGERED,
    ADDR_SPC_ACK_BYTE,
    ADDR_STATE_MAGIC,
    RAM_BASE,
    XFER_BASE,
    build_spc700_sluice,
    emit_vdp_set_cram_write,
    emit_vdp_set_vram_write,
)
from build_sluice_v2_guest import (
    ADDR_FACE_FILEPOS,
    ADDR_NES_ACK_BYTE,
    ADDR_PAL_LUT,
    ADDR_SH4_RELEASED,
    ADDR_Z80_ACK_BYTE,
    GENESIS_HUD_PALETTE_RGB,
    SH4_SDRAM_BASE,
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
)
from build_sluice_v4_guest import (
    ADDR_V4_ACKS_BASE,
    build_6502_generic_worker,
    build_8048_o2_worker,
    build_arm32_dsp_worker,
    build_cp1610_intv_worker,
    build_gbc_worker,
    build_m68k_dsp_worker,
    build_tlcs900h_ngpc_worker,
    build_v30mz_wsc_worker,
    build_z80_psg_worker,
)
from guest_asm import Asm68k, Asm6502, AsmMips, AsmSh4, AsmZ80

CONTRACT_V5_PATH = ROOT / "boards" / "idea0002-full-v5.generated.json"
ADDR_V5_ACKS_BASE = RAM_BASE + 0x0480  # 3 x uint32 acks for Super FX (0x91), SA-1 (0x92), ST018 (0x93)
SVP_DRAM_BASE = 0x420000


def build_superfx_gsu2_worker() -> bytes:
    """Real Argonaut/Nintendo Super FX GSU-2 RISC bytecode running from snes.superfx_ram_64k!"""
    code = bytearray([
        0xF3, 0x00, 0xF0,  # 0x00: IWT R3, #0xF000 (68000->Super FX mailbox)
        0x43,              # 0x03: LDW (R3) -> R0 = mailbox (sets Z if 0)
        0x09, 0xFD,        # 0x04: BEQ 0x03 (poll until 68000 sends cmd 0x02)
        # Hardware signed 8x8 -> 16 MULT: 7 * 9 = 63 (0x003F) -> store at 0x0800
        0xA4, 0x07,        # 0x06: IBT R4, #7
        0xA5, 0x09,        # 0x08: IBT R5, #9
        0xB4,              # 0x0A: FROM R4
        0x16,              # 0x0B: TO R6
        0x85,              # 0x0C: MULT R5 -> R6 = 63
        0xF7, 0x00, 0x08,  # 0x0D: IWT R7, #0x0800
        0xB6,              # 0x10: FROM R6
        0x37,              # 0x11: STW (R7) -> mem[0x0800..0x0801] = 0x003F
        # Hardware PLOT loop: plot 16 pixels of color 0x5A at (0..15, 0) -> 0x1000..0x100F!
        0xA1, 0x00,        # 0x12: IBT R1, #0 (X = 0)
        0xA2, 0x00,        # 0x14: IBT R2, #0 (Y = 0)
        0xA0, 0x5A,        # 0x16: IBT R0, #0x5A (color)
        0x4E,              # 0x18: COLOR
        0xAC, 0x10,        # 0x19: IBT R12, #16 (loop counter)
        0xFD, 0x1E, 0x00,  # 0x1B: IWT R13, #0x001E (loop target)
        0x4C,              # 0x1E: PLOT (writes color to 0x1000 + Y*64 + X, X++)
        0x3C,              # 0x1F: LOOP (dec R12; if != 0 jump to R13)
        # Acknowledge 0x91 back to 68000 and STOP
        0xF0, 0x91, 0x91,  # 0x20: IWT R0, #0x9191
        0x33,              # 0x23: STW (R3) -> writes 0x91 to 0xF000 & 0xF001
        0x00,              # 0x24: STOP
    ])
    return bytes(code)


def build_sa1_worker(ack_byte: int = 0x92) -> bytes:
    """SNES SA-1 (10.74 MHz 65C816) worker in snes.sa1_iram_2k ($0200): polls $E900, writes 'SA1!' to $0400, acks."""
    a = Asm6502(0x0200, rom_size=0x0200)
    a.label("start")
    a.sei()
    a.cld()
    a.ldx_imm(0xFF)
    a.txs()
    a.label("poll")
    a.lda_abs(0xE900)
    a.cmp_imm(0x02)
    a.bne("poll")
    for off, ch in enumerate(b"SA1!"):
        a.lda_imm(ch)
        a.sta_abs(0x0400 + off)
    a.lda_imm(ack_byte)
    a.sta_abs(0xE900)
    a.label("idle")
    a.jmp("idle")
    return a.link("start")[:0x0180]


def build_st018_arm32_worker(ack_byte: int = 0x93) -> bytes:
    """SNES SETA ST018 (21.48 MHz ARMv3 LE) in snes.st018_ram_16k: polls 0x10000, writes 'ST18' to 0x0800, acks."""
    words = [
        0xE59F002C,                   # 0:  LDR R0,[PC,#44] -> 0x34 (mbox 0x00010000)
        0xE59F102C,                   # 1:  LDR R1,[PC,#44] -> 0x38 (dst  0x00000800)
        0xE5D02000,                   # 2:  LDRB R2,[R0]
        0xE3520002,                   # 3:  CMP R2,#2
        0x0A000001,                   # 4:  BEQ on_gate (idx 7)
        0xEF000000,                   # 5:  SWI #0
        0xEAFFFFFA,                   # 6:  B poll (idx 2)
        0xE59F3018,                   # 7:  LDR R3,[PC,#24] -> 0x3C ('ST18')
        0xE5813000,                   # 8:  STR R3,[R1]
        0xE3A02000 | (ack_byte & 0xFF),  # 9: MOV R2,#ack
        0xE5C02000,                   # 10: STRB R2,[R0]
        0xEF000000,                   # 11: SWI #0 (idle)
        0xEAFFFFFD,                   # 12: B idle (idx 11)
        0x00010000,                   # 13 (0x34): mbox
        0x00000800,                   # 14 (0x38): dst in st018_ram_16k
        0x38315453,                   # 15 (0x3C): b'ST18' little-endian
    ]
    return b"".join(struct.pack("<I", w) for w in words)


def build_a2600_v5_sluice(abi) -> bytes:
    """Atari 2600 6507 v5: RIOT SWCHA + TIA HUD + TIA audio + SuperChip SARA 128B ($0E00) + Pitfall II DPC ($0F00)!"""
    latch_data = abi["a2600_latch_data_addr"]
    latch_stat = abi["a2600_latch_status_addr"]
    swcha = abi["a2600_riot_swcha_addr"]

    p = Asm6502(abi["a2600_rom_base"], 0x1000)
    p.label("reset")
    p.sei()
    p.cld()
    p.ldx_imm(0xFF)
    p.txs()
    p.lda_imm(0xFF); p.sta_zp(0x80)
    p.lda_imm(0x00); p.sta_zp(0x81); p.sta_zp(0x82)
    p.lda_imm(0x08); p.sta_zp(0x15)
    p.lda_imm(0x07); p.sta_zp(0x17)
    p.lda_imm(0x00); p.sta_zp(0x19)
    p.jmp("render_hud")

    p.label("poll_loop")
    p.lda_abs(swcha)
    p.cmp_zp(0x80)
    p.beq("poll_loop")
    p.sta_zp(0x80)
    p.eor_imm(0xFF)
    p.cmp_imm(0x00)
    p.beq("poll_loop")
    p.sta_zp(0x83)
    p.inc_zp(0x81)

    p.label("wait_latch")
    p.lda_abs(latch_stat)
    p.bne("wait_latch")
    p.lda_zp(0x83)
    p.sta_abs(latch_data)
    p.cmp_imm(0x10)
    p.bne("check_back")

    # Area B active: TIA ratchet + SuperChip SARA RAM proof + Pitfall II DPC 3-channel chord!
    p.lda_imm(0x01); p.sta_zp(0x82)
    p.lda_imm(0x0B); p.sta_zp(0x19)
    for off, ch in enumerate(b"SARA"):
        p.lda_imm(ch); p.sta_abs(0x0E00 + off)
    p.lda_imm(45); p.sta_abs(0x0F00)   # DPC Ch0 ~435 Hz
    p.lda_imm(36); p.sta_abs(0x0F01)   # DPC Ch1 ~540 Hz
    p.lda_imm(30); p.sta_abs(0x0F02)   # DPC Ch2 ~645 Hz
    p.lda_imm(0x07); p.sta_abs(0x0F03) # DPC enable all 3 voices!
    p.jmp("render_hud")

    p.label("check_back")
    p.cmp_imm(0x20)
    p.bne("poll_loop")
    p.lda_imm(0x00); p.sta_zp(0x82); p.sta_zp(0x19); p.sta_abs(0x0F03)

    p.label("render_hud")
    p.lda_imm(0x02); p.sta_zp(0x00)
    p.lda_imm(0x00); p.sta_zp(0x00)
    p.lda_zp(0x82)
    p.bne("hud_area_b")
    p.lda_imm(0x82); p.sta_zp(0x09)
    p.lda_imm(0x0E); p.sta_zp(0x08)
    p.lda_imm(0xF0); p.sta_zp(0x0D)
    p.lda_imm(0xF0); p.sta_zp(0x0E)
    p.lda_imm(0x00); p.sta_zp(0x0F)
    p.jmp("hud_lines")

    p.label("hud_area_b")
    p.lda_imm(0x34); p.sta_zp(0x09)
    p.lda_imm(0xCE); p.sta_zp(0x08)
    p.lda_imm(0xF0); p.sta_zp(0x0D)
    p.lda_imm(0xFF); p.sta_zp(0x0E)
    p.lda_imm(0xFF); p.sta_zp(0x0F)

    p.label("hud_lines")
    p.ldx_imm(16)
    p.label("hud_line_loop")
    p.sta_zp(0x02)
    p.dex()
    p.bne("hud_line_loop")
    p.jmp("poll_loop")
    return p.link("reset")


def build_nes_v5_addon_driver(abi) -> bytes:
    """NES 2A03 v5: drives base APU + VRC6 + VRC7 OPLL + Sunsoft 5B + Namco 163 + MMC5 Audio & ExRAM!"""
    a = Asm6502(0x8000, 0x8000)
    mbox = abi["nes_mbox_addr"]
    apu = abi["nes_apu_base"]

    a.label("reset")
    a.sei(); a.cld(); a.ldx_imm(0xFF); a.txs()
    a.lda_imm(0x00); a.sta_zp(0x10)
    a.lda_imm(0xC0); a.sta_abs(apu + 0x17)
    a.lda_imm(0x00); a.sta_abs(apu + 0x15)

    a.label("poll")
    a.lda_abs(mbox)
    a.beq("poll")
    a.cmp_zp(0x10)
    a.beq("poll")
    a.sta_zp(0x10)
    a.cmp_imm(0x02)
    a.beq("cmd_gate_rush")

    # Cmd 1: Area A gentle trickle
    a.lda_imm(0x09); a.sta_abs(apu + 0x15)
    a.lda_imm(0xB4); a.sta_abs(apu + 0x00)
    a.lda_imm(0x00); a.sta_abs(apu + 0x01)
    a.lda_imm(0xC0); a.sta_abs(apu + 0x02)
    a.lda_imm(0xF9); a.sta_abs(apu + 0x03)
    a.lda_imm(0x34); a.sta_abs(apu + 0x0C)
    a.lda_imm(0x0A); a.sta_abs(apu + 0x0E)
    a.lda_imm(0xF8); a.sta_abs(apu + 0x0F)
    a.lda_imm(0x61); a.sta_abs(mbox)
    a.jmp("poll")

    a.label("cmd_gate_rush")
    # Base NES APU
    a.lda_imm(0x0B); a.sta_abs(apu + 0x15)
    a.lda_imm(0xB9); a.sta_abs(apu + 0x00)
    a.lda_imm(0x00); a.sta_abs(apu + 0x01)
    a.lda_imm(0x6C); a.sta_abs(apu + 0x02)
    a.lda_imm(0xF8); a.sta_abs(apu + 0x03)
    a.lda_imm(0x78); a.sta_abs(apu + 0x04)
    a.lda_imm(0x00); a.sta_abs(apu + 0x05)
    a.lda_imm(0x50); a.sta_abs(apu + 0x06)
    a.lda_imm(0xF8); a.sta_abs(apu + 0x07)
    a.lda_imm(0x39); a.sta_abs(apu + 0x0C)
    a.lda_imm(0x06); a.sta_abs(apu + 0x0E)
    a.lda_imm(0xF8); a.sta_abs(apu + 0x0F)

    # 1. MMC5 ExRAM ($5C00): write 'MMC5'
    for off, ch in enumerate(b"MMC5"):
        a.lda_imm(ch); a.sta_abs(0x5C00 + off)
    # 2. Konami VRC6 ($6000..$600A): Pulse 1 + Sawtooth
    a.lda_imm(0x7A); a.sta_abs(0x6000)
    a.lda_imm(0x90); a.sta_abs(0x6001)
    a.lda_imm(0x80); a.sta_abs(0x6002)
    a.lda_imm(0x28); a.sta_abs(0x6008)
    a.lda_imm(0xA8); a.sta_abs(0x6009)
    a.lda_imm(0x80); a.sta_abs(0x600A)
    # 3. Konami VRC7 YM2413 OPLL FM ($6010 addr / $6011 data): Ch0 FM lead
    for reg, val in [(0x30, 0x12), (0x10, 0xB0), (0x20, 0x19)]:
        a.lda_imm(reg); a.sta_abs(0x6010)
        a.lda_imm(val); a.sta_abs(0x6011)
    # 4. Sunsoft 5B YM2149F ($6020..$602F): Ch0 tone
    a.lda_imm(0x78); a.sta_abs(0x6020)
    a.lda_imm(0x3E); a.sta_abs(0x6028)
    a.lda_imm(0x0B); a.sta_abs(0x602B)
    # 5. Namco 163 Wavetable ($6030..$603F): Ch0 wavetable
    a.lda_imm(0x00); a.sta_abs(0x6030)
    a.lda_imm(0xD8); a.sta_abs(0x6032)
    a.lda_imm(0x00); a.sta_abs(0x6033)
    a.lda_imm(0x9A); a.sta_abs(0x6034)
    # 6. Nintendo MMC5 Expansion Audio ($6040..$6043): Voice 0 square @ 440 Hz
    a.lda_imm(0xB8); a.sta_abs(0x6040)
    a.lda_imm(0x01); a.sta_abs(0x6041)
    a.lda_imm(0xC0); a.sta_abs(0x6042)
    a.lda_imm(0x82); a.sta_abs(0x6043)

    a.lda_imm(0x62); a.sta_abs(mbox)
    a.jmp("poll")
    return a.link("reset")


def build_sms_v5_z80_worker() -> bytes:
    """Master System Z80A v5: drives BOTH sms.psg_sn76489 AND Yamaha YM2413 FM Sound Unit ($7F20/$7F21)!"""
    z = AsmZ80(0x0000, 0x2000)
    z.di()
    z.ld_sp_imm(0x1FF0)
    z.psg_write(0x9F); z.psg_write(0xBF); z.psg_write(0xDF); z.psg_write(0xFF)

    z.label("poll")
    z.ld_a_mem(0x6000)
    z.cp_imm(0x02)
    z.jr_nz("poll")

    # SMS SN76489 PSG
    z.psg_write(0x8F); z.psg_write(0x08); z.psg_write(0x94)
    z.psg_write(0xA2); z.psg_write(0x07); z.psg_write(0xB5)
    # Master System FM Sound Unit YM2413 ($7F20 addr / $7F21 data)
    for reg, val in [(0x30, 0x21), (0x10, 0xD0), (0x20, 0x19)]:
        z.ld_a_imm(reg); z.ld_mem_a(0x7F20)
        z.ld_a_imm(val); z.ld_mem_a(0x7F21)
    z.ld_a_imm(0x77)
    z.ld_mem_a(0x6000)

    z.label("idle")
    z.jr("idle")
    return z.link()


def build_n64_vr4300_v5_worker() -> bytes:
    """N64 MIPS VR4300 v5: drives N64 AI + writes 'N64!' in base RDRAM AND 'EXPK' in 4 MiB Expansion Pak (0x400000)!"""
    m = AsmMips(0x00000000, big_endian=True)
    m.li32(8, 0x1F802000)
    m.li32(9, 0x04500000)
    m.addiu(10, 0, 2)

    m.label("poll")
    m.lbu(11, 0, 8)
    m.beq(11, 10, "on_gate")
    m.nop()
    m.wait()
    m.j("poll")
    m.nop()

    m.label("on_gate")
    m.li32(12, 0x80D00188)
    m.sw(12, 0, 9)
    m.li32(13, 0x00001000)
    m.li32(14, 0x4E363421)  # 'N64!'
    m.sw(14, 0, 13)
    # Write 'EXPK' into N64 4 MiB Expansion Pak at 0x00400000!
    m.li32(15, 0x00400000)
    m.li32(16, 0x4558504B)  # 'EXPK'
    m.sw(16, 0, 15)
    m.addiu(12, 0, 0x72)
    m.sb(12, 0, 8)

    m.label("idle")
    m.wait()
    m.j("idle")
    m.nop()
    return m.link()


def build_saturn_sh2_v5_worker() -> bytes:
    """Saturn SH-2 Master v5: writes 'SAT!' in High WRAM AND '4MB!' into 4 MiB Extended RAM Cart (0x02400000)!"""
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
    # Write '4MB!' into Saturn 4 MiB Extended RAM Cart at 0x02400000!
    s.mov_l_imm32(0x02400000, 5)
    s.mov_l_imm32(0x344D4221, 6)  # '4MB!'
    s.mov_l_st(6, 5)
    s.mov_imm(0x74, 2)
    s.mov_b_st(2, 8)

    s.label("idle")
    s.sleep()
    s.bra("idle")
    s.nop()
    return s.link()


def build_pce_v5_worker(ack_byte: int = 0x85) -> bytes:
    """PC Engine HuC6280 v5: drives HuC6280 PSG AND writes 'AC2M' into 2 MiB Arcade Card Pro ($2000)!"""
    a = Asm6502(0x0200, rom_size=0x0400)
    a.label("start")
    a.sei(); a.cld(); a.ldx_imm(0xFF); a.txs()
    a.label("poll")
    a.lda_abs(0xE900)
    a.cmp_imm(0x02)
    a.bne("poll")
    # HuC6280 PSG
    a.lda_imm(0x00); a.sta_abs(0xE800)
    a.lda_imm(0xB0); a.sta_abs(0xE802)
    a.lda_imm(0x00); a.sta_abs(0xE803)
    a.lda_imm(0x9C); a.sta_abs(0xE804)
    # PC Engine Arcade Card Pro 2 MiB ($2000)
    for off, ch in enumerate(b"AC2M"):
        a.lda_imm(ch); a.sta_abs(0x2000 + off)
    a.lda_imm(ack_byte); a.sta_abs(0xE900)
    a.label("idle")
    a.jmp("idle")
    return a.link("start")[:0x200]


def emit_coproc_exec(a: Asm68k, coproc_base: int, operands: list[int], dram_dst: int):
    """68000 helper: loads 16-bit operands into regs[1..N], triggers cmd=1, copies sig/res0/res1 to SVP DRAM!"""
    for idx, val in enumerate(operands, start=1):
        a.move_w_imm_abs(val & 0xFFFF, coproc_base + idx * 4)
    a.move_b_imm_abs(0x01, coproc_base)  # Trigger hardware operation!
    # Store 32-bit signature regs[10] (big-endian: high16 at +42, low16 at +40) -> dram_dst + 0
    a.move_w_abs_dn(coproc_base + 42, 0); a.move_w_dn_abs(0, dram_dst + 0)
    a.move_w_abs_dn(coproc_base + 40, 0); a.move_w_dn_abs(0, dram_dst + 2)
    # Store 32-bit result 0 regs[8] (high16 at +34, low16 at +32) -> dram_dst + 4
    a.move_w_abs_dn(coproc_base + 34, 0); a.move_w_dn_abs(0, dram_dst + 4)
    a.move_w_abs_dn(coproc_base + 32, 0); a.move_w_dn_abs(0, dram_dst + 6)
    # Store 32-bit result 1 regs[9] (high16 at +38, low16 at +36) -> dram_dst + 8
    a.move_w_abs_dn(coproc_base + 38, 0); a.move_w_dn_abs(0, dram_dst + 8)
    a.move_w_abs_dn(coproc_base + 36, 0); a.move_w_dn_abs(0, dram_dst + 10)


def build_m68k_sluice_v5(abi, *, use_pvs=False, music=None):
    """Build the 68000 coordinator, optionally with the v6 guest PVS gate and score."""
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
    v5_mboxes = [
        abi["m68k_addon_superfx_mbox"],
        abi["m68k_addon_sa1_mbox"],
        abi["m68k_addon_st018_mbox"],
    ]

    a = Asm68k(abi["m68k_boot_rom_base"], abi["m68k_boot_rom_size"])
    a.reset_vectors(RAM_BASE + abi["m68k_work_ram_size"] - 4, "reset_entry")

    a.label("lut_table")
    a.emit_bytes(build_pal256_to_cram4_lut(), "DC.B lut")

    # Draw_ClasSICK_HUD (same clean HUD)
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
    a.move_l_imm_abs(0x534C5536 if use_pvs else 0x534C5535, ADDR_STATE_MAGIC)
    for addr in (
        [ADDR_GATE_TRIGGERED, ADDR_SPC_ACK_BYTE, ADDR_Z80_ACK_BYTE, ADDR_NES_ACK_BYTE, ADDR_SH4_RELEASED]
        + [ADDR_V3_ACKS_BASE + i * 4 for i in range(7)]
        + [ADDR_V4_ACKS_BASE + i * 4 for i in range(len(v4_mboxes))]
        + [ADDR_V5_ACKS_BASE + i * 4 for i in range(len(v5_mboxes))]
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

    # Main loop: collect acks from ALL 30 mailbox CPUs (including Super FX, SA-1, ST018!)
    a.label("main_loop")
    if music is not None:
        music(a, abi, "loop")
    all_polls = (
        [("z80", z80_mbox, ADDR_Z80_ACK_BYTE), ("nes", nes_mbox, ADDR_NES_ACK_BYTE), ("spc", spc_p0, ADDR_SPC_ACK_BYTE)]
        + [(f"v3_{i}", mb, ADDR_V3_ACKS_BASE + i * 4) for i, mb in enumerate(v3_mboxes)]
        + [(f"v4_{i}", mb, ADDR_V4_ACKS_BASE + i * 4) for i, mb in enumerate(v4_mboxes)]
        + [(f"v5_{i}", mb, ADDR_V5_ACKS_BASE + i * 4) for i, mb in enumerate(v5_mboxes)]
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

    if use_pvs:
        # Dispatch the ARM job on the pressure-plate event. Bound the wait
        # even if the ST018 image is absent or the guest never responds.
        st018 = abi["m68k_addon_st018_mbox"]
        a.move_b_imm_abs(2, st018)
        a.move_l_imm_dn(4095, 2)
        a.label("pvs_wait")
        a.clr_l(0)
        a.move_b_abs_dn(st018, 0)
        a.tst_b(0)
        a.bcc("bne", "pvs_received")
        a.dbra(2, "pvs_wait")
        a.bcc("bra", "main_loop")
        a.label("pvs_received")
        a.move_l_dn_abs(0, ADDR_V5_ACKS_BASE + 8)
        # Only a successful row containing leaf 3 opens the gate. A hidden
        # leaf or worker error leaves the SH-4, HUD and sound cues in Area A.
        a.andi_l(0xfe, 0)
        a.cmpi_l(0x92, 0)
        a.bcc("bne", "main_loop")

    # AREA B: FIRE ALL 33 CPUS, ALL 34 SOUND CHIPS, AND ALL 5 HARDWARE CARTRIDGE COPROCESSORS!!
    a.move_l_imm_abs(1, ADDR_GATE_TRIGGERED)
    if music is not None:
        music(a, abi, "gate")
    a.moveq(1, 0)
    a.bsr("Draw_ClasSICK_HUD")
    a.move_w_imm_abs(0, bank_reg)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2001)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2002)
    a.move_b_imm_abs(0x01, XFER_BASE + 0x2003)

    # Execute ALL 5 hardware cartridge enhancement coprocessors & store results into genesis.svp_dram_128k!
    emit_coproc_exec(a, abi["m68k_addon_svp_addr"], [100, 0, 2896, 2896], SVP_DRAM_BASE + 0x00)
    emit_coproc_exec(a, abi["m68k_addon_dsp1_addr"], [16384], SVP_DRAM_BASE + 0x10)
    emit_coproc_exec(a, abi["m68k_addon_cx4_addr"], [30, 40, 0], SVP_DRAM_BASE + 0x20)
    emit_coproc_exec(a, abi["m68k_addon_sdd1_addr"], [0x1234], SVP_DRAM_BASE + 0x30)
    emit_coproc_exec(a, abi["m68k_addon_spc7110_addr"], [120, 30], SVP_DRAM_BASE + 0x40)

    a.move_b_imm_abs(0x5A, spc_p0)
    a.move_b_imm_abs(0x02, z80_mbox)
    a.move_b_imm_abs(0x02, nes_mbox)
    # The v6 ARM worker already handled the command before the transition.
    for mb in v3_mboxes + v4_mboxes + (v5_mboxes[:-1] if use_pvs else v5_mboxes):
        a.move_b_imm_abs(0x02, mb)
    a.bcc("bra", "main_loop")
    if music is not None:
        music(a, abi, "end")
    return a.link()


def build_all_v5(out_dir: Path, wad_path: Path | None = None, *, contract_v6=None, music=None):
    """Build the v5 suite, or reuse its guest layout with a supplied v6 contract."""
    out_dir.mkdir(parents=True, exist_ok=True)
    use_pvs = contract_v6 is not None
    contract = contract_v6 if use_pvs else json.loads(CONTRACT_V5_PATH.read_text(encoding="utf-8"))
    if use_pvs and contract["board_id"] not in ("idea0002-full-v6", "idea0002-full-v7"):
        raise ValueError("The PVS gate requires a generated v6 or v7 board contract")
    abi = contract["guest_abi"]

    wad_bytes = read_sluice_wad(out_dir, wad_path)

    dc_sdram = bytearray(0x40000)
    sh4_code = build_sh4_sluice_3d()
    dc_sdram[0:len(sh4_code)] = sh4_code
    for d in range(256):
        struct.pack_into("<I", dc_sdram, 0x4000 + d * 4, 65536 if d == 0 else (65536 // d))
    dc_sdram[0x20000:0x20000 + len(wad_bytes)] = wad_bytes

    spc_asm, spc_brr = build_spc700_sluice(abi)

    files = {
        "m68k_v5.rom": build_m68k_sluice_v5(abi, use_pvs=use_pvs, music=music),
        "a2600_v5.rom": build_a2600_v5_sluice(abi),
        "spc_v5.aram": spc_asm.link_aram("entry", brr_blocks=spc_brr),
        "z80_v5.bin": build_z80_sound_driver(abi),
        "nes_v5.rom": build_nes_v5_addon_driver(abi),
        "dc_sdram_v5.bin": bytes(dc_sdram),
        "ps1_v5.bin": build_ps1_r3000a_worker(),
        "n64_v5.bin": build_n64_vr4300_v5_worker(),
        "s32x_v5.bin": build_32x_sh2_worker(),
        "saturn_sh2_v5.bin": build_saturn_sh2_v5_worker(),
        "gb_v5.bin": build_gb_lr35902_worker(),
        "a5200_v5.bin": build_atari5200_6502c_worker(),
        "sms_v5.bin": build_sms_v5_z80_worker(),
        "a7800_v5.bin": build_6502_generic_worker("tia7800", 0x80),
        "jaguar_v5.bin": build_m68k_dsp_worker(0x1FFFFC, 0xF10000, 0xF1A000, 262, 0xD0, 0, 0x81),
        "o2_v5.bin": build_8048_o2_worker(0x82),
        "intv_v5.bin": build_cp1610_intv_worker(0x83),
        "coleco_v5.bin": build_z80_psg_worker(0x84, 0x0C, 0x84),
        "pce_v5.bin": build_pce_v5_worker(0x85),
        "snes5a22_v5.bin": build_6502_generic_worker("snes_5a22", 0x86),
        "segacd_v5.bin": build_m68k_dsp_worker(0x07FFFC, 0xFF8000, 0xFF0000, 330, 0xD0, 1, 0x87),
        "neogeo_v5.bin": build_m68k_dsp_worker(0x00FFFC, 0x320000, 0x340000, 196, 0xD0, 0, 0x88),
        "3do_v5.bin": build_arm32_dsp_worker(0x03400000, 0x03401000, 440, 0xD0, 0x89, big_endian=True),
        "sat68k_v5.bin": build_m68k_dsp_worker(0x07FFFC, 0x100800, 0x100000, 523, 0xD0, 0, 0x8A),
        "aica_v5.bin": build_arm32_dsp_worker(0x00802000, 0x00801000, 659, 0xD0, 0x8B, big_endian=False),
        "gbc_v5.bin": build_gbc_worker(0x8C),
        "gg_v5.bin": build_z80_psg_worker(0x8A, 0x09, 0x8D),
        "lynx_v5.bin": build_6502_generic_worker("lynx_mikey", 0x8E),
        "ngpc_v5.bin": build_tlcs900h_ngpc_worker(0x8F),
        "wsc_v5.bin": build_v30mz_wsc_worker(0x90),
        # 3 programmable cartridge CPU add-ons!
        "superfx_v5.bin": build_superfx_gsu2_worker(),
        "sa1_v5.bin": build_sa1_worker(0x92),
        "st018_v5.bin": build_st018_pvs() if use_pvs else build_st018_arm32_worker(0x93),
    }
    for name, data in files.items():
        (out_dir / name).write_bytes(data)

    manifest = {
        "schema_version": "boothush.guest_images.v1",
        "board_id": contract["board_id"],
        "board_lock_sha256": contract["board_lock_sha256"],
        "images": [
            {"target_id": "genesis.boot_rom_128k", "path": "m68k_v5.rom", "offset": 0, "min_bytes": 64},
            {"target_id": "atari2600.boot_rom_4k", "path": "a2600_v5.rom", "offset": 0, "min_bytes": 4096},
            {"target_id": "snes.aram_64k", "path": "spc_v5.aram", "offset": 0, "entry_pc": abi["spc700_driver_entry"]},
            {"target_id": "genesis.z80_sram_8k", "path": "z80_v5.bin", "offset": 0, "entry_pc": 0},
            {"target_id": "nes.boot_rom_32k", "path": "nes_v5.rom", "offset": 0, "min_bytes": 32768},
            {"target_id": "dreamcast.main_ram_16m", "path": "dc_sdram_v5.bin", "offset": 0, "sh4_entry": SH4_SDRAM_BASE, "sh4_sp": SH4_SDRAM_BASE + 0x00FFF000, "auto_start": False},
            {"target_id": "ps1.main_ram_2m", "path": "ps1_v5.bin", "offset": 0, "cpu_id": "ps1.cpu_r3000a", "entry_pc": 0, "init_sp": 0x001FF000, "paired_audio_id": "ps1.spu"},
            {"target_id": "n64.rdram_4m", "path": "n64_v5.bin", "offset": 0, "cpu_id": "n64.cpu_vr4300", "entry_pc": 0, "init_sp": 0x003FF000, "paired_audio_id": "n64.ai"},
            {"target_id": "sega32x.sdram_256k", "path": "s32x_v5.bin", "offset": 0, "cpu_id": "sega32x.cpu_sh2_master", "entry_pc": 0x06000000, "init_sp": 0x0603F000, "paired_audio_id": "sega32x.pwm_audio"},
            {"target_id": "saturn.work_ram_high_1m", "path": "saturn_sh2_v5.bin", "offset": 0, "cpu_id": "saturn.cpu_sh2_master", "entry_pc": 0x06000000, "init_sp": 0x060FF000},
            {"target_id": "gameboy.wram_8k", "path": "gb_v5.bin", "offset": 0, "cpu_id": "gameboy.cpu_lr35902", "entry_pc": 0xC000, "init_sp": 0xDFF0, "paired_audio_id": "gameboy.apu_dmg"},
            {"target_id": "atari5200.ram_16k", "path": "a5200_v5.bin", "offset": 0x0200, "cpu_id": "atari5200.cpu_6502c", "entry_pc": 0x0200, "paired_audio_id": "atari5200.pokey"},
            {"target_id": "sms.ram_8k", "path": "sms_v5.bin", "offset": 0, "cpu_id": "sms.cpu_z80a", "entry_pc": 0, "init_sp": 0x1FF0, "paired_audio_id": "sms.psg_sn76489", "extra_audio_ids": ["sms.addon_ym2413"]},
            {"target_id": "atari7800.sram_4k", "path": "a7800_v5.bin", "offset": 0x0200, "cpu_id": "atari7800.cpu_6502c", "entry_pc": 0x0200, "paired_audio_id": "atari7800.tia_audio"},
            {"target_id": "jaguar.dram_2m", "path": "jaguar_v5.bin", "offset": 0, "cpu_id": "jaguar.cpu_m68000", "paired_audio_id": "jaguar.jerry_asic"},
            {"target_id": "odyssey2.ram_ext_128b", "path": "o2_v5.bin", "offset": 0, "cpu_id": "odyssey2.cpu_8048", "entry_pc": 0, "paired_audio_id": "odyssey2.vdc_sound"},
            {"target_id": "intellivision.ram_scratch_240b", "path": "intv_v5.bin", "offset": 0, "cpu_id": "intellivision.cpu_cp1610", "entry_pc": 0, "paired_audio_id": "intellivision.psg_8914"},
            {"target_id": "colecovision.ram_1k", "path": "coleco_v5.bin", "offset": 0, "cpu_id": "colecovision.cpu_z80a", "entry_pc": 0, "init_sp": 0x03F0, "paired_audio_id": "colecovision.psg_sn76489"},
            {"target_id": "pce.ram_8k", "path": "pce_v5.bin", "offset": 0x0200, "cpu_id": "pce.cpu_huc6280", "entry_pc": 0x0200, "paired_audio_id": "pce.psg_huc6280"},
            {"target_id": "snes.wram_128k", "path": "snes5a22_v5.bin", "offset": 0x0200, "cpu_id": "snes.cpu_5a22", "entry_pc": 0x0200},
            {"target_id": "segacd.prg_ram_512k", "path": "segacd_v5.bin", "offset": 0, "cpu_id": "segacd.cpu_m68000_sub", "paired_audio_id": "segacd.pcm_rf5c164"},
            {"target_id": "neogeo.work_ram_64k", "path": "neogeo_v5.bin", "offset": 0, "cpu_id": "neogeo.cpu_m68000", "paired_audio_id": "neogeo.fm_ym2610"},
            {"target_id": "3do.dram_2m", "path": "3do_v5.bin", "offset": 0, "cpu_id": "3do.cpu_arm60", "entry_pc": 0, "init_sp": 0x001FF000, "paired_audio_id": "3do.clio_dspp"},
            {"target_id": "saturn.sound_ram_512k", "path": "sat68k_v5.bin", "offset": 0, "cpu_id": "saturn.cpu_m68ec000", "paired_audio_id": "saturn.scsp_fh1"},
            {"target_id": "dreamcast.audio_ram_2m", "path": "aica_v5.bin", "offset": 0, "cpu_id": "dreamcast.aica_arm7", "entry_pc": 0, "init_sp": 0x001FF000, "paired_audio_id": "dreamcast.aica_dsp"},
            {"target_id": "gbc.wram_32k", "path": "gbc_v5.bin", "offset": 0, "cpu_id": "gbc.cpu_cgb", "entry_pc": 0xC000, "init_sp": 0xDFF0, "paired_audio_id": "gbc.apu_cgb"},
            {"target_id": "gamegear.ram_8k", "path": "gg_v5.bin", "offset": 0, "cpu_id": "gamegear.cpu_z80a", "entry_pc": 0, "init_sp": 0x1FF0, "paired_audio_id": "gamegear.psg_stereo"},
            {"target_id": "lynx.dram_64k", "path": "lynx_v5.bin", "offset": 0x0200, "cpu_id": "lynx.mikey_cpu", "entry_pc": 0x0200, "paired_audio_id": "lynx.mikey_audio"},
            {"target_id": "ngpc.ram_12k", "path": "ngpc_v5.bin", "offset": 0, "cpu_id": "ngpc.cpu_tlcs900h", "entry_pc": 0, "paired_audio_id": "ngpc.t6w28_psg"},
            {"target_id": "wsc.sram_64k", "path": "wsc_v5.bin", "offset": 0, "cpu_id": "wsc.cpu_v30mz", "entry_pc": 0, "init_sp": 0x3FF0, "paired_audio_id": "wsc.sphinx_audio"},
            # 3 programmable cartridge CPU add-ons!
            {"target_id": "snes.superfx_ram_64k", "path": "superfx_v5.bin", "offset": 0, "cpu_id": "snes.addon_superfx", "entry_pc": 0},
            {"target_id": "snes.sa1_iram_2k", "path": "sa1_v5.bin", "offset": 0x0200, "cpu_id": "snes.addon_sa1", "entry_pc": 0x0200},
            {"target_id": "snes.st018_ram_16k", "path": "st018_v5.bin", "offset": 0, "cpu_id": "snes.addon_st018", "entry_pc": 0, "init_sp": 0x3FF0},
        ],
    }
    man_path = out_dir / ("sluice_base.images.json" if use_pvs else "sluice_v5.images.json")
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
    ap.add_argument("--out-dir", type=Path, default=ROOT / "out" / "sluice-v5-guest")
    args = ap.parse_args()
    p = build_all_v5(args.out_dir)
    print(f"Built IDEA-0002 v5 (33 CPUs / 34 Sound Chips / 24 Cartridge Add-Ons) suite at {p}")
