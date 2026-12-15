"""Exercise a complete v15 guest publication with all four display layers."""
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh
from test_32x_vdp import halfword, select
from tideworks_gpu import ARM, WORKER, DRAM, RAM, Guest, pair

BOARD = ROOT / "boards/idea0002-full-v15.lock.json"
VDP = "saturn.vdp1"
VRAM = "saturn.vdp1_vram_512k"
WIDTH, HEIGHT = 176, 104
X, Y = 232, 328


def scene(fault):
    arm, worker = Guest(), Guest(worker=True)
    # Four red PS1 pixels, followed by two blue PVR2 pixels.
    arm.write(4, 0, 0x08000027, 0x05000000, 0x03000000)
    arm.write(0, 0xa0000000, pair(X, Y), pair(4, 1), pair(31, 31), pair(31, 31))
    select(arm, 0x08000000)
    arm.write(0x44, 5)
    arm.write(0x50, 0)
    arm.write(0x5c, 319 | (479 << 10) | (1 << 20))
    select(arm, 0x04000000 + Y * 1280 + (X + 4) * 2)
    arm.write(0, pair(31, 31))

    # Draw one yellow 32X source pixel on top of all other layers.
    select(arm, 0x09040000)
    for offset, value in ((0, 2), (18, X), (20, Y)):
        halfword(arm, offset, value)
    select(arm, 0x09000000)
    arm.write(0, pair(256, 576))
    # Keep all rows after the first transparent.
    for i in range(4, 56, 4):
        arm.write(i, pair(576, 576))
    arm.write(512, 0x83ff)

    # ARM60 builds the list. The ST018 writes a four-corner shading table,
    # triggers the plot, then overwrites VRAM before the ARM60 publishes.
    select(arm, 0x0a000000)
    arm.write(0, 0x5000 if fault == "loop" else 0)
    arm.write(4, 0xac)
    arm.write(8, pair(0x200, (WIDTH // 8 << 8) | HEIGHT))
    arm.write(12, pair(X - 64, Y - 224))
    arm.write(28, 8)
    halfword(arm, 32, 0x8000)
    arm.signal(1)
    worker.wait(1)
    select(worker, 0x0a000000)
    for i in (64, 68):
        worker.write(i, pair(0x4200, 0x4200))
    select(worker, 0x0a080000)
    if fault == "wide":
        worker.write(4, 1)
    halfword(worker, 4, 1)
    worker.code.extend((0xe1d011b0, 0xe5821004))  # LDRH EDSR, store in shared RAM
    select(worker, 0x0a001000)
    worker.write(4, 0)  # cannot change the already rendered page
    worker.signal(2)
    arm.wait(2)
    arm.code.extend((0xe3a03405, 0xe5831008))  # publish via 0x05000008
    select(arm, 0x0a080000)
    arm.code.extend((0xe1d011b0, 0xe5821008))
    return arm.image(), worker.image()


class Vdp1Tests(unittest.TestCase):
    def boot(self, fault=None):
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            images = []
            arm, worker = scene(fault)
            for cpu, target, program in ((ARM, DRAM, arm), (WORKER, RAM, worker)):
                filename = cpu + ".bin"
                (root / filename).write_bytes(program)
                images.append(dict(cpu_id=cpu, entry_pc=0, target_id=target, path=filename))
            texels = bytearray(WIDTH * HEIGHT * 2)
            for index in (0, 1, 2, 5):
                struct.pack_into("<H", texels, index * 2, 0x83e0)
            struct.pack_into("<H", texels, len(texels) - 2, 0xffff)
            (root / "texture.bin").write_bytes(texels)
            images.append(dict(target_id=VRAM, data_only=True, path="texture.bin", offset=4096))
            cfg = root / "images.json"
            (root / "labels.json").write_text(json.dumps({"$panel": {"details": True}}), encoding="ascii")
            cfg.write_text(json.dumps(dict(board_lock_sha256=json.loads(BOARD.read_bytes())["lock_sha256"],
                                           images=images)), encoding="ascii")
            rc, out, err = run_bh("--machine", "custom", "--board", BOARD, "--images", cfg,
                                  "--dashboard-labels", root / "labels.json",
                                  "--ticks", 10000, "--timeout-ms", 5000, "--inspect-bank", DRAM + ":0x3000:12",
                                  "--evidence", root / "capture", "--activity-json", root / "activity.json")
            self.assertEqual(rc, int(fault is not None),
                             json.loads(out).get("fault") if out.startswith("{") else (out + err)[:1000])
            result = json.loads(out)
            if fault:
                self.assertEqual(result["status"], "bus_fault")
                self.assertEqual(result["fault"]["device"], VDP)
                expected = "illegal_access_width" if fault == "wide" else "invalid_register_access"
                self.assertEqual(result["fault"]["code"], expected)
                return
            self.assertEqual(result["inspections"][0]["bytes"], struct.pack("<3I", 2, 2, 1).hex())
            self.assertEqual(result["video"]["published_frames"], 1)
            report = result["devices"][VDP]
            for key, expected in dict(register_writes=1, starts=1, commands=2, sprites=1, frames=1, swaps=1,
                                      pixels_written=5, visible_pixels=5, texture_reads=WIDTH * HEIGHT,
                                      command_reads=32, shading_reads=4, edsr=1, x=64, y=224).items():
                self.assertEqual(report[key], expected, key)
            activity = json.loads((root / "activity.json").read_bytes())
            self.assertEqual(activity["banks"][VRAM]["reads"], WIDTH * HEIGHT + 36)
            self.assertEqual(activity["gpus"][VDP], report)
            frame = bytearray(640 * 480 * 3)
            for row in (Y, Y + 1):
                start = 3 * (row * 640 + X)
                frame[start:start + 6] = bytes((255, 255, 0)) * 2
            start = 3 * (Y * 640 + X + 2)
            frame[start:start + 12] = bytes((0, 255, 0, 255, 0, 0, 0, 0, 255, 0, 255, 0))
            start = 3 * ((Y + HEIGHT - 1) * 640 + X + WIDTH - 1)
            frame[start:start + 3] = bytes((123, 255, 255))
            capture = (root / "capture/frame.ppm").read_bytes()
            self.assertTrue(capture == b"P6\n640 480\n255\n" + frame, "v15 layer composition differs")

    def test_composite(self):
        self.boot()

    def test_invalid_access(self):
        self.boot("wide")
        self.boot("loop")
