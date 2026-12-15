"""Exercise the OBC1 cartridge through BootHush's 68000 byte bridge."""
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

sys.path.insert(0, str(ROOT / "ports" / "quake-idea0002"))
from guest_asm import Asm68k

OBC = 0x440000
DATA = OBC + 0x1FF0
PACKED = DATA + 4
BASE = DATA + 5
INDEX = DATA + 6
LOCK = ROOT / "boards" / "idea0002-full-v6.lock.json"
SRAM = "snes.obc1_ram_8k"
DEVICE = "snes.addon_obc1"
WORK = "genesis.work_ram_64k"


def copy_byte(asm, source, destination):
    asm.move_b_abs_dn(source, 0)
    asm.move_b_dn_abs(0, destination)


class Obc1Tests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.asm = Asm68k()
        self.asm.reset_vectors(0x10FFFC, "start")
        self.asm.label("start")

    def build(self):
        self.asm.label("done")
        self.asm.bcc("bra", "done")
        (self.root / "obc1.bin").write_bytes(self.asm.link())
        lock = json.loads(LOCK.read_text(encoding="utf-8"))
        self.manifest = self.root / "images.json"
        self.manifest.write_text(json.dumps({
            "schema_version": "boothush.guest_images.v1",
            "board_lock_sha256": lock["lock_sha256"],
            "images": [{"target_id": "genesis.boot_rom_128k", "path": "obc1.bin", "offset": 0}],
        }), encoding="utf-8")

    def run_board(self, name, *extra, expected=0):
        rc, out, err = run_bh("--machine", "custom", "--board", LOCK, "--images", self.manifest,
                              "--ticks", 15000, "--timeout-ms", 5000, "--evidence", self.root / name,
                              "--inspect-bank", f"{SRAM}:0x1800:544", "--inspect-bank", f"{SRAM}:0x1c00:544",
                              "--inspect-bank", f"{WORK}:0:1088", *extra)
        self.assertEqual(rc, expected, out + err)
        result = json.loads(out)
        self.assertEqual(result["trace"]["dropped"], 0)
        return result

    def test_both_workspaces_all_objects_replay_and_overlay(self):
        # Each group of four objects packs indices 0..3 into one byte.
        # Start from all ones to require clearing selected bits as well as setting them.
        a = self.asm
        for page, offset in enumerate((0x1800, 0x1C00)):
            a.move_b_imm_abs(1 - page, BASE)
            for group in range(32):
                a.move_b_imm_abs(0xFF, OBC + offset + 512 + group)
            for i in range(128):
                a.move_b_imm_abs(i, INDEX)
                for field, value in enumerate((i, 255 - i, 0x30 + page, 0x80 | i)):
                    a.move_b_imm_abs(value, DATA + field)
                a.move_b_imm_abs(0xFC | ((i + page) & 3), PACKED)

        # Revisit both workspaces after all writes. An overlaid direct SRAM
        # byte controls just object 126's two-bit field in the first workspace.
        a.move_b_imm_abs(1, BASE)
        a.move_b_imm_abs(126, INDEX)
        copy_byte(a, OBC + 0x25, PACKED)
        for page in range(2):
            a.move_b_imm_abs(1 - page, BASE)
            dst = 0x100000 + page * 544
            for i in range(128):
                a.move_b_imm_abs(i, INDEX)
                for field in range(4):
                    copy_byte(a, DATA + field, dst + i * 4 + field)
                if i % 4 == 0:
                    copy_byte(a, PACKED, dst + 512 + i // 4)
        self.build()

        first = self.run_board("first", "--overlay", f"{SRAM}:0x25:02")
        self.assertEqual(first, self.run_board("repeat", "--overlay", f"{SRAM}:0x25:02"))
        changed = self.run_board("changed", "--overlay", f"{SRAM}:0x25:01")
        self.assertEqual(first["status"], "tick_limit")
        self.assertEqual(first["devices"][DEVICE]["indexed_writes"], 1024)
        self.assertEqual(first["devices"][DEVICE]["packed_writes"], 257)
        self.assertEqual(first["devices"][DEVICE]["writes"], 1863)
        self.assertEqual(first["devices"][DEVICE]["reads"], 1089)
        self.assertEqual(first["memory_banks"][SRAM]["writes"], 1863)
        self.assertEqual(first["memory_banks"][SRAM]["reads"], 1089)
        self.assertNotEqual(first["artifacts"]["trace_sha256"], changed["artifacts"]["trace_sha256"])
        for result, final_packed in ((first, 0xE4), (changed, 0xD4)):
            low, high, readback = (bytes.fromhex(x["bytes"]) for x in result["inspections"])
            self.assertEqual(readback, low + high)
            for page, data in enumerate((low, high)):
                self.assertEqual(data[0:512:4], bytes(range(128)))
                self.assertEqual(data[1:512:4], bytes(range(255, 127, -1)))
                self.assertEqual(data[2:512:4], bytes([0x30 + page]) * 128)
                self.assertEqual(data[3:512:4], bytes(range(128, 256)))
            self.assertEqual(low[512:], bytes([0xE4]) * 31 + bytes([final_packed]))
            self.assertEqual(high[512:], bytes([0x39]) * 32)

    def test_overlay_selects_workspace_and_direct_sram_edges(self):
        a = self.asm
        a.move_b_imm_abs(0x2A, OBC)
        a.move_b_imm_abs(0x71, OBC + 0x1FFF)
        copy_byte(a, OBC, DATA)
        copy_byte(a, OBC + 0x1FFF, DATA + 3)
        self.build()
        result = self.run_board("preload", "--overlay", f"{SRAM}:0x1ff5:017f")
        self.assertEqual(result["inspections"][0]["bytes"][508 * 2:512 * 2], "2a000071")
        self.assertEqual(result["inspections"][1]["bytes"], "00" * 544)
        self.assertEqual(result["memory_banks"][SRAM]["high_water_written_offset"], 0x2000)

    def test_word_access_faults_before_modifying_sram(self):
        self.asm.move_b_imm_abs(1, BASE)
        self.asm.move_b_imm_abs(0, INDEX)
        self.asm.move_b_imm_abs(0xA5, DATA)
        self.asm.move_w_imm_abs(0xBEEF, DATA)
        self.build()
        result = self.run_board("bad-width", expected=1)
        self.assertEqual(result["fault"]["code"], "illegal_access_width")
        self.assertEqual(result["fault"]["device"], DEVICE)
        self.assertEqual(result["fault"]["width"], 2)
        self.assertEqual(result["devices"][DEVICE]["indexed_writes"], 1)
        self.assertEqual(result["inspections"][0]["bytes"][:4], "a500")

    def test_resolver_rejects_unsafe_cartridge_windows_and_backing(self):
        source = LOCK.with_name("idea0002-full-v6.selection.json")
        for case, expected in (
            ("word", "invalid_address_map"),
            ("overflow", "invalid_address_map"),
            ("bank_size", "invalid_address_map"),
            ("bank_register", "invalid_address_map"),
            ("short", "invalid_cartridge_bank"),
            ("missing", "missing_dependency"),
        ):
            with self.subTest(case=case):
                selection = json.loads(source.read_text(encoding="utf-8"))
                selection["catalog_path"] = str(source.parent / selection["catalog_path"])
                window = next(w for w in selection["address_maps"] if w["target_id"] == DEVICE)
                if case == "word":
                    window["allowed_widths"] = [1, 2]
                elif case == "overflow":
                    window["target_offset"] = 1  # Last byte would exceed the aperture
                elif case in {"bank_size", "bank_register"}:
                    window[case] = 1
                elif case == "short":
                    selection["memory_overrides"].append(
                        {"instance_id": SRAM, "mode": "cap", "usable_bytes": 8191})
                else:
                    selection["exclude_instances"].append(SRAM)
                path = self.root / f"{case}.selection.json"
                lock = self.root / f"{case}.lock.json"
                path.write_text(json.dumps(selection), encoding="utf-8")
                rc, out, err = run_bh("--board-resolve", path, "--output", lock)
                self.assertEqual(rc, 2, out + err)
                self.assertEqual(json.loads(out)["error_code"], expected, out)
                self.assertFalse(lock.exists())
