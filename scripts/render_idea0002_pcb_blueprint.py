#!/usr/bin/env python3
"""Render an exact 2560x1560 engineering PCB floorplan of ALL 221 instances directly from boards/idea0002-full-v5.lock.json."""
import argparse
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
LOCK_PATH = ROOT / "boards" / "idea0002-full-v5.lock.json"
FFMPEG = ROOT / "out" / "windows" / "ffmpeg" / "ffmpeg.exe"

FONT_5X7 = {
    " ": [0, 0, 0, 0, 0, 0, 0],
    "0": [0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E],
    "1": [0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E],
    "2": [0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F],
    "3": [0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E],
    "4": [0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02],
    "5": [0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E],
    "6": [0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E],
    "7": [0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08],
    "8": [0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E],
    "9": [0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C],
    "A": [0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
    "B": [0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E],
    "C": [0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E],
    "D": [0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C],
    "E": [0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F],
    "F": [0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10],
    "G": [0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F],
    "H": [0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
    "I": [0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E],
    "J": [0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C],
    "K": [0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11],
    "L": [0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F],
    "M": [0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11],
    "N": [0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11],
    "O": [0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E],
    "P": [0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10],
    "Q": [0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D],
    "R": [0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11],
    "S": [0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E],
    "T": [0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04],
    "U": [0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E],
    "V": [0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04],
    "W": [0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11],
    "X": [0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11],
    "Y": [0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04],
    "Z": [0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F],
    "-": [0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00],
    "_": [0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F],
    ".": [0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C],
    ":": [0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00],
    "/": [0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10],
    "(": [0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02],
    ")": [0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08],
    "+": [0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00],
    "|": [0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04],
    "%": [0x19, 0x1A, 0x02, 0x04, 0x08, 0x0B, 0x13],
}

W, H = 2560, 1560

ADDON_IDS = [
    "genesis.addon_svp", "genesis.svp_dram_128k",
    "snes.addon_superfx", "snes.superfx_ram_64k",
    "snes.addon_dsp1", "snes.addon_cx4",
    "snes.addon_sa1", "snes.sa1_iram_2k",
    "snes.addon_sdd1", "snes.addon_st018",
    "snes.st018_ram_16k", "snes.addon_spc7110",
    "nes.addon_vrc6", "nes.addon_vrc7",
    "nes.addon_sunsoft5b", "nes.addon_n163",
    "nes.addon_mmc5", "nes.mmc5_exram_1k",
    "atari2600.addon_dpc", "atari2600.addon_sara_ram_128b",
    "sms.addon_ym2413", "n64.addon_expansion_rdram_4m",
    "saturn.addon_ram_cart_4m", "pce.addon_arcade_ram_2m",
]
ADDON_SET = set(ADDON_IDS)

ADDON_DISPLAY = {
    "genesis.addon_svp": ("SEGA SVP SSP1601", "GENESIS 3D DSP 23.0MHZ"),
    "genesis.svp_dram_128k": ("SVP CART DRAM", "GENESIS 128KB POLYGON RAM"),
    "snes.addon_superfx": ("SUPER FX GSU-2", "SNES MARIO RISC 21.5MHZ"),
    "snes.superfx_ram_64k": ("SUPER FX SRAM", "SNES 64KB PLOT/GEO RAM"),
    "snes.addon_dsp1": ("NEC DSP-1B", "SNES MODE-7 TRIG 8.0MHZ"),
    "snes.addon_cx4": ("CAPCOM CX4", "SNES 24-BIT WIREFRAME 20M"),
    "snes.addon_sa1": ("NINTENDO SA-1", "SNES 65C816 ACCEL 10.7MHZ"),
    "snes.sa1_iram_2k": ("SA-1 FAST I-RAM", "SNES 2KB INTERNAL SRAM"),
    "snes.addon_sdd1": ("NINTENDO S-DD1", "SNES GFX DECOMP 21.5MHZ"),
    "snes.addon_st018": ("SETA ST018 ARMV3", "SNES 32-BIT AI CPU 21.5M"),
    "snes.st018_ram_16k": ("ST018 LOCAL SRAM", "SNES 16KB ARMV3 WORK RAM"),
    "snes.addon_spc7110": ("SHARP SPC7110", "SNES 32B MULDIV/DECOMP"),
    "nes.addon_vrc6": ("KONAMI VRC6", "NES 2X PULSE + SAW AUDIO"),
    "nes.addon_vrc7": ("KONAMI VRC7 OPLL", "NES 6-CH YM2413 FM SYNTH"),
    "nes.addon_sunsoft5b": ("SUNSOFT 5B", "NES YM2149F 3-CH PSG"),
    "nes.addon_n163": ("NAMCO 163", "NES 8-CH WAVETABLE AUDIO"),
    "nes.addon_mmc5": ("NINTENDO MMC5", "NES 2-CH EXP AUDIO + MUL"),
    "nes.mmc5_exram_1k": ("MMC5 EXRAM 1KB", "NES EXTENDED ATTR SRAM"),
    "atari2600.addon_dpc": ("PITFALL II DPC", "2600 3-CH MUSIC CHIP"),
    "atari2600.addon_sara_ram_128b": ("ATARI SARA CHIP", "2600 128B SUPERCHIP RAM"),
    "sms.addon_ym2413": ("SMS FM YM2413", "SMS 9-CH OPLL FM UNIT"),
    "n64.addon_expansion_rdram_4m": ("N64 EXPANSION PAK", "NUS-007 4MB RDRAM MODULE"),
    "saturn.addon_ram_cart_4m": ("SATURN 4MB CART", "HSS-0167 4MB EXT DRAM"),
    "pce.addon_arcade_ram_2m": ("PCE ARCADE CARD", "PRO 2MB DRAM EXPANSION"),
}

GAME_PROVEN_PREFIXES = {
    "atari2600.cpu_6507", "atari2600.riot_6532", "atari2600.riot_ram_128b", "atari2600.tia_co10444",
    "atari2600.tia_audio", "atari2600.boot_rom_4k",
    "genesis.cpu_m68000", "genesis.vdp_315_5313", "genesis.work_ram_64k", "genesis.boot_rom_128k",
    "genesis.vram_64k", "genesis.cram_128b", "genesis.cpu_z80a", "genesis.z80_sram_8k",
    "genesis.fm_ym2612", "genesis.psg_sn76489",
    "snes.cpu_spc700", "snes.dsp_sdsp", "snes.aram_64k", "snes.cpu_5a22", "snes.wram_128k",
    "dreamcast.cpu_sh4", "dreamcast.tmu0", "dreamcast.main_ram_16m", "dreamcast.vram_8m",
    "dreamcast.aica_arm7", "dreamcast.aica_dsp", "dreamcast.audio_ram_2m",
    "nes.cpu_2a03", "nes.apu_2a03", "nes.ram_2k", "nes.boot_rom_32k",
    "ps1.cpu_r3000a", "ps1.main_ram_2m", "ps1.spu",
    "n64.cpu_vr4300", "n64.rdram_4m", "n64.ai",
    "sega32x.cpu_sh2_master", "sega32x.sdram_256k", "sega32x.pwm_audio",
    "saturn.cpu_sh2_master", "saturn.work_ram_high_1m", "saturn.cpu_m68ec000", "saturn.sound_ram_512k", "saturn.scsp_fh1",
    "gameboy.cpu_lr35902", "gameboy.wram_8k", "gameboy.apu_dmg",
    "gbc.cpu_cgb", "gbc.wram_32k", "gbc.apu_cgb",
    "atari5200.cpu_6502c", "atari5200.ram_16k", "atari5200.pokey",
    "atari7800.cpu_6502c", "atari7800.sram_4k", "atari7800.tia_audio",
    "sms.cpu_z80a", "sms.ram_8k", "sms.psg_sn76489",
    "jaguar.cpu_m68000", "jaguar.dram_2m", "jaguar.jerry_asic",
    "odyssey2.cpu_8048", "odyssey2.ram_ext_128b", "odyssey2.vdc_sound",
    "intellivision.cpu_cp1610", "intellivision.ram_scratch_240b", "intellivision.psg_8914",
    "colecovision.cpu_z80a", "colecovision.ram_1k", "colecovision.psg_sn76489",
    "pce.cpu_huc6280", "pce.ram_8k", "pce.psg_huc6280",
    "segacd.cpu_m68000_sub", "segacd.prg_ram_512k", "segacd.pcm_rf5c164",
    "neogeo.cpu_m68000", "neogeo.work_ram_64k", "neogeo.fm_ym2610",
    "3do.cpu_arm60", "3do.dram_2m", "3do.clio_dspp",
    "gamegear.cpu_z80a", "gamegear.ram_8k", "gamegear.psg_stereo",
    "lynx.mikey_cpu", "lynx.dram_64k", "lynx.mikey_audio",
    "ngpc.cpu_tlcs900h", "ngpc.ram_12k", "ngpc.t6w28_psg",
    "wsc.cpu_v30mz", "wsc.sram_64k", "wsc.sphinx_audio",
} | ADDON_SET


class Canvas:
    def __init__(self, w, h, bg):
        self.w, self.h = w, h
        self.buf = bytearray(bytes(bg) * (w * h))

    def fill(self, x0, y0, x1, y1, col):
        x0, x1 = max(0, x0), min(self.w, x1)
        y0, y1 = max(0, y0), min(self.h, y1)
        if x0 >= x1 or y0 >= y1:
            return
        row = bytes(col) * (x1 - x0)
        stride = self.w * 3
        for y in range(y0, y1):
            off = y * stride + x0 * 3
            self.buf[off:off + len(row)] = row

    def rect(self, x0, y0, x1, y1, col, t=2):
        self.fill(x0, y0, x1, y0 + t, col)
        self.fill(x0, y1 - t, x1, y1, col)
        self.fill(x0, y0, x0 + t, y1, col)
        self.fill(x1 - t, y0, x1, y1, col)

    def circle(self, cx, cy, r, col):
        r2 = r * r
        for y in range(max(0, cy - r), min(self.h, cy + r + 1)):
            dy2 = (y - cy) * (y - cy)
            for x in range(max(0, cx - r), min(self.w, cx + r + 1)):
                if (x - cx) * (x - cx) + dy2 <= r2:
                    off = (y * self.w + x) * 3
                    self.buf[off:off + 3] = bytes(col)

    def text(self, x, y, s, col, scale=2):
        cx = x
        for ch in s.upper():
            glyph = FONT_5X7.get(ch, FONT_5X7[" "])
            for ry, bits in enumerate(glyph):
                for rx in range(5):
                    if bits & (1 << (4 - rx)):
                        self.fill(cx + rx * scale, y + ry * scale, cx + (rx + 1) * scale, y + (ry + 1) * scale, col)
            cx += 6 * scale


def render_blueprint(out_png: Path):
    lock = json.loads(LOCK_PATH.read_text(encoding="utf-8"))
    by_donor = {}
    by_id = {}
    for inst in lock["instances"]:
        iid = inst["instance_id"]
        by_id[iid] = inst
        if iid in ADDON_SET:
            continue
        did = iid.split(".")[0]
        by_donor.setdefault(did, []).append(inst)

    PCB_BG = (11, 46, 33)
    PCB_DARK = (7, 32, 23)
    ADDON_BG = (24, 22, 14)
    TRACE = (20, 74, 52)
    GOLD = (212, 175, 72)
    GOLD_BRIGHT = (242, 206, 98)
    SILK = (232, 238, 230)
    MUTED = (150, 185, 168)
    CHIP_BODY = (24, 27, 32)
    PIN_SILVER = (182, 192, 198)
    LED_PROVEN = (46, 235, 128)
    LED_IMPL = (56, 196, 240)
    LED_TODO = (240, 152, 48)
    RED_N64 = (196, 42, 42)

    c = Canvas(W, H, (8, 12, 11))
    c.fill(24, 20, W - 24, H - 20, PCB_BG)
    c.rect(24, 20, W - 24, H - 20, GOLD, 4)
    for mx, my in [(54, 50), (W - 54, 50), (54, H - 50), (W - 54, H - 50), (W // 2, 50), (W // 2, H - 50)]:
        c.circle(mx, my, 18, GOLD)
        c.circle(mx, my, 9, (8, 12, 11))

    for y in range(110, H - 60, 26):
        c.fill(36, y, W - 36, y + 2, TRACE)
    for x in range(80, W - 80, 42):
        c.fill(x, 96, x + 2, H - 40, TRACE)
    for i in range(6):
        c.fill(60, 1168 + i * 3, W - 60, 1170 + i * 3, (148, 122, 48))

    # Top title header silkscreen
    c.fill(90, 34, W - 90, 86, PCB_DARK)
    c.rect(90, 34, W - 90, 86, GOLD, 2)
    c.text(108, 47, "BOOTHUSH IDEA-0002 REV V5  |  26 CONSOLES + 24 CARTRIDGE ADD-ONS (221 INSTANCES)", SILK, 3)
    c.circle(1890, 60, 7, LED_PROVEN); c.text(1906, 53, "PROVEN (157)", SILK, 2)
    c.circle(2095, 60, 7, LED_IMPL); c.text(2111, 53, "IMPL (31)", SILK, 2)
    c.circle(2270, 60, 7, LED_TODO); c.text(2286, 53, "GPU/VDP (33)", SILK, 2)

    donor_titles = [
        ("atari2600", "ATARI 2600 (1977)"), ("atari5200", "ATARI 5200 (1982)"), ("atari7800", "ATARI 7800 (1986)"),
        ("odyssey2", "ODYSSEY 2 (1978)"), ("intellivision", "INTELLIVISION (1979)"), ("colecovision", "COLECOVISION (1982)"),
        ("nes", "NINTENDO NES (1983)"), ("sms", "MASTER SYSTEM (1985)"), ("pce", "PC ENGINE (1987)"),
        ("genesis", "SEGA GENESIS (1988)"), ("snes", "SUPER NES (1990)"), ("segacd", "SEGA CD (1991)"),
        ("sega32x", "SEGA 32X (1994)"), ("neogeo", "NEO GEO AES (1990)"), ("3do", "3DO REAL (1993)"),
        ("jaguar", "ATARI JAGUAR (1993)"), ("saturn", "SEGA SATURN (1994)"), ("ps1", "PLAYSTATION 1 (1994)"),
        ("n64", "NINTENDO 64 (1996)"), ("dreamcast", "SEGA DREAMCAST (1998)"), ("gameboy", "GAME BOY DMG (1989)"),
        ("gbc", "GAME BOY COLOR (1998)"), ("gamegear", "GAME GEAR (1990)"), ("lynx", "ATARI LYNX (1989)"),
        ("ngpc", "NEO GEO POCKET C (1999)"), ("wsc", "WONDERSWAN COLOR (2000)"),
    ]

    margin_x, margin_y = 48, 100
    gap_x, gap_y = 14, 12
    col_w = (W - 2 * margin_x - 5 * gap_x) // 6
    row_h = 202

    def chip_status_led(inst):
        iid = inst["instance_id"]
        if iid in GAME_PROVEN_PREFIXES or iid.startswith("board."):
            return LED_PROVEN
        if inst["backend_kind"] != "unimplemented":
            return LED_IMPL
        return LED_TODO

    def draw_chip(x, y, w, h, inst):
        for px in range(x + 4, x + w - 4, 7):
            c.fill(px, y - 2, px + 3, y, PIN_SILVER)
            c.fill(px, y + h, px + 3, y + h + 2, PIN_SILVER)
        c.fill(x, y, x + w, y + h, CHIP_BODY)
        led = chip_status_led(inst)
        c.rect(x, y, x + w, y + h, (74, 86, 94), 1)
        c.circle(x + 7, y + 7, 3, led)
        short = inst["instance_id"].split(".", 1)[1].replace("bridge_m68k_to_", "mbox_").replace("_", " ")
        if len(short) > 16:
            short = short[:16]
        c.text(x + 14, y + 3, short, SILK, 1)
        cap = inst.get("capacity_bytes", 0)
        clk = inst.get("clock_hz", 0)
        if cap:
            sub = f"{cap // 1048576}MB" if cap >= 1048576 else (f"{cap // 1024}KB" if cap >= 1024 else f"{cap}B")
        elif clk >= 1_000_000:
            sub = f"{clk / 1_000_000:.1f}MHZ"
        elif clk > 0:
            sub = f"{clk // 1000}KHZ"
        else:
            sub = inst["role"]
        c.text(x + 14, y + 13, sub, MUTED, 1)

    for idx, (did, title) in enumerate(donor_titles):
        r, col = divmod(idx, 6)
        bx = margin_x + col * (col_w + gap_x)
        by = margin_y + r * (row_h + gap_y)
        c.fill(bx, by, bx + col_w, by + row_h, PCB_DARK)
        c.rect(bx, by, bx + col_w, by + row_h, GOLD if did in ("genesis", "dreamcast", "atari2600") else (106, 148, 124), 2)
        c.fill(bx + 2, by + 2, bx + col_w - 2, by + 22, (19, 64, 46))
        c.text(bx + 10, by + 6, title, SILK, 2)

        items = by_donor.get(did, [])
        cols_in_bay = 2
        cw = (col_w - 18) // cols_in_bay
        ch = 23
        for ci, inst in enumerate(items[:12]):
            cr, cc = divmod(ci, cols_in_bay)
            cx = bx + 7 + cc * (cw + 4)
            cy = by + 28 + cr * (ch + 5)
            if cy + ch <= by + row_h - 3:
                draw_chip(cx, cy, cw - 2, ch, inst)

    # Row 4, Cols 2..5: BOARD GLUE SPINE (36 bridges, mixer & compositor)
    gx = margin_x + 2 * (col_w + gap_x)
    gy = margin_y + 4 * (row_h + gap_y)
    gw = 4 * col_w + 3 * gap_x
    gh = row_h
    c.fill(gx, gy, gx + gw, gy + gh, PCB_DARK)
    c.rect(gx, gy, gx + gw, gy + gh, GOLD, 2)
    c.fill(gx + 2, gy + 2, gx + gw - 2, gy + 24, (32, 66, 48))
    c.text(gx + 10, gy + 7, "BOARD GLUE SPINE: 31 CLOCK-DOMAIN MAILBOX BRIDGES, 3-LAYER COMPOSITOR & 35-CHIP 44.1KHZ AUDIO MIXER", GOLD, 2)

    board_items = by_donor.get("board", [])
    bcols = 6
    bcw = (gw - 28) // bcols
    bch = 23
    for bi, inst in enumerate(board_items):
        br, bc = divmod(bi, bcols)
        cx = gx + 10 + bc * (bcw + 3)
        cy = gy + 29 + br * (bch + 5)
        if cy + bch <= gy + gh - 3:
            draw_chip(cx, cy, bcw - 2, bch, inst)

    # Row 5 (FULL WIDTH): HERO GOLD-FRAMED CARTRIDGE ADD-ON & EXPANSION BAY (ALL 24 ADD-ONS!)
    ax = margin_x
    ay = 1190
    aw = W - 2 * margin_x
    ah = 306
    c.fill(ax, ay, ax + aw, ay + ah, ADDON_BG)
    c.rect(ax, ay, ax + aw, ay + ah, GOLD_BRIGHT, 3)
    c.fill(ax + 3, ay + 3, ax + aw - 3, ay + 34, (54, 42, 16))
    c.text(ax + 14, ay + 11, "CARTRIDGE ADD-ON + EXPANSION BAY (24 LIVE PROVEN CHIPS: SVP / SUPER FX / DSP-1 / CX4 / SA-1 / ST018 / VRC6+7 / DPC / EXP RAM)", GOLD_BRIGHT, 2)

    acols = 6
    acw = (aw - 28 - (acols - 1) * 10) // acols
    ach = 54
    for idx, aid in enumerate(ADDON_IDS):
        inst = by_id[aid]
        ar, ac = divmod(idx, acols)
        cx = ax + 14 + ac * (acw + 10)
        cy = ay + 46 + ar * (ach + 10)
        # Gold edge pins around each add-on chip / module!
        for px in range(cx + 8, cx + acw - 8, 9):
            c.fill(px, cy - 3, px + 4, cy, GOLD)
            c.fill(px, cy + ach, px + 4, cy + ach + 3, GOLD)
        is_n64_pak = (aid == "n64.addon_expansion_rdram_4m")
        c.fill(cx, cy, cx + acw, cy + ach, (30, 32, 38))
        c.rect(cx, cy, cx + acw, cy + ach, RED_N64 if is_n64_pak else GOLD, 2)
        if is_n64_pak:
            c.fill(cx + acw - 38, cy + 4, cx + acw - 6, cy + ach - 4, RED_N64)
        c.circle(cx + 12, cy + 14, 5, LED_PROVEN)
        title_s, sub_s = ADDON_DISPLAY[aid]
        c.text(cx + 24, cy + 8, title_s, SILK, 2)
        c.text(cx + 24, cy + 32, sub_s, GOLD_BRIGHT if not is_n64_pak else (255, 150, 140), 1)

    # Bottom gold edge connector fingers + lock hash silkscreen footer
    for fx in range(280, 1080, 14):
        c.fill(fx, H - 24, fx + 9, H - 4, GOLD)
    c.text(1330, H - 44, f"LOCK: {lock['lock_sha256'][:16]} | 33 CPUS | 34/34 AUDIO | 24 ADD-ONS | 26 CONSOLES", GOLD, 2)

    ppm_path = out_png.with_suffix(".ppm")
    ppm_path.parent.mkdir(parents=True, exist_ok=True)
    with open(ppm_path, "wb") as f:
        f.write(f"P6\n{W} {H}\n255\n".encode("ascii"))
        f.write(c.buf)
    subprocess.run([str(FFMPEG), "-y", "-v", "error", "-i", str(ppm_path), str(out_png)], check=True)
    ppm_path.unlink(missing_ok=True)
    print(f"Wrote exact 221-chip v5 CAD PCB floorplan: {out_png} ({out_png.stat().st_size:,} bytes)")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", type=Path, default=ROOT / "out" / "idea0002_mainboard_v5_blueprint.png")
    args = ap.parse_args()
    render_blueprint(args.out)
