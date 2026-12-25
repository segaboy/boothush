"""Press the v22 board's four more buttons and drive a gamepad's motors from a real ARM60 guest, headlessly."""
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
OLD, NEW = (ROOT / f"boards/idea0002-full-v{version}.lock.json" for version in (21, 22))
BUTTONS, MOTORS, RESULTS = 0x05000000, 0x05000010, 0x1000
# The guest appends each new value of the button word to a list at RESULTS,
# and hands each new value of the stick's word on to the motors.
PROGRAM = struct.pack("<15I",
                      0xE59F002C,  # LDR r0,=BUTTONS
                      0xE59F202C,  # LDR r2,=RESULTS
                      0xE3A03000,  # MOV r3,#0
                      0xE3A05000,  # MOV r5,#0
                      0xE5901000,  # LDR r1,[r0]
                      0xE1510003,  # CMP r1,r3
                      0x14821004,  # STRNE r1,[r2],#4
                      0xE1A03001,  # MOV r3,r1
                      0xE590400C,  # LDR r4,[r0,#12]
                      0xE1540005,  # CMP r4,r5
                      0x15804010,  # STRNE r4,[r0,#16]
                      0xE1A05004,  # MOV r5,r4
                      0xEAFFFFF6,  # B to the first read
                      BUTTONS, RESULTS)
PRESSED = (1024, 2048 | 1, 4096, 8192, 0x3FFF, 0)


class PlayPad(unittest.TestCase):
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

    def replay(self, machine, pin, words, *, until_us=8000, **options):
        """One word for each millisecond."""
        path = self.work / "input.json"
        path.write_text(json.dumps(dict(events=[
            dict(time_ns=1_000_000 * n, device_id=CONTROLS, pin=pin, value=word)
            for n, word in enumerate(words, 1)])), encoding="utf-8")
        return self.api.run(machine, self.images[machine], ticks=100_000_000, until_us=until_us, timeout_ms=30000,
                            replay=path, **options)

    def test_board(self):
        old, new = (json.loads(path.read_bytes()) for path in (OLD, NEW))
        self.assertEqual((new["guest_abi"]["arm60_play_motors"], new["guest_abi"]["play_more_mask"]), (MOTORS, 0x3C00))
        self.assertFalse({"arm60_play_motors", "play_more_mask"} & set(old["guest_abi"]))
        before, after = ([w for w in lock["address_maps"] if w["target_id"] == CONTROLS] for lock in (old, new))
        self.assertEqual(after, before + [dict(
            master_id=ARM, target_id=CONTROLS, base=MOTORS, target_offset=16, size=4, allowed_widths=[4],
            wait_states=0, read=False, write=True, exec=False)])

    def test_miswired_port_is_rejected(self):
        for name, value in (("base", MOTORS + 4), ("size", 8), ("allowed_widths", [2, 4]), ("read", True),
                            ("write", False), ("arm60_play_motors", 0), ("play_more_mask", 0x3FF)):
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

    def test_buttons_reach_the_guest(self):
        report = self.replay(NEW, "buttons", PRESSED, inspect=[(DRAM, RESULTS, 28)])
        self.assertEqual(struct.unpack("<7I", bytes.fromhex(report["inspections"][0]["bytes"])), (*PRESSED, 0))
        for machine, word in ((OLD, 1024), (NEW, 16384)):
            with self.subTest(machine=machine.stem), self.assertRaises(BoardError):
                self.replay(machine, "buttons", [word])

    def test_motors_rest_on_their_own(self):
        """A quarter of a second after the guest's last word, which comes at two milliseconds."""
        for until_us, word in ((1500, 0x40FF), (2500, 0x0102), (251_900, 0x0102), (252_100, 0)):
            with self.subTest(until_us=until_us):
                accounting = self.replay(NEW, "axes", (0x40FF, 0x0102), until_us=until_us)["input_accounting"]
                self.assertEqual((accounting["motors"], accounting["motor_writes"]), (word, 1 + (until_us > 2000)))
        self.assertNotIn("motors", self.replay(OLD, "buttons", [1])["input_accounting"])

    def test_each_motor_takes_one_byte(self):
        with self.assertRaises(BoardError) as error:
            self.replay(NEW, "axes", [0x10000])
        self.assertIn("one byte", error.exception.report["fault"]["reason"])

    def test_c_interface(self):
        try:
            lib = player._library(self.api.executable)
        except FileNotFoundError:
            self.skipTest("board library not built")
        lib.bh_board_set_axes.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
        lib.bh_board_get_motors.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32)]
        boards, word = {}, ctypes.c_uint32(7)
        for machine in (OLD, NEW):
            handle = ctypes.c_void_p()
            self.assertEqual(lib.bh_board_open(str(machine).encode(), str(self.images[machine]).encode(),
                                               ctypes.byref(handle), None, 0), 0)
            self.addCleanup(lib.bh_board_close, handle)
            boards[machine] = player._Board(lib, handle)
        old, new = boards[OLD].handle, boards[NEW].handle
        self.assertEqual((boards[OLD].state.button_mask, boards[NEW].state.button_mask), (1023, 16383))
        self.assertEqual((lib.bh_board_set_buttons(old, 1024), lib.bh_board_set_buttons(new, 16384)), (5, 5))
        self.assertEqual(lib.bh_board_get_motors(None, ctypes.byref(word)), 1)
        self.assertEqual(lib.bh_board_get_motors(new, None), 1)
        self.assertEqual(lib.bh_board_get_motors(old, ctypes.byref(word)), 4)
        self.assertEqual(word.value, 7)
        self.assertEqual(lib.bh_board_get_motors(new, ctypes.byref(word)), 0)
        self.assertEqual(word.value, 0)
        self.assertEqual(lib.bh_board_set_axes(new, 0x40FF), 0)
        for until_us, expected in ((1000, 0x40FF), (249_900, 0x40FF), (250_100, 0)):
            self.assertEqual(lib.bh_board_run_until(new, until_us, 100_000_000, 30000), 0)
            self.assertEqual(lib.bh_board_get_motors(new, ctypes.byref(word)), 0)
            self.assertEqual(word.value, expected)


if __name__ == "__main__":
    unittest.main()
