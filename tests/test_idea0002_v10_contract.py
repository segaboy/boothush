"""Check the v10 dual-ARM PS1 GPU contract without executing a guest."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

BOARDS = ROOT / "boards"
V9 = BOARDS / "idea0002-full-v9.lock.json"
V10 = BOARDS / "idea0002-full-v10.lock.json"
SELECTION = BOARDS / "idea0002-full-v10.selection.json"
DIGEST = "19e550bd61975f976b59750e822ac9e2ff08c5bf6cbe1c2a3c5fb5935698c129"
GPU = "ps1.gpu"
VRAM = "ps1.vram_1m"
LATCH = "board.play_controls"
ARM = "3do.cpu_arm60"
ST018 = "snes.addon_st018"


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


class V10ContractTests(unittest.TestCase):
    def test_regeneration_and_catalog(self):
        result = subprocess.run(
            [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v10.py",
             "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
            capture_output=True, text=True, timeout=40,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        rc, out, err = run_bh("--board-validate", V10)
        self.assertEqual(rc, 0, out + err)
        summary = json.loads(out)["summary"]
        self.assertEqual(summary["lock_sha256"], DIGEST)
        self.assertEqual(summary["counts"]["implemented_instances"], 222)
        self.assertIn(GPU, summary["supported_instance_ids"])
        self.assertFalse(summary["full_board_runnable"])

        catalog = read_json(BOARDS / "catalog-v10.json")
        old = read_json(BOARDS / "catalog-v6.json")
        self.assertEqual(catalog["catalog_version"], "10.0")
        old["catalog_version"] = "10.0"
        # Only this donor function changes. Keep the existing PS1 memory,
        # revision, package identity and dependencies.
        def gpu(cat):
            return next(i for d in cat["donors"] for i in d["instances"] if i["instance_id"] == GPU)

        self.assertEqual(gpu(old)["backend_kind"], "unimplemented")
        self.assertEqual(gpu(catalog)["requires"], [VRAM])
        gpu(old).update(backend_kind="ps1_gpu", timing_model="command_driven",
                        fidelity_notes=gpu(catalog)["fidelity_notes"])
        self.assertEqual(old, catalog)
        ledger = read_json(BOARDS / "idea0002-full-v10.ledger.json")
        status = {r["instance_id"]: r["evidence_status"] for r in ledger["rows"]}
        self.assertEqual(len(status), 254)
        self.assertEqual(status[GPU], "registered")
        self.assertEqual({k for k, v in status.items() if v == "registered"}, set(summary["supported_instance_ids"]))
        self.assertEqual({k for k, v in status.items() if v == "unimplemented"}, set(summary["unsupported_instance_ids"]))

    def test_v9_compatibility_and_scanout(self):
        prior, board = read_json(V9), read_json(V10)
        self.assertEqual(prior["lock_sha256"], "d5a80c6cb4eab69e650188905501c092498ba95d4cb2a6962e397b6f6539925f")
        abi = dict(prior["guest_abi"], version=10, ps1_gpu_base=0x07000000)
        self.assertEqual(board["guest_abi"], abi)
        self.assertEqual(abi["play_jump_mask"], 512)
        self.assertEqual(abi["arm60_frame_publish"], 0x05000008)
        generated = read_json(BOARDS / "idea0002-full-v10.generated.json")
        self.assertEqual(generated["board_lock_sha256"], DIGEST)
        for key in ("guest_abi", "address_maps", "output_contracts"):
            self.assertEqual(generated[key], board[key])
        old = {i["instance_id"]: i for i in prior["instances"]}
        new = {i["instance_id"]: i for i in board["instances"]}
        self.assertEqual(old.keys(), new.keys())
        self.assertEqual({k for k in new if new[k] != old[k]}, {GPU, LATCH})
        self.assertEqual(new[VRAM]["usable_bytes"], 1024 * 512 * 2)
        self.assertIn(GPU, new[LATCH]["requires"])
        self.assertEqual(board["address_maps"][:-2], prior["address_maps"])
        self.assertEqual(board["routes"][:-4], prior["routes"])
        for window, master in zip(board["address_maps"][-2:], (ST018, ARM)):
            self.assertEqual(window, {
                "master_id": master, "target_id": GPU, "base": 0x07000000, "size": 8,
                "target_offset": 0, "allowed_widths": [4], "wait_states": 0,
                "read": True, "write": True, "exec": False,
            })
        self.assertEqual(board["output_contracts"]["play_display"], dict(
            device_id=GPU, memory_id=VRAM, format="BGR555", width=320, height=240,
            origin="gp1_display_start", latch_id=LATCH, latch_offset=8))

    def reject(self, mutate, code):
        selection = read_json(SELECTION)
        selection["catalog_path"] = str(BOARDS / "catalog-v10.json")
        mutate(selection)
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            src = Path(tmp) / "bad.selection.json"
            dest = Path(tmp) / "bad.lock.json"
            src.write_text(json.dumps(selection), encoding="utf-8")
            rc, out, err = run_bh("--board-resolve", src, "--output", dest)
            self.assertEqual(rc, 2, (out + err)[:500])
            self.assertEqual(json.loads(out)["error_code"], code, out)
            self.assertFalse(dest.exists())

    def test_bad_ports_and_version(self):
        for delta in ({"allowed_widths": [2, 4]}, {"target_offset": 4}, {"size": 12},
                      {"base": 0x07000004}, {"wait_states": 1}, {"alias_mask": 3},
                      {"exec": True}, {"write": False}, {"read": False}, {"master_id": ST018}):
            with self.subTest(delta=delta):
                self.reject(lambda s: s["address_maps"][-1].update(delta), "invalid_address_map")
        self.reject(lambda s: s["address_maps"].pop(-2), "invalid_address_map")
        self.reject(lambda s: s["guest_abi"].update(version=9), "invalid_ps1_gpu")
        self.reject(lambda s: s["guest_abi"].update(ps1_gpu_base=0), "invalid_ps1_gpu")
        self.reject(lambda s: s.update(catalog_path=str(BOARDS / "catalog-v6.json")), "invalid_ps1_gpu")

    def test_bad_vram_and_scanout(self):
        self.reject(lambda s: s["memory_overrides"].append(
            dict(instance_id=VRAM, mode="cap", usable_bytes=(1 << 20) - 2)), "invalid_ps1_vram")
        for index in range(-4, 0):
            with self.subTest(missing_route=index):
                self.reject(lambda s: s["routes"].pop(index), "invalid_route")
        self.reject(lambda s: s["routes"][-2].update(width_bits=8), "invalid_route")
        self.reject(lambda s: s["display_modes"][-1].update(width=640), "invalid_display_mode")
        self.reject(lambda s: s["output_contracts"]["play_display"].update(latch_offset=4), "invalid_display_mode")
        self.reject(lambda s: s["output_contracts"]["play_display"].update(memory_id="dreamcast.vram_8m"),
                    "invalid_display_mode")
