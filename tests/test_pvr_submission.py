"""Drive the v16 TA through both ARM bridges and verify the published RGB frame."""
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh
from test_32x_vdp import halfword, select
from tideworks_gpu import ARM, WORKER, DRAM, RAM, Guest, pair


BOARD = ROOT / "boards/idea0002-full-v16.lock.json"
VRAM, PVR = "dreamcast.vram_8m", "dreamcast.pvr2_clx2"
X, Y, W, H = 232, 328, 46, 38
FIFO, MMIO = 0x10000000, 0x08000000
SOURCE, TARGET = 1 << 20, 3 << 20


def stream():
    # One packed-color opaque strip, then an end-of-list record.
    records = [struct.pack("<8I", 0x80840002, 0xc0000000, 0x20800000, 0, 0, 0, 0, 0)]
    for i, (dx, dy) in enumerate(((0, 0), (0, H), (W, 0), (W, H))):
        records.append(struct.pack("<I5fII", 0xf0000000 if i == 3 else 0xe0000000,
                                   X + dx, Y + dy, 1, 0, 0, 0xffff0000, 0))
    return [*records, bytes(32)]


def consecutive(guest, offset, words):
    for i, word in enumerate(words):
        guest.write(offset + 4*i, word)


def scene(mode):
    arm, worker = Guest(), Guest(worker=True)
    # PS1 draws eight green pixels. Four must remain visible to the left of the TA.
    arm.write(4, 0, 0x08000027, 0x05000000, 0x03000000)
    arm.write(0, 0xa0000000, pair(X - 4, Y), pair(8, 1), *([pair(0x3e0, 0x3e0)] * 4))
    select(arm, MMIO)
    arm.write(0x44, 5)
    arm.write(0x50, 0)
    arm.write(0x5c, 319 | (479 << 10) | (1 << 20))
    # Blue background pixels outside both PS1 and TA. Two yellow Saturn
    # sprite pixels inside the red TA rectangle, with transparent holes.
    select(arm, 0x04000000 + Y * 1280 + (X - 6) * 2)
    arm.write(0, pair(31, 31))
    select(arm, 0x0a000000)
    consecutive(arm, 0, (0, 0xa8, pair(0x200, 0x101), pair(X - 64, Y - 224)))
    halfword(arm, 32, 0x8000)
    select(arm, 0x0a001000)
    consecutive(arm, 4, (0x83ff, 0x83ff0000))
    select(arm, 0x0a080000)
    halfword(arm, 4, 1)

    records = stream()
    select(arm, MMIO)
    consecutive(arm, 0x48, (1, 160))
    arm.write(0x60, TARGET)
    arm.write(0x144, 0x80000000)
    if mode == "fifo":
        select(arm, FIFO)
        consecutive(arm, 0, struct.unpack("<8I", records[0]))
    else:
        select(arm, MMIO + 0x1000)
        arm.write(0, SOURCE)
    arm.signal(1)
    worker.wait(1)
    select(worker, FIFO)
    if mode == "read":
        worker.code.append(0xe5901000)                  # LDR from write-only port
    elif mode == "narrow":
        halfword(worker, 0, 0)
    elif mode == "fifo":
        for packet in records[1:]:
            consecutive(worker, 0, struct.unpack("<8I", packet))
    else:
        select(worker, MMIO + 0x1000)
        worker.write(4, 31 if mode == "unaligned" else len(records) * 32)
        select(worker, 0x0d000000 + SOURCE)
        worker.write(0, 0)  # A completed DMA transfer owns its list.
    select(worker, MMIO + 0x1000)
    worker.code.extend((0xe5901008, 0xe5821004))        # list status before render
    worker.signal(2)
    arm.wait(2)
    select(arm, MMIO)
    arm.write(0x14, 1)
    select(arm, MMIO + 0x1000)
    arm.code.extend((0xe5901008, 0xe5821008, 0xe590100c, 0xe582100c))
    arm.code.extend((0xe3a03405, 0xe5831008))           # publish
    return arm.image(), worker.image()


class PvrSubmissionTests(unittest.TestCase):
    def boot(self, mode, fault=None):
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            images = []
            arm, worker = scene(mode)
            for cpu, target, program in ((ARM, DRAM, arm), (WORKER, RAM, worker)):
                filename = cpu + ".bin"
                (root / filename).write_bytes(program)
                images.append(dict(cpu_id=cpu, entry_pc=0, target_id=target, path=filename))
            (root / "list.bin").write_bytes(b"".join(stream()))
            images.append(dict(target_id=VRAM, data_only=True, path="list.bin", offset=SOURCE))
            cfg = root / "images.json"
            cfg.write_text(json.dumps(dict(board_lock_sha256=json.loads(BOARD.read_bytes())["lock_sha256"],
                                           images=images)), encoding="ascii")
            rc, out, err = run_bh("--machine", "custom", "--board", BOARD, "--images", cfg,
                                  "--ticks", 10000, "--timeout-ms", 5000, "--inspect-bank", DRAM + ":0x3000:16",
                                  "--evidence", root / "capture")
            self.assertEqual(rc, int(fault is not None),
                             json.loads(out).get("fault") if out.startswith("{") else (out + err)[:500])
            result = json.loads(out)
            if fault:
                self.assertEqual(result["status"], "bus_fault")
                self.assertEqual(result["fault"]["device"], PVR)
                self.assertEqual(result["fault"]["code"], fault)
                return
            self.assertEqual(result["inspections"][0]["bytes"], struct.pack("<4I", 2, 2, 4, 1).hex())
            self.assertEqual(result["video"]["published_frames"], 1)
            report = result["devices"][PVR]
            for key, expected in dict(ta_lists=1, ta_renders=1, ta_headers=1, ta_vertices=4, ta_triangles=2,
                                      ta_visible_pixels=W*H, ta_writes=640*480, ta_target=TARGET,
                                      ta_fifo_words=48 if mode == "fifo" else 0,
                                      ta_dma_words=48 if mode == "dma" else 0).items():
                self.assertEqual(report[key], expected, key)
            pixels = bytearray(640 * 480 * 3)
            for row in range(Y, Y + H):
                i = 3 * (row * 640 + X)
                pixels[i:i + 3*W] = bytes((255, 0, 0)) * W
            i = 3 * (Y * 640 + X)
            pixels[i-18:i] = bytes((0, 0, 255)) * 2 + bytes((0, 255, 0)) * 4
            for col in (2, 5):
                pixels[i+3*col:i+3*col+3] = bytes((255, 255, 0))
            capture = (root / "capture/frame.ppm").read_bytes()
            self.assertTrue(capture == b"P6\n640 480\n255\n" + pixels, "PVR2/PS1/VDP1 overlay order or colors differ")

    def test_fifo_and_vram_dma(self):
        for mode in ("fifo", "dma"):
            with self.subTest(mode=mode):
                self.boot(mode)

    def test_fifo_and_dma_faults(self):
        self.boot("read", "read_permission_fault")
        self.boot("narrow", "illegal_access_width")
        self.boot("unaligned", "invalid_register_access")
