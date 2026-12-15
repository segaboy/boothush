"""Reproduce all v6 artifacts and exercise the optional custom guest deadline."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh, Asm68k


class V6ContractTests(unittest.TestCase):
    def test_lock_and_contract_regenerate(self):
        result = subprocess.run([sys.executable, "-B", ROOT / "scripts/generate_idea0002_v6.py",
                                 "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
                                capture_output=True, text=True, timeout=40)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        def board(n):
            return json.loads((ROOT / f"boards/idea0002-full-v{n}.lock.json").read_text(encoding="utf-8"))
        prior, current = board(5), board(6)
        self.assertEqual(current["address_maps"][:len(prior["address_maps"])], prior["address_maps"])
        self.assertEqual(current["lock_sha256"], "291330abeb89623265c665840eccec80205a39f7216755d3e6a8132d3306c60d")
        self.assertEqual(len(current["instances"]), 251)
        self.assertEqual(len(current["guest_abi"]["m68k_sound_ports"]), 36)
        ledger = json.loads((ROOT / "boards/idea0002-full-v6.ledger.json").read_text(encoding="utf-8"))
        self.assertEqual({r["instance_id"] for r in ledger["rows"]},
                         {i["instance_id"] for i in current["instances"]})
        self.assertEqual(sum(r["evidence_status"] == "registered" for r in ledger["rows"]), 218)
        self.assertFalse(any(r["evidence_status"] == "game_proven" for r in ledger["rows"]))

    def test_until_us_start_boundary_and_early_termination(self):
        lock = ROOT / "boards/idea0002-full-v6.lock.json"
        asm = Asm68k()
        asm.reset_vectors(0x10fffc, "loop")
        asm.label("loop")
        asm.bcc("bra", "loop")
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            tmp = Path(tmp)
            (tmp / "loop.bin").write_bytes(asm.link())
            images = tmp / "loop.json"
            images.write_text(json.dumps(dict(board_lock_sha256=json.loads(lock.read_text())["lock_sha256"],
                                              images=[dict(target_id="genesis.boot_rom_128k", path="loop.bin")])))
            def trial(code, *args):
                rc, out, err = run_bh("--machine", "custom", "--board", lock, "--images", images, *args)
                self.assertEqual(rc, code, out + err)
                return json.loads(out)
            m = trial(0, "--until-us", 1000)
            self.assertEqual(m["status"], "guest_time_limit")
            self.assertTrue(1000000 <= m["stop_boundary_ns"] < 1002000)
            self.assertEqual(m["stop_boundary_ns"], m["masters"]["genesis.cpu_m68000"]["guest_time_ns"])
            self.assertEqual(m["ticks_completed"], m["masters"]["genesis.cpu_m68000"]["instructions"])
            short = trial(1, "--until-us", 1000, "--ticks", 5)
            self.assertEqual(short["status"], "tick_limit")
            self.assertEqual(short["ticks_completed"], 5)
            self.assertNotIn("stop_boundary_ns", short)
            for args in [("0",), ("-1",), ("3600000001",), ("10", "--until-us", "200")]:
                self.assertEqual(trial(2, "--until-us", *args)["error_code"], "invalid_arguments")
