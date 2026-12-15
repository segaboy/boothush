"""Run original ARM60 and ST018 programs against the v14 publication path."""
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh
from tideworks_gpu import ARM, WORKER, DRAM, RAM, Guest, pair


BOARD = ROOT / "boards/idea0002-full-v14.lock.json"
VDP = "sega32x.vdp_315_5781"


def select(guest, address):
    guest.pool.append((len(guest.code), address))
    guest.code.append(0xe59f0000)  # LDR R0,=address


def halfword(guest, offset, value):
    if not 0 <= offset <= 255:
        raise ValueError("STRH offset is out of range")
    guest.pool.append((len(guest.code), value))
    guest.code.extend((0xe59f1000, 0xe1c010b0 | (offset & 0xf) | ((offset & 0xf0) << 4)))


def status(guest, offset):
    guest.code.extend((0xe1d010ba, 0xe5821000 | offset))  # LDRH FS / STR to shared DRAM


def scene(mode, line, wide):
    arm, worker = Guest(), Guest(worker=True)
    # Four red pixels at the window origin from the PS1. One blue pixel
    # immediately after them from RGB565 PVR2 scanout.
    arm.write(4, 0, 0x08000027, 0x05000000, 0x03000000)
    arm.write(0, 0xa0000000, pair(192, 68), pair(4, 1), pair(31, 31), pair(31, 31))
    select(arm, 0x08000000)
    arm.write(0x44, 5)
    arm.write(0x50, 0)
    arm.write(0x5c, 319 | (479 << 10) | (1 << 20))
    select(arm, 0x04000000 + 68*1280 + 196*2)
    arm.write(0, 31)
    select(arm, 0x09040000)
    if wide:
        arm.write(0, mode)  # illegal 32-bit MMIO
    for offset, value in ((0, mode), (16, 0), (18, 192), (20, 68)):
        halfword(arm, offset, value)
    arm.signal(1)
    worker.wait(1)

    # Repeat a single row, checking the 32-bit and 16-bit RAM write paths.
    for index, color in enumerate((0xffff, 0x83e0)):
        select(worker, 0x09000000 + 0x20000*index)
        for i in range(0, 56, 4):
            worker.write(i, pair(256, 256))
        if index:
            halfword(worker, 54, line)
        select(worker, 0x09000200 + 0x20000*index)
        worker.write(0, pair(color, 0x8000))  # foreground, then key
        halfword(worker, 4, 31)               # behind opaque PVR2
    worker.signal(2)
    arm.wait(2)
    arm.code.extend((0xe3a03405, 0xe5831008))     # publish bank 0
    arm.signal(3)
    worker.wait(3)
    select(worker, 0x09040000)
    halfword(worker, 10, 1)
    worker.signal(4)
    arm.wait(4)
    status(arm, 4)
    arm.code.append(0xe5831008)                   # publish bank 1
    status(arm, 8)
    halfword(arm, 10, 0)                          # pending, never published
    status(arm, 12)
    select(arm, 0x09020000)
    arm.write(512, 0)                             # cannot alter the latched PPM
    return arm.image(), worker.image()


class VdpTests(unittest.TestCase):
    def boot(self, mode=2, line=256, wide=False, fault=None):
        arm, worker = scene(mode, line, wide)
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            images = []
            for cpu, target, program in ((ARM, DRAM, arm), (WORKER, RAM, worker)):
                filename = cpu + ".bin"
                (root / filename).write_bytes(program)
                images.append(dict(cpu_id=cpu, entry_pc=0, target_id=target, path=filename))
            config = root / "images.json"
            config.write_text(json.dumps(dict(board_lock_sha256=json.loads(BOARD.read_bytes())["lock_sha256"],
                                              images=images)), encoding="ascii")
            code, out, err = run_bh("--machine", "custom", "--board", BOARD, "--images", config,
                                    "--ticks", 10000, "--timeout-ms", 5000, "--inspect-bank", DRAM+":0x3000:16",
                                    "--evidence", root / "capture", "--activity-json", root / "activity.json")
            self.assertEqual(code, int(fault is not None),
                             json.loads(out).get("fault") if out.startswith("{") else (out + err)[:1000])
            result = json.loads(out)
            if fault:
                self.assertEqual(result["status"], "bus_fault")
                self.assertEqual((result["fault"]["device"], result["fault"]["code"]), (VDP, fault))
                return
            self.assertEqual(result["inspections"][0]["bytes"], struct.pack("<4I", 4, 0x2000, 0x2001, 0x2001).hex())
            self.assertEqual(result["video"]["published_frames"], 2)
            report = result["devices"][VDP]
            for key, expected in dict(frames=2, mode=2, fs=1, swaps=1, register_writes=6,
                                      line_reads=56, pixels_read=7168, visible_pixels=56, output_pixels=224,
                                      bank0_reads=3612, bank1_reads=3612).items():
                self.assertEqual(report[key], expected, key)
            activity = json.loads((root / "activity.json").read_bytes())
            for index in (0, 1):
                bank = activity["banks"][f"sega32x.fb_dram_{index}_128k"]
                self.assertEqual(bank["reads"], 3612)
            expected = bytearray(640*480*3)
            for y in range(68, 124):
                pos = 3*(y*640+192)
                expected[pos:pos+6] = bytes((0, 255, 0))*2
            pos = 3*(68*640+194)
            expected[pos:pos+9] = bytes((255, 0, 0))*2 + bytes((0, 0, 255))
            capture = (root / "capture/frame.ppm").read_bytes()
            self.assertTrue(capture == b"P6\n640 480\n255\n" + expected, "latched 32X composition differs")

    def test_dual_bank_scanout(self):
        self.boot()

    def test_invalid_register_and_line(self):
        self.boot(wide=True, fault="illegal_access_width")
        self.boot(mode=1, fault="invalid_register_access")
        self.boot(line=255, fault="invalid_display_route")
        self.boot(line=65217, fault="invalid_display_route")
