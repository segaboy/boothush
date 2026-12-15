"""Regenerate the play board and check its routes against the published v7 contract."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

BOARDS = ROOT / "boards"
V8 = "idea0002-full-v8"
DIGEST = "e9c56bafb8274e3813445859cd2b8088bee9d8e4788184ceb7477b1bd6aa0a23"
ARM = "3do.cpu_arm60"
M68K = "genesis.cpu_m68000"
CONTROLS = "board.play_controls"


def read_json(name):
    return json.loads((BOARDS / name).read_text(encoding="utf-8"))


class V8ContractTests(unittest.TestCase):
    def generate(self, *args, expected=0):
        cmd = [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v8.py",
               "--boothush", os.environ["BOOTHUSH_EXE"], *args]
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=40,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        return result

    def test_regeneration_and_existing_output(self):
        self.generate("--check")
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            dest = Path(tmp)
            self.generate("--out-dir", dest)
            files = {f"{V8}.{ext}" for ext in
                     ("selection.json", "lock.json", "generated.h", "generated.json", "ledger.json")}
            files.add("catalog-v6.json")
            self.assertEqual({p.name for p in dest.iterdir()}, files)
            for name in files:
                self.assertEqual((dest / name).read_text(encoding="utf-8"),
                                 (BOARDS / name).read_text(encoding="utf-8"), name)
            guard = dest / f"{V8}.lock.json"
            guard.write_bytes(b"operator-owned")
            missing = dest / f"{V8}.generated.h"
            missing.unlink()
            failure = self.generate("--out-dir", dest, expected=1)
            self.assertIn("Existing locks are immutable", failure.stderr)
            self.assertEqual(guard.read_bytes(), b"operator-owned")
            self.assertFalse(missing.exists())

    def test_v8_preserves_donor_storage_and_sound_workers(self):
        prior = read_json("idea0002-full-v7.lock.json")
        board = read_json(f"{V8}.lock.json")
        rc, out, err = run_bh("--board-validate", BOARDS / f"{V8}.lock.json")
        self.assertEqual(rc, 0, out + err)
        self.assertEqual(json.loads(out)["lock_sha256"], DIGEST)
        self.assertEqual(board["catalog_sha256"], prior["catalog_sha256"])
        self.assertEqual(board["guest_abi"]["version"], 8)
        for key, value in prior["guest_abi"].items():
            if key != "version":
                self.assertEqual(board["guest_abi"][key], value, key)
        installed = {i["instance_id"]: i for i in board["instances"]}
        self.assertEqual(len(board["instances"]), 254)
        self.assertEqual(len(installed), 254)
        for old in prior["instances"]:
            new = installed[old["instance_id"]]
            if old["instance_id"] == ARM:
                self.assertEqual((old["endianness"], new["endianness"]), ("big", "little"))
                self.assertEqual(new, dict(old, endianness="little", fidelity_notes=new["fidelity_notes"]))
            else:
                self.assertEqual(new, old)
        self.assertTrue(installed[CONTROLS]["is_subfunction"])
        self.assertEqual(installed[CONTROLS]["backend_kind"], "helper_bridge")
        generated = read_json(f"{V8}.generated.json")
        self.assertEqual(generated["toolchains"][ARM]["endianness"], "little")
        self.assertEqual(generated["guest_abi"], board["guest_abi"])
        ledger = read_json(f"{V8}.ledger.json")
        self.assertEqual({r["instance_id"] for r in ledger["rows"]}, set(installed))
        self.assertEqual(sum(r["evidence_status"] == "registered" for r in ledger["rows"]), 221)
        self.assertTrue(all(r["evidence_status"] in {"registered", "unimplemented"} for r in ledger["rows"]))

    def test_play_apertures_and_permissions(self):
        prior = read_json("idea0002-full-v7.lock.json")
        board = read_json(f"{V8}.lock.json")
        for key in ("routes", "address_maps"):
            self.assertEqual(board[key][:len(prior[key])], prior[key])
            self.assertEqual(len(board[key]), len(prior[key]) + 5)
        expected = (
            (ARM, "dreamcast.vram_8m", "arm60_vram_base", 0x04000000, 8388608, 0, [1, 2, 4], True, True),
            (ARM, CONTROLS, "arm60_play_controls", 0x05000000, 8, 0, [4], True, False),
            (ARM, CONTROLS, "arm60_frame_publish", 0x05000008, 4, 8, [4], False, True),
            (ARM, "genesis.work_ram_64k", "arm60_genesis_ram_base", 0x06000000, 65536, 0, [1, 2, 4], True, True),
            (M68K, CONTROLS, "m68k_play_controls", 0x4000C0, 4, 0, [2], True, False),
        )
        self.assertEqual(board["guest_abi"]["arm60_timer_us"], 0x05000004)
        for spec, window, route in zip(expected, board["address_maps"][-5:], board["routes"][-5:]):
            master, target, key, base, size, offset, widths, read, write = spec
            self.assertEqual(board["guest_abi"][key], base)
            self.assertEqual((window["master_id"], window["target_id"]), (master, target))
            self.assertEqual((window["base"], window["size"], window["target_offset"]), (base, size, offset))
            self.assertEqual((window["allowed_widths"], window["wait_states"]), (widths, 0))
            self.assertEqual((window["read"], window["write"], window["exec"]), (read, write, False))
            self.assertEqual((route["from_id"], route["to_id"], route["width_bits"]),
                             (master, target, max(widths) * 8))
