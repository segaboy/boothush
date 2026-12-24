"""Read the v21 board's stick and triggers from a real ARM60 guest, headlessly."""
import ctypes
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "sdk")]
from boothush import BoardError, BootHush
from desktop import player

ARM, DRAM, CONTROLS = "3do.cpu_arm60", "3do.dram_2m", "board.play_controls"
OLD, NEW = (ROOT / f"boards/idea0002-full-v{version}.lock.json" for version in (20, 21))
PORT, RESULTS = 0x0500000C, 0x1000
# The guest appends each new value of the word at PORT to a list at RESULTS.
PROGRAM = struct.pack("<10I",
                      0xE59F0018,  # LDR r0,=PORT
                      0xE59F2018,  # LDR r2,=RESULTS
                      0xE3A03000,  # MOV r3,#0
                      0xE5901000,  # LDR r1,[r0]
                      0xE1510003,  # CMP r1,r3
                      0x14821004,  # STRNE r1,[r2],#4
                      0xE1A03001,  # MOV r3,r1
                      0xEAFFFFFA,  # B to the read
                      PORT, RESULTS)
# Full left with the right trigger, a gentle turn to the upper right, rest,
# and a little of both triggers.
WORDS = (0xFF000081, 0x0000010A, 0, 0x03010000)


class PlayAxes(unittest.TestCase):
    def setUp(self):
        self.api = BootHush(os.environ["BOOTHUSH_EXE"])
        temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)
        (self.work / "arm60.bin").write_bytes(PROGRAM)
        self.images = {}
        for machine in (OLD, NEW):
            self.images[machine] = self.work / f"{machine.stem}.images.json"
            self.api.write_images(self.images[machine], machine, [
                dict(cpu_id=ARM, target_id=DRAM, path=self.work / "arm60.bin", entry_pc=0)])

    def replay(self, machine, pin, words, **options):
        """One word for each millisecond."""
        path = self.work / "input.json"
        path.write_text(json.dumps(dict(events=[
            dict(time_ns=1_000_000 * n, device_id=CONTROLS, pin=pin, value=word)
            for n, word in enumerate(words, 1)])), encoding="utf-8")
        return self.api.run(machine, self.images[machine], ticks=1_000_000, until_us=6000, replay=path, **options)

    def test_board(self):
        old, new = (json.loads(path.read_bytes()) for path in (OLD, NEW))
        self.assertEqual(new["guest_abi"]["arm60_play_axes"], PORT)
        self.assertNotIn("arm60_play_axes", old["guest_abi"])
        before, after = ([w for w in lock["address_maps"] if w["target_id"] == CONTROLS] for lock in (old, new))
        self.assertEqual(after, before + [dict(
            master_id=ARM, target_id=CONTROLS, base=PORT, target_offset=12, size=4, allowed_widths=[4],
            wait_states=0, read=True, write=False, exec=False)])

    def test_miswired_port_is_rejected(self):
        for name, value in (("base", PORT + 4), ("size", 8), ("allowed_widths", [2, 4]),
                            ("version", 20), ("arm60_play_axes", 0)):
            with self.subTest(change=name):
                lock = json.loads(NEW.read_bytes())
                lock.pop("lock_sha256")
                part = lock["guest_abi"] if name in lock["guest_abi"] else lock["address_maps"][-1]
                self.assertNotEqual(part[name], value)
                part[name] = value
                canonical = json.dumps(lock, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
                lock["lock_sha256"] = hashlib.sha256(canonical.encode()).hexdigest()
                path = self.work / f"{name}.lock.json"
                path.write_text(json.dumps(lock), encoding="utf-8")
                with self.assertRaises(BoardError) as error:
                    self.api.validate(path)
                self.assertEqual(error.exception.report["error_code"], "invalid_play_axes")

    def test_replay_reaches_the_guest(self):
        report = self.replay(NEW, "axes", WORDS, inspect=[(DRAM, RESULTS, 20)])
        self.assertEqual(struct.unpack("<5I", bytes.fromhex(report["inspections"][0]["bytes"])), (*WORDS, 0))
        accounting = report["input_accounting"]
        self.assertEqual((accounting["scheduled"], accounting["delivered"]), (4, 4))
        self.assertGreater(accounting["controls_reads"], 1000)

    def test_wrong_replays_are_refused(self):
        for machine, pin, word in ((OLD, "axes", 1), (NEW, "axes", 1 << 32), (NEW, "buttons", 1024)):
            with self.subTest(machine=machine.stem, pin=pin), self.assertRaises(BoardError) as error:
                self.replay(machine, pin, [word])
            self.assertEqual("axes word" in str(error.exception), machine == NEW)

    def test_c_interface(self):
        try:
            lib = player._library(self.api.executable)
        except FileNotFoundError:
            self.skipTest("board library not built")
        lib.bh_board_set_axes.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
        lib.bh_board_read_bank.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint64, ctypes.c_void_p,
                                           ctypes.c_size_t]
        boards = {}
        for machine in (OLD, NEW):
            boards[machine] = ctypes.c_void_p()
            self.assertEqual(lib.bh_board_open(str(machine).encode(), str(self.images[machine]).encode(),
                                               ctypes.byref(boards[machine]), None, 0), 0)
            self.addCleanup(lib.bh_board_close, boards[machine])
        self.assertEqual(lib.bh_board_set_axes(None, 0), 1)
        self.assertEqual(lib.bh_board_set_axes(boards[OLD], 0), 4)
        for n, word in enumerate(WORDS, 1):
            self.assertEqual(lib.bh_board_set_axes(boards[NEW], word), 0)
            self.assertEqual(lib.bh_board_run_until(boards[NEW], 1000 * n, 1_000_000, 5000), 0)
        seen = (ctypes.c_uint8 * 20)()
        self.assertEqual(lib.bh_board_read_bank(boards[NEW], DRAM.encode(), RESULTS, seen, len(seen)), 0)
        self.assertEqual(struct.unpack("<5I", seen), (*WORDS, 0))


if __name__ == "__main__":
    unittest.main()
