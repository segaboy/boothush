"""Verify the Saturn VDP1 and work RAM wiring and the unchanged v14 substrate."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh
from test_32x_vdp import halfword, select
from tideworks_gpu import ARM, WORKER, DRAM, RAM, Guest

BOARDS = ROOT / "boards"
ID = "idea0002-full-v15"
DIGEST = "9c832de6bd705f9b07819cbb9d1bcb6582bc0522360e10eb9dbf7039d6f3de3b"
VDP = "saturn.vdp1"
VRAM, LOW = "saturn.vdp1_vram_512k", "saturn.work_ram_low_1m"


def read(name):
    return json.loads((BOARDS / f"{ID}.{name}.json").read_bytes())


class V15ContractTests(unittest.TestCase):
    def test_regenerate_and_preserve_v14(self):
        proc = subprocess.run(
            [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v15.py",
             "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
            capture_output=True, text=True, timeout=40,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        previous = json.loads((BOARDS / "idea0002-full-v14.lock.json").read_bytes())
        lock = read("lock")
        self.assertEqual(lock["lock_sha256"], DIGEST)
        for field, count in (("address_maps", 6), ("routes", 8)):
            self.assertEqual(lock[field][:-count], previous[field])
        self.assertEqual(lock["display_modes"], previous["display_modes"])
        abi = {**previous["guest_abi"], "version": 15, "saturn_vdp1_base": 0x0A080000,
               "saturn_vdp1_vram_base": 0x0A000000, "saturn_low_base": 0x0B000000}
        self.assertEqual(lock["guest_abi"], abi)
        before = {i["instance_id"]: i for i in previous["instances"]}
        after = {i["instance_id"]: i for i in lock["instances"]}
        self.assertEqual(before.keys(), after.keys())
        self.assertEqual({name for name in after if before[name] != after[name]}, {VDP})
        self.assertEqual(after[VDP]["backend_kind"], "saturn_vdp1")
        layer = lock["output_contracts"]["play_display"].pop("saturn_vdp1_overlay")
        self.assertEqual(lock["output_contracts"], previous["output_contracts"])
        self.assertEqual(layer["command_memory_id"], VRAM)
        self.assertEqual((layer["width"], layer["height"], layer["scale"], layer["internal_buffers"]), (512, 256, 1, 2))

    def test_display_registration_and_arm_windows(self):
        code, out, err = run_bh("--board-validate", BOARDS / f"{ID}.lock.json")
        self.assertEqual(code, 0, out + err)
        summary = json.loads(out)["summary"]
        counts = summary["counts"]
        self.assertEqual((counts["total_instances"], counts["implemented_instances"]), (254, 228))
        self.assertEqual((counts["implemented_processors"], counts["implemented_display_functions"]), (40, 7))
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
                             [(VRAM, 0x0A000000, 0x80000, [2, 4]), (VDP, 0x0A080000, 64, [2]),
                              (LOW, 0x0B000000, 0x100000, [1, 2, 4])])

    def test_low_ram_preload_and_cross_arm_reads(self):
        arm, worker = Guest(), Guest(worker=True)
        # Load the last word of the bank and send it to ST018 at the first word.
        select(arm, 0x0B0FFFFC)
        arm.code.append(0xe5901000)                     # LDR r1, [r0]
        select(arm, 0x0B000000)
        arm.code.append(0xe5801000)                     # STR r1, [r0]
        arm.signal(1)
        worker.wait(1)
        select(worker, 0x0B000000)
        worker.code.extend((0xe1d010b2, 0xe5821004))    # LDRH at +2, record at DRAM+0x3004
        worker.code.extend((0xe5d01001, 0xe5c01003))    # LDRB at +1, STRB at +3
        halfword(worker, 0, 0xBBAA)
        worker.signal(2)
        arm.wait(2)
        arm.code.extend((0xe5901000, 0xe5821008))       # record returned word at DRAM+0x3008
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            images = []
            for cpu, target, guest in ((ARM, DRAM, arm), (WORKER, RAM, worker)):
                path = root / (cpu + ".bin")
                path.write_bytes(guest.image())
                images.append(dict(cpu_id=cpu, entry_pc=0, target_id=target, path=path.name))
            (root / "low.bin").write_bytes(bytes.fromhex("11223344"))
            images.append(dict(target_id=LOW, path="low.bin", data_only=True, offset=0xFFFFC))
            cfg = root / "images.json"
            cfg.write_text(json.dumps(dict(board_lock_sha256=DIGEST, images=images)), encoding="utf-8")
            rc, out, err = run_bh("--machine", "custom", "--board", BOARDS / f"{ID}.lock.json",
                                  "--images", cfg, "--ticks", 1000, "--timeout-ms", 5000,
                                  "--inspect-bank", DRAM + ":0x3000:12")
            self.assertEqual(rc, 0, (out + err)[:1000])
            result = json.loads(out)
            self.assertEqual(result["inspections"][0]["bytes"], "0200000033440000aabb3322")
            self.assertEqual(result["memory_banks"][LOW]["reads"], 4)
            self.assertEqual(result["memory_banks"][LOW]["writes"], 3)

    def reject(self, mutate, expected):
        selection = read("selection")
        selection["catalog_path"] = str(BOARDS / "catalog-v15.json")
        mutate(selection)
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            source, target = Path(tmp) / "bad.selection.json", Path(tmp) / "bad.lock.json"
            source.write_text(json.dumps(selection), encoding="utf-8")
            rc, out, err = run_bh("--board-resolve", source, "--output", target)
            self.assertEqual(rc, 2, (out + err)[:500])
            self.assertEqual(json.loads(out)["error_code"], expected)
            self.assertFalse(target.exists())

    def test_invalid_vdp_links(self):
        for i in range(-8, 0):
            with self.subTest(route=i):
                self.reject(lambda s: s["routes"].pop(i), "invalid_route")
        for i in range(-6, 0):
            with self.subTest(window=i):
                self.reject(lambda s: s["address_maps"][i].update(allowed_widths=[4]), "invalid_address_map")
        self.reject(lambda s: s["routes"][-1].update(to_id="board.play_controls"), "invalid_route")
        self.reject(lambda s: s["routes"][-2].update(to_id=LOW), "invalid_route")
        self.reject(lambda s: s["routes"][-3].update(width_bits=16), "invalid_route")
        self.reject(lambda s: s["address_maps"][-1].update(write=False), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-2].update(size=0x20), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-3].update({"exec": True}), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-4].update(base=0x0B100000), "invalid_address_map")

    def test_invalid_vdp_profile(self):
        for bank in (VRAM, LOW):
            self.reject(lambda s: s["memory_overrides"].append(
                dict(instance_id=bank, mode="cap", usable_bytes=131071)), "invalid_saturn_memory")
        self.reject(lambda s: s.update(catalog_path=str(BOARDS / "catalog-v14.json")), "invalid_saturn_vdp1")
        for field in ("saturn_low_base", "saturn_vdp1_base", "saturn_vdp1_vram_base", "version"):
            self.reject(lambda s: s["guest_abi"].update({field: 14}), "invalid_saturn_vdp1")
        self.reject(lambda s: s["output_contracts"]["play_display"].pop("saturn_vdp1_overlay"), "invalid_display_mode")
        for change in (dict(scale=2), dict(format="RGB565"), dict(command_memory_id=LOW), dict(internal_buffers=1)):
            self.reject(lambda s: s["output_contracts"]["play_display"]["saturn_vdp1_overlay"].update(change),
                        "invalid_display_mode")

    def test_v14_routes_still_checked(self):
        self.reject(lambda s: s["routes"].pop(-9), "invalid_route")
        self.reject(lambda s: s["guest_abi"].update(sega32x_fb1_base=0x09000000), "invalid_sega32x_vdp")
