"""Persistent RAM round trips through an original ARM60 byte counter."""

from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

LOCK = ROOT / "boards/idea0002-full-v13.lock.json"
RAM = "3do.dram_2m"
SLICE = f"{RAM}:0x1a0000:1024"


class BoardBatteryTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.save = self.root / "counter.sav"
        self.manifest = self.root / "images.json"
        self.program = self.root / "counter.bin"
        self.write_image()
        self.manifest.write_text(json.dumps(dict(
            schema_version="boothush.guest_images.v1",
            board_lock_sha256=json.loads(LOCK.read_bytes())["lock_sha256"],
            images=[dict(cpu_id="3do.cpu_arm60", target_id=RAM, offset=0, entry_pc=0, path=self.program.name)])),
            encoding="ascii")
        self.options = ("--battery", SLICE, "--battery-file", self.save)

    def write_image(self, fault=False):
        # LDR literal, LDRB, ADD, STRB, then spin or attempt an unmapped write.
        tail = (0xe3a004ff, 0xe5801000) if fault else (0xeafffffe, 0)
        self.program.write_bytes(struct.pack("<7I", 0xe59f0010, 0xe5d01000, 0xe2811001,
                                             0xe5c01000, *tail, 0x1a0000))

    def invoke(self, *args, code=0, until=True):
        status, out, err = run_bh("--machine", "custom", "--board", LOCK, "--images", self.manifest,
                                  "--ticks", 10000, "--timeout-ms", 5000,
                                  "--inspect-bank", f"{RAM}:0x1a0000:1",
                                  *(("--until-us", 100) if until else ()), *args)
        self.assertEqual(status, code, (out + err)[:500])
        return json.loads(out)

    def rejected(self, expected, *args):
        self.assertEqual(self.invoke(*args, code=2)["error_code"], expected)

    def test_round_trip_and_opt_in(self):
        for n in (1, 2):
            report = self.invoke(*self.options)
            self.assertEqual(report["status"], "guest_time_limit")
            self.assertEqual(report["inspections"][0]["bytes"], f"{n:02x}")
            payload = bytes([n]) + bytes(1023)
            header = f"BHBAT01\n{RAM}\n1703936\n1024\n{sha256(payload).hexdigest()}\n"
            self.assertEqual(self.save.read_bytes(), header.encode("ascii") + payload)
            self.assertFalse(self.save.with_suffix(".sav.tmp").exists())
        self.assertEqual(self.invoke()["inspections"][0]["bytes"], "01")

    def test_no_write_after_fault_or_tick_cap(self):
        self.invoke(*self.options)
        before = self.save.read_bytes()
        self.assertEqual(self.invoke(*self.options, until=False)["status"], "tick_limit")
        self.assertEqual(self.save.read_bytes(), before)
        self.write_image(fault=True)
        self.assertEqual(self.invoke(*self.options, code=1)["status"], "bus_fault")
        self.assertEqual(self.save.read_bytes(), before)

    def test_option_pair_and_ranges(self):
        for args in (self.options[:2], self.options[2:], self.options * 2, (*self.options, *self.options[2:])):
            self.rejected("invalid_arguments", *args)
        for spec in ("absent:0:4", f"{RAM}:42:0", f"{RAM}:0x1fffff:2", f"{RAM}:42:1048577",
                     f"{RAM}:-1:1", f"{RAM}:1:2x"):
            self.rejected("invalid_battery", "--battery", spec, "--battery-file", self.save)
        for spec in ("genesis.boot_rom_128k:0:4", f"{RAM}:27:1"):
            self.rejected("battery_load_error", "--battery", spec, "--battery-file", self.save)
        self.assertFalse(self.save.exists())

    def test_invalid_existing_files_unchanged(self):
        self.invoke(*self.options)
        saved = self.save.read_bytes()
        self.rejected("battery_load_error", "--battery", f"{RAM}:0x1a0001:1024", "--battery-file", self.save)
        for data in (saved[:-1], saved + b"x", b"X" + saved[1:], saved[:-1] + b"x", b"unrelated"):
            self.save.write_bytes(data)
            self.rejected("battery_load_error", *self.options)
            self.assertEqual(self.save.read_bytes(), data)

    def test_avoid_loaded_data_and_allow_touching_ranges(self):
        doc = json.loads(self.manifest.read_bytes())
        (self.root / "data.bin").write_bytes(b"abcd")
        data = dict(target_id="dreamcast.vram_8m", offset=0x1a0000 - 3, path="data.bin", data_only=True)
        options = ("--battery", "dreamcast.vram_8m:0x1a0000:1024", "--battery-file", self.save)
        doc["images"].append(data)
        self.manifest.write_text(json.dumps(doc), encoding="ascii")
        self.rejected("battery_load_error", *options)
        self.assertFalse(self.save.exists())
        data["offset"] -= 1
        self.manifest.write_text(json.dumps(doc), encoding="ascii")
        self.assertEqual(self.invoke(*options)["status"], "guest_time_limit")

    def test_missing_directory_or_nonregular_destination(self):
        for path in (self.root, self.root / "missing" / "new.sav"):
            self.rejected("battery_load_error", "--battery", SLICE, "--battery-file", path)
        if os.name == "nt":
            self.rejected("battery_load_error", "--battery", SLICE, "--battery-file", f"{self.save}:other")

    def test_exclusive_temporary(self):
        self.invoke(*self.options)
        before = self.save.read_bytes()
        temp = self.save.with_suffix(".sav.tmp")
        temp.write_bytes(b"reserved")
        self.rejected("battery_save_error", *self.options)
        self.assertEqual(temp.read_bytes(), b"reserved")
        self.assertEqual(self.save.read_bytes(), before)

    def test_hardlink_rejected(self):
        self.invoke(*self.options)
        before = self.save.read_bytes()
        target = self.root / "target"
        try:
            os.link(self.save, target)
        except OSError as error:
            self.skipTest(f"hard links unavailable on host: {error}")
        self.rejected("battery_load_error", *self.options)
        self.assertEqual(target.read_bytes(), before)

    def test_symlink_rejected(self):
        self.invoke(*self.options)
        target = self.save.rename(self.root / "target")
        before = target.read_bytes()
        try:
            self.save.symlink_to(target)
        except OSError as error:
            self.skipTest(f"symbolic links unavailable on host: {error}")
        self.rejected("battery_load_error", *self.options)
        self.assertEqual(target.read_bytes(), before)
        target.unlink()
        self.rejected("battery_load_error", *self.options)
        self.assertFalse(target.exists())


if __name__ == "__main__":
    unittest.main()
