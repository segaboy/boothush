"""Build a firmware-free interactive 6502 guest and capture a short replay.

Run from the repository root with python examples/player.py build/boothush out/player
using a new output directory. See docs/machine-player.md for controls and playback.
"""

import argparse
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
sys.path.insert(0, str(ROOT / "ports" / "quake-idea0002"))
from boothush import BootHush
from guest_asm import Asm6502


CPU, RAM = "atari7800.cpu_6502c", "dreamcast.main_ram_16m"
PORT, FRAME, ENTRY = 0x6000, 0x4000, 0x200
X, ROW, BUTTONS, TINT, PTR, ERASING = 0x10, 0x11, 0x12, 0x13, 0x14, 0x16


def image():
    # Fixed RAM holds guest code and address tables. The next five pages
    # hold a static star field. Only the guest can move or publish the ship.
    memory = bytearray(FRAME + 320 * 240)
    for y in range(240):
        for x in range(320):
            dot = (53*x + 11*y + x*y) % 337 == 1
            color = 0x72 if dot else 0x05 if y % 16 == 0 or x % 16 == 0 else 0x01
            if x in (14, 305) or y in (14, 225):
                color = 0x0E
            memory[FRAME + y*320 + x] = color

    a = Asm6502(ENTRY, 0x1000 - ENTRY)
    a.label("start")
    a.lda_imm(8)
    a.sta_zp(X)
    a.lda_imm(6*18)
    a.sta_zp(ROW)
    a.label("frame")
    a.lda_abs(PORT)
    a.sta_zp(BUTTONS)
    a.lda_abs(PORT + 1)
    a.and_imm(2)
    a.beq("normal")
    a.lda_imm(0xBC)
    a.label("normal")
    a.sta_zp(TINT)
    for button, axis, edge, delta in [(1, ROW, 0, -18), (2, ROW, 216, 18),
                                      (4, X, 0, -1), (8, X, 17, 1)]:
        done = f"done{button}"
        a.lda_zp(BUTTONS)
        a.and_imm(button)
        a.beq(done)
        a.lda_zp(axis)
        a.cmp_imm(edge)
        a.beq(done)
        a.clc()
        a.op1(0x69, delta, "ADC #step")
        a.sta_zp(axis)
        a.label(done)
    a.lda_zp(ROW)
    a.clc()
    a.op1(0x65, X, "ADC X")
    a.op0(0xAA, "TAX")

    # XOR twice around the publication to restore the star field. The saved
    # image remains visible while the 6502 works on the next frame.
    a.lda_imm(0)
    a.sta_zp(ERASING)
    a.label("paint")
    colors = {"#": 0xFF, "o": 0x1E, "*": 0xEC}
    ship = [".......##", ".......##", "......####", "......#oo#",
            ".....##oo##", ".....######", "....########", "....########",
            "...##########", "..############", ".###..####..###", ".##...####...##",
            "......****", ".......**", ".......**"]
    # Each aligned 16-pixel row fits wholly in one 16 KiB bank. Index the
    # three parallel tables with the ship's cell (0..233) for every scanline.
    for y, row in enumerate(ship):
        table = 0x1000 + y * 768
        for cell in range(18 * 13):
            cy, cx = divmod(cell, 18)
            pos = FRAME + ((cy+1)*16+y)*320 + (cx+1)*16
            memory[table + cell] = pos >> 14
            memory[table + 256 + cell] = pos & 255
            memory[table + 512 + cell] = 0x80 | ((pos >> 8) & 63)
        a.op2(0xBD, table, "LDA bank,X")
        a.sta_abs(0x7FF0)
        a.op2(0xBD, table + 256, "LDA lo,X")
        a.sta_zp(PTR)
        a.op2(0xBD, table + 512, "LDA hi,X")
        a.sta_zp(PTR + 1)
        for x, token in enumerate(row):
            if token != ".":
                a.ldy_imm(x)
                a.lda_imm(colors[token])
                a.eor_zp(TINT)
                a.op1(0x51, PTR, "EOR (ptr),Y")
                a.op1(0x91, PTR, "STA (ptr),Y")

    a.lda_zp(ERASING)
    a.bne("delay")
    a.sta_abs(PORT + 2)
    a.inc_zp(ERASING)
    a.jmp("paint")
    a.label("delay")
    a.ldy_imm(130)
    a.label("outer")
    a.ldx_imm(0)
    a.label("inner")
    a.dex()
    a.bne("inner")
    a.dey()
    a.bne("outer")
    a.jmp("frame")
    memory[ENTRY:0x1000] = a.link("start")
    return memory


def build(bh, output):
    output.mkdir(parents=True, exist_ok=False)
    machine, images = output / "player.bhm", output / "images.json"
    bh.write_machine(machine, ROOT / "boards" / "idea0002-full-v17.lock.json", [CPU, RAM],
                     board_id="player-example", boot_cpu=CPU,
                     player=dict(cpu=CPU, memory=RAM, offset=FRAME, port=PORT))
    binary = output / "ship.bin"
    binary.write_bytes(image())
    bh.write_images(images, machine, [dict(path=binary, target_id=RAM, cpu_id=CPU, entry_pc=ENTRY)])
    replay = output / "buttons.json"
    events = [dict(time_ns=t, device_id="board.player_io", pin="buttons", value=mask)
              for t, mask in [(0, 8), (250000000, 513), (500000000, 0)]]
    replay.write_text(json.dumps(dict(events=events), indent=2), encoding="utf-8")
    return bh.run(machine, images, ticks=1000000, until_us=650000, evidence=output / "run",
                  video_fps=10, replay=replay, inspect=[(RAM, X, 4)])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("boothush")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    report = build(BootHush(args.boothush), args.output)
    print(report["status"], report["video"]["published_frames"], "frames published")
    print(args.output / "run" / "frame.ppm")
