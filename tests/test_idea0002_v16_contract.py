"""Verify the PowerVR2 TA paths and the unchanged v15 substrate."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh
from test_32x_vdp import select
from tideworks_gpu import ARM, WORKER, DRAM, RAM, Guest

BOARDS = ROOT / "boards"
ID = "idea0002-full-v16"
DIGEST = "e4c331b90c729fe0df6d220ce5d0ec81ac5168347cf38ec1e691a9796d531601"
PVR, VRAM = "dreamcast.pvr2_clx2", "dreamcast.vram_8m"


def read(name):
    return json.loads((BOARDS / f"{ID}.{name}.json").read_bytes())


class V16ContractTests(unittest.TestCase):
    def test_regenerate_and_preserve_v15(self):
        proc = subprocess.run(
            [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v16.py",
             "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
            capture_output=True, text=True, timeout=40,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        previous = json.loads((BOARDS / "idea0002-full-v15.lock.json").read_bytes())
        lock = read("lock")
        self.assertEqual(lock["lock_sha256"], DIGEST)
        for field, count in (("address_maps", 4), ("routes", 6)):
            self.assertEqual(lock[field][:-count], previous[field])
        self.assertEqual(lock["display_modes"], previous["display_modes"])
        abi = {**previous["guest_abi"], "version": 16, "pvr2_fifo_base": 0x10000000,
               "pvr2_vram_base": 0x0D000000}
        self.assertEqual(lock["guest_abi"], abi)
        before = {i["instance_id"]: i for i in previous["instances"]}
        after = {i["instance_id"]: i for i in lock["instances"]}
        self.assertEqual(before.keys(), after.keys())
        self.assertEqual({name for name in after if before[name] != after[name]}, {PVR})
        self.assertEqual(after[PVR]["backend_kind"], "pvr2_ta")
        layer = lock["output_contracts"]["play_display"].pop("pvr2_ta_overlay")
        self.assertEqual(lock["output_contracts"], previous["output_contracts"])
        self.assertEqual(layer["memory_id"], VRAM)
        self.assertEqual((layer["format"], layer["after"], layer["before"]), ("RGB565", "ps1.gpu", "saturn.vdp1"))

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
            windows = [w for w in lock["address_maps"] if w["master_id"] == master and w["target_id"] in (PVR, VRAM)]
            self.assertEqual([(w["target_id"], w["base"], w["size"], w["allowed_widths"], w["read"]) for w in windows],
                             [(VRAM, 0x04000000, 8 << 20, [1, 2, 4], True), (PVR, 0x08000000, 0x2000, [4], True),
                              (VRAM, 0x0D000000, 8 << 20, [4], True), (PVR, 0x10000000, 32, [4], False)])
            self.assertTrue(all(w["write"] and not w["exec"] and w["target_offset"] == 0 for w in windows))

    def test_dual_arm_vram_aliases_and_split_preloads(self):
        arm, worker = Guest(), Guest(worker=True)
        # Copy the final word of the direct window to the first shared word.
        select(arm, 0x0D7FFFFC)
        arm.code.append(0xe5901000)                     # LDR r1, [r0]
        select(arm, 0x04000000)
        arm.code.append(0xe5801000)                     # STR r1, [r0]
        arm.signal(1)
        worker.wait(1)
        select(worker, 0x0D000000)
        worker.code.extend((0xe5901000, 0xe5821004))    # observe shared write via direct window
        worker.write(4, 0x89ABCDEF)
        worker.signal(2)
        arm.wait(2)
        arm.code.extend((0xe5901004, 0xe5821008))       # observe direct write via shared window
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            images = []
            for cpu, target, guest in ((ARM, DRAM, arm), (WORKER, RAM, worker)):
                path = root / (cpu + ".bin")
                path.write_bytes(guest.image())
                images.append(dict(cpu_id=cpu, entry_pc=0, target_id=target, path=path.name))
            for offset, payload in ((0, "deadbeef"), (0x7FFFFC, "11223344")):
                path = root / f"vram-{offset:x}.bin"
                path.write_bytes(bytes.fromhex(payload))
                images.append(dict(target_id=VRAM, path=path.name, data_only=True, offset=offset))
            cfg = root / "images.json"
            cfg.write_text(json.dumps(dict(board_lock_sha256=DIGEST, images=images)), encoding="utf-8")
            rc, out, err = run_bh("--machine", "custom", "--board", BOARDS / f"{ID}.lock.json",
                                  "--images", cfg, "--ticks", 1000, "--timeout-ms", 5000,
                                  "--inspect-bank", DRAM + ":0x3000:12")
            self.assertEqual(rc, 0, (out + err)[:1000])
            result = json.loads(out)
            self.assertEqual(result["inspections"][0]["bytes"], "0200000011223344efcdab89")
            self.assertEqual([s["offset"] for s in result["guest_image_segments"] if s["target_id"] == VRAM],
                             [0, 0x7FFFFC])
            self.assertEqual(result["memory_banks"][VRAM]["reads"], 3)
            self.assertEqual(result["memory_banks"][VRAM]["writes"], 2)

    def reject(self, mutate, expected):
        selection = read("selection")
        selection["catalog_path"] = str(BOARDS / "catalog-v16.json")
        mutate(selection)
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            source, target = Path(tmp) / "bad.selection.json", Path(tmp) / "bad.lock.json"
            source.write_text(json.dumps(selection), encoding="utf-8")
            rc, out, err = run_bh("--board-resolve", source, "--output", target)
            self.assertEqual(rc, 2, (out + err)[:500])
            self.assertEqual(json.loads(out)["error_code"], expected)
            self.assertFalse(target.exists())

    def test_invalid_ta_wiring(self):
        for i in range(-6, 0):
            with self.subTest(route=i):
                self.reject(lambda s: s["routes"].pop(i), "invalid_route")
        for i in range(-4, 0):
            with self.subTest(window=i):
                self.reject(lambda s: s["address_maps"].pop(i), "invalid_address_map")
                self.reject(lambda s: s["address_maps"][i].update(allowed_widths=[2, 4]), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-1].update(read=True), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-2].update(read=False), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-3].update(size=16), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-4].update({"exec": True}), "invalid_address_map")
        self.reject(lambda s: s["routes"][-1].update(from_id="ps1.vram_1m"), "invalid_route")
        self.reject(lambda s: s["routes"][-2].update(width_bits=32), "invalid_route")

    def test_invalid_ta_profile(self):
        self.reject(lambda s: s.update(catalog_path=str(BOARDS / "catalog-v15.json")), "invalid_pvr2")
        for key in ("pvr2_fifo_base", "pvr2_vram_base", "version"):
            self.reject(lambda s: s["guest_abi"].update({key: 15}), "invalid_pvr2_ta")
        self.reject(lambda s: s["output_contracts"]["play_display"].pop("pvr2_ta_overlay"), "invalid_display_mode")
        for change in (dict(format="RGB555"), dict(memory_id="ps1.vram_1m"), dict(before="ps1.gpu"),
                       dict(mode="opaque"), dict(list_source="host")):
            self.reject(lambda s: s["output_contracts"]["play_display"]["pvr2_ta_overlay"].update(change),
                        "invalid_display_mode")

    def test_predecessor_paths_required(self):
        self.reject(lambda s: s["routes"].pop(-7), "invalid_route")
        self.reject(lambda s: s["guest_abi"].update(saturn_low_base=0), "invalid_saturn_vdp1")
        self.reject(lambda s: s["guest_abi"].update(pvr2_base=0), "invalid_pvr2")
        self.reject(lambda s: s["address_maps"].remove(next(
            w for w in s["address_maps"] if w["target_id"] == PVR and w["base"] == 0x08000000)),
            "invalid_address_map")
