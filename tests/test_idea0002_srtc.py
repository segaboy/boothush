"""Read and set a Sharp S-RTC from a bounded BootHush 68000 guest."""
import json
import os
from pathlib import Path
import tempfile
import unittest

from test_idea0002_board import ROOT, Asm68k, run_bh

DATA = 0x442010
COMMAND = DATA + 1
DEVICE = "snes.addon_srtc"
LOCK = ROOT / "boards" / "idea0002-full-v6.lock.json"


class SrtcTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.asm = Asm68k()
        self.asm.reset_vectors(0x10FFFC, "start")
        self.asm.label("start")
        self.copied = 0

    def send(self, *digits):
        for digit in digits:
            self.asm.move_b_imm_abs(digit, COMMAND)

    def receive(self, count):
        for _ in range(count):
            self.asm.move_b_abs_dn(DATA, 0)
            self.asm.move_b_dn_abs(0, 0x100000 + self.copied)
            self.copied += 1

    def exercise(self, *, ticks=2000, expected=0):
        self.asm.label("done")
        self.asm.bcc("bra", "done")
        (self.root / "srtc.bin").write_bytes(self.asm.link())
        manifest = self.root / "images.json"
        manifest.write_text(json.dumps({
            "schema_version": "boothush.guest_images.v1",
            "board_lock_sha256": json.loads(LOCK.read_text(encoding="utf-8"))["lock_sha256"],
            "images": [{"target_id": "genesis.boot_rom_128k", "path": "srtc.bin", "offset": 0}],
        }), encoding="utf-8")

        def run():
            rc, out, err = run_bh("--machine", "custom", "--board", LOCK, "--images", manifest,
                                  "--ticks", ticks, "--timeout-ms", 10000, "--inspect-bank",
                                  f"genesis.work_ram_64k:0:{max(1, self.copied)}")
            self.assertEqual(rc, expected, out + err)
            result = json.loads(out)
            self.assertEqual(result["trace"]["dropped"], 0)
            return result

        first = run()
        self.assertEqual(first, run())
        return first

    def test_leap_year_and_snapshot_across_midnight(self):
        # Monday, 28 February 2000 at 23:59:59. Latch a snapshot before
        # waiting over one modeled second and finish it after midnight.
        before = [9, 5, 9, 5, 3, 2, 8, 2, 2, 0, 0, 10]
        self.send(14, 4, 13, 14, 0, *before, 13)
        self.receive(1)
        self.asm.move_l_imm_dn(500000, 1)
        self.asm.label("delay")
        self.asm.subq_l(1, 1)
        self.asm.bcc("bne", "delay")
        self.receive(13)
        self.receive(14)
        result = self.exercise(ticks=1010000)
        self.assertEqual(result["status"], "tick_limit")
        self.assertEqual(bytes.fromhex(result["inspections"][0]["bytes"]),
                         bytes([15, *before, 1, 15, 0, 0, 0, 0, 0, 0, 9, 2, 2, 0, 0, 10, 2]))
        dev = result["devices"][DEVICE]
        self.assertEqual((dev["reads"], dev["writes"], dev["commits"], dev["clears"],
                          dev["invalid_writes"]), (28, 18, 1, 1, 0))

    def test_rejected_commands_keep_previous_clock_and_clear_resets_it(self):
        # Friday, 31 December 1999. Month 12 uses a single hexadecimal digit.
        before = [6, 5, 4, 3, 2, 1, 1, 3, 12, 9, 9, 9]
        self.send(14, 0, *before, 13)
        self.receive(14)
        self.send(14, 0, 0, 0, 0, 0, 0, 0, 9, 2, 2, 0, 0, 9)  # 1900 was not a leap year
        self.send(14, 0, 10, *before[1:])  # invalid BCD seconds
        self.send(14, 7)  # unsupported command
        self.receive(1)  # idle
        self.send(14, 0, 1, 2, 13)  # abort a partially staged date
        self.receive(14)
        self.send(14, 4, 13)
        self.receive(14)
        result = self.exercise()
        self.assertEqual(bytes.fromhex(result["inspections"][0]["bytes"]),
                         bytes([15, *before, 5, 0, 15, *before, 5,
                                15, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 10, 6]))
        dev = result["devices"][DEVICE]
        self.assertEqual((dev["reads"], dev["commits"], dev["clears"], dev["invalid_writes"]),
                         (43, 1, 1, 4))

    def test_word_access_faults_before_clock_mutation(self):
        self.asm.move_w_imm_abs(0x0E04, DATA)
        result = self.exercise(expected=1)
        self.assertEqual(result["fault"]["code"], "illegal_access_width")
        self.assertEqual(result["fault"]["device"], DEVICE)
        self.assertEqual(result["devices"][DEVICE]["writes"], 0)

    def test_read_from_write_port_preserves_snapshot(self):
        self.send(13)
        self.receive(1)
        self.asm.move_b_abs_dn(COMMAND, 0)
        result = self.exercise(expected=1)
        self.assertEqual(result["fault"]["code"], "unmapped_device_register")
        self.assertEqual(result["fault"]["address"], COMMAND)
        self.assertEqual(result["devices"][DEVICE]["reads"], 1)
        self.assertEqual(result["inspections"][0]["bytes"], "0f")

    def test_write_to_read_port_faults_before_mutation(self):
        self.asm.move_b_imm_abs(14, DATA)
        result = self.exercise(expected=1)
        self.assertEqual(result["fault"]["code"], "unmapped_device_register")
        self.assertEqual(result["fault"]["address"], DATA)
        self.assertEqual(result["devices"][DEVICE]["writes"], 0)


if __name__ == "__main__":
    unittest.main()
