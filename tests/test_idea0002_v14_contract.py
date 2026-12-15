"""Verify the dual-bank 32X video wiring and the unchanged v13 substrate."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

BOARDS = ROOT / "boards"
ID = "idea0002-full-v14"
DIGEST = "be0f7ca1f0cebaa348dd182d6eb95ff077a87efa6bbff42e7ffc734ebedf4dd3"
VDP = "sega32x.vdp_315_5781"
STORES = ["sega32x.fb_dram_0_128k", "sega32x.fb_dram_1_128k"]


def read(name):
    return json.loads((BOARDS / f"{ID}.{name}.json").read_bytes())


class V14ContractTests(unittest.TestCase):
    def test_regenerate_and_preserve_v13(self):
        proc = subprocess.run(
            [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v14.py",
             "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
            capture_output=True, text=True, timeout=40,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        previous = json.loads((BOARDS / "idea0002-full-v13.lock.json").read_bytes())
        lock = read("lock")
        self.assertEqual(lock["lock_sha256"], DIGEST)
        for field, count in (("address_maps", 6), ("routes", 9), ("display_modes", 2)):
            self.assertEqual(lock[field][:-count], previous[field])
        before = {i["instance_id"]: i for i in previous["instances"]}
        after = {i["instance_id"]: i for i in lock["instances"]}
        self.assertEqual(before.keys(), after.keys())
        self.assertEqual({name for name in after if before[name] != after[name]}, {VDP})
        self.assertEqual(after[VDP]["backend_kind"], "sega32x_vdp_direct")
        layer = lock["output_contracts"]["play_display"].pop("sega32x_overlay")
        self.assertEqual(lock["output_contracts"], previous["output_contracts"])
        self.assertEqual(layer["memory_ids"], STORES)
        self.assertEqual((layer["width"], layer["height"], layer["scale"]), (128, 28, 2))

    def test_display_registration_and_arm_windows(self):
        code, out, err = run_bh("--board-validate", BOARDS / f"{ID}.lock.json")
        self.assertEqual(code, 0, out + err)
        summary = json.loads(out)["summary"]
        counts = summary["counts"]
        self.assertEqual((counts["total_instances"], counts["implemented_instances"]), (254, 227))
        self.assertEqual((counts["implemented_processors"], counts["implemented_display_functions"]), (40, 6))
        self.assertFalse(summary["full_board_runnable"])
        self.assertEqual({i["instance_id"] for i in read("ledger")["rows"] if i["evidence_status"] == "registered"},
                         set(summary["supported_instance_ids"]))
        generated, lock = read("generated"), read("lock")
        self.assertEqual(generated["board_lock_sha256"], DIGEST)
        for field in ("guest_abi", "address_maps", "output_contracts"):
            self.assertEqual(generated[field], lock[field])
        for master in ("3do.cpu_arm60", "snes.addon_st018"):
            windows = [w for w in lock["address_maps"][-6:] if w["master_id"] == master]
            self.assertEqual([(w["target_id"], w["base"], w["size"], w["allowed_widths"]) for w in windows],
                             [(STORES[0], 0x09000000, 0x20000, [2, 4]), (STORES[1], 0x09020000, 0x20000, [2, 4]),
                              (VDP, 0x09040000, 32, [2])])

    def reject(self, mutate, expected):
        selection = read("selection")
        selection["catalog_path"] = str(BOARDS / "catalog-v14.json")
        mutate(selection)
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            source, target = Path(tmp) / "bad.selection.json", Path(tmp) / "bad.lock.json"
            source.write_text(json.dumps(selection), encoding="utf-8")
            rc, out, err = run_bh("--board-resolve", source, "--output", target)
            self.assertEqual(rc, 2, (out + err)[:500])
            self.assertEqual(json.loads(out)["error_code"], expected)
            self.assertFalse(target.exists())

    def test_invalid_vdp_links(self):
        for i in range(-9, 0):
            with self.subTest(route=i):
                self.reject(lambda s: s["routes"].pop(i), "invalid_route")
        for i in range(-6, 0):
            with self.subTest(window=i):
                self.reject(lambda s: s["address_maps"][i].update(allowed_widths=[1, 2, 4]), "invalid_address_map")
        self.reject(lambda s: s["routes"][-1].update(to_id="board.play_controls"), "invalid_route")
        self.reject(lambda s: s["routes"][-2].update(to_id=STORES[0]), "invalid_route")
        self.reject(lambda s: s["address_maps"][-2].update(target_id=STORES[0]), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-1].update(allowed_widths=[4]), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-3].update({"exec": True}), "invalid_address_map")

    def test_invalid_vdp_profile(self):
        for bank in STORES:
            self.reject(lambda s: s["memory_overrides"].append(
                dict(instance_id=bank, mode="cap", usable_bytes=131071)), "invalid_sega32x_vram")
        self.reject(lambda s: s.update(catalog_path=str(BOARDS / "catalog-v13.json")), "invalid_sega32x_vdp")
        self.reject(lambda s: s["extra_instances"][0].update(endianness="big"), "invalid_sega32x_vdp")
        self.reject(lambda s: s["guest_abi"].update(version=13), "invalid_sega32x_vdp")
        self.reject(lambda s: s["guest_abi"].update(sega32x_fb1_base=0x09000000), "invalid_sega32x_vdp")
        self.reject(lambda s: s["display_modes"][-1].update(overhead_bytes=0), "invalid_display_mode")
        self.reject(lambda s: s["output_contracts"]["play_display"].pop("sega32x_overlay"), "invalid_display_mode")
        for change in (dict(scale=3), dict(format="RGB565"), dict(memory_ids=STORES[::-1])):
            self.reject(lambda s: s["output_contracts"]["play_display"]["sega32x_overlay"].update(change),
                        "invalid_display_mode")
