"""Reproduce the incremental score-worker ABI and guard earlier board contracts."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

BOARDS = ROOT / "boards"
V7 = "idea0002-full-v7"
LOCK = "62768bfca2d17bb9a0e51f3a713b553d995a5b5369d8ad778796b0eeaf911ddf"


class V7ContractTests(unittest.TestCase):
    def generate(self, *args, expected=0):
        cmd = [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v7.py",
               "--boothush", os.environ["BOOTHUSH_EXE"], *args]
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=40,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        return result

    def test_reproduction_and_immutable_output(self):
        self.generate("--check")
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            dest = Path(tmp)
            self.generate("--out-dir", dest)
            paths = {f"{V7}.{ext}" for ext in
                     ("selection.json", "lock.json", "generated.h", "generated.json", "ledger.json")}
            paths.add("catalog-v6.json")
            self.assertEqual({p.name for p in dest.iterdir()}, paths)
            for name in paths:
                self.assertEqual((dest / name).read_text(encoding="utf-8"),
                                 (BOARDS / name).read_text(encoding="utf-8"), name)
            # A conflicting file must stop the entire publication. The generator
            # must neither repair that file nor partially recreate the package.
            guard = dest / f"{V7}.ledger.json"
            guard.write_bytes(b"operator-owned")
            missing = dest / f"{V7}.generated.h"
            missing.unlink()
            failure = self.generate("--out-dir", dest, expected=1)
            self.assertIn("Existing locks are immutable", failure.stderr)
            self.assertEqual(guard.read_bytes(), b"operator-owned")
            self.assertFalse(missing.exists())

    def test_two_independent_z80_routes_preserve_v6(self):
        old = json.loads((BOARDS / "idea0002-full-v6.lock.json").read_text(encoding="utf-8"))
        path = BOARDS / f"{V7}.lock.json"
        rc, out, err = run_bh("--board-validate", path)
        self.assertEqual(rc, 0, out + err)
        self.assertEqual(json.loads(out)["lock_sha256"], LOCK)
        current = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual(current["catalog_sha256"], old["catalog_sha256"])
        self.assertEqual(current["guest_abi"]["version"], 7)
        self.assertEqual(current["guest_abi"]["m68k_sound_ports"], old["guest_abi"]["m68k_sound_ports"])
        for key in ("routes", "address_maps"):
            self.assertEqual(current[key][:len(old[key])], old[key])
            self.assertEqual(len(current[key]), len(old[key]) + 8)
        installed = {i["instance_id"]: i for i in current["instances"]}
        for instance in old["instances"]:
            self.assertEqual(installed[instance["instance_id"]], instance)
        self.assertEqual(len(installed), 253)
        ledger = json.loads((BOARDS / f"{V7}.ledger.json").read_text(encoding="utf-8"))
        self.assertEqual({r["instance_id"] for r in ledger["rows"]}, set(installed))
        self.assertEqual(sum(r["evidence_status"] == "registered" for r in ledger["rows"]), 220)
        self.assertTrue(all(r["evidence_status"] in {"registered", "unimplemented"} for r in ledger["rows"]))
        new_windows = current["address_maps"][len(old["address_maps"]):]
        new_routes = current["routes"][len(old["routes"]):]
        master = "genesis.cpu_m68000"
        mailboxes = current["guest_abi"]["m68k_score_mailboxes"]
        self.assertEqual(mailboxes, {"neogeo.fm_ym2610": 0x4000B0, "ngpc.t6w28_psg": 0x4000B4})
        for donor, ram, size, audio, span in (
            ("neogeo", "neogeo.z80_ram_2k", 2048, "neogeo.fm_ym2610", 64),
            ("ngpc", "ngpc.z80_ram_4k", 4096, "ngpc.t6w28_psg", 1),
        ):
            cpu = donor + ".cpu_z80a"
            bridge = f"board.bridge_m68k_to_{donor}_z80a"
            self.assertEqual(installed[bridge]["backend_kind"], "helper_mailbox")
            self.assertEqual(installed[ram]["usable_bytes"], size)
            maps = {w["target_id"]: w for w in new_windows if w["master_id"] == cpu}
            self.assertEqual(set(maps), {ram, bridge, audio})
            host = next(w for w in new_windows if w["master_id"] == master and w["target_id"] == bridge)
            for w, base, length, wait in ((host, mailboxes[audio], 1, 2), (maps[ram], 0, size, 0),
                                         (maps[bridge], 0x5000, 2, 1), (maps[audio], 0x6000, span, 0)):
                self.assertEqual((w["base"], w["size"], w["wait_states"]), (base, length, wait))
                self.assertEqual(w["allowed_widths"], [1])
                self.assertEqual(w["exec"], w["target_id"] == ram)
                self.assertTrue(w["write"])
                self.assertEqual(w["read"], w["target_id"] != audio)
            self.assertEqual({(r["from_id"], r["to_id"], r.get("via_id")) for r in new_routes
                              if cpu in (r["from_id"], r["to_id"])},
                             {(master, cpu, bridge), (cpu, master, bridge), (cpu, audio, None), (cpu, ram, None)})
