"""Negative tests against the IDEA-0002 participation ledger verifier itself (Section 8)."""
import copy
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from verify_idea0002 import execute_full_driver, verify_ledger


class Idea0002VerifierTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        cls.out_dir = Path(cls.tmp.name) / "driver_evidence"
        cls.exe = Path(os.environ["BOOTHUSH_EXE"]).resolve(strict=True)
        cls.summary = execute_full_driver(cls.exe, cls.out_dir)
        cls.lock = json.loads((ROOT / "boards" / "idea0002-full-v1.lock.json").read_text(encoding="utf-8"))
        cls.ledger = json.loads((cls.out_dir / "verified_ledger.json").read_text(encoding="utf-8"))
        cls.manifest = json.loads((cls.out_dir / "run_a" / "run_manifest.json").read_text(encoding="utf-8"))

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_honest_positive_run_and_denominator(self):
        v = self.summary["verification"]
        self.assertTrue(v["integrity_ok"], v["errors"])
        # Must NOT declare full_release_qualified while unimplemented chips remain!
        self.assertFalse(v["full_release_qualified"])
        self.assertEqual(v["categories"]["all_instances"]["total"], 166)
        self.assertEqual(v["categories"]["all_instances"]["game_proven"], 22)
        self.assertEqual(len(v["categories"]["all_instances"]["missing_ids"]), 144)

    def test_negative_remove_ledger_row_fails(self):
        bad = copy.deepcopy(self.ledger)
        bad["rows"].pop()
        v = verify_ledger(self.lock, bad, self.manifest)
        self.assertFalse(v["integrity_ok"])
        self.assertTrue(any("missing" in e for e in v["errors"]))

    def test_negative_duplicate_hardware_id_fails(self):
        bad = copy.deepcopy(self.ledger)
        bad["rows"].append(copy.deepcopy(bad["rows"][0]))
        v = verify_ledger(self.lock, bad, self.manifest)
        self.assertFalse(v["integrity_ok"])
        self.assertTrue(any("duplicate" in e for e in v["errors"]))

    def test_negative_aliased_private_ram_fails(self):
        bad = copy.deepcopy(self.ledger)
        mem_rows = [r for r in bad["rows"] if r["role"] == "memory"]
        mem_rows[1]["physical_backing_id"] = mem_rows[0]["physical_backing_id"]
        v = verify_ledger(self.lock, bad, self.manifest)
        self.assertFalse(v["integrity_ok"])
        self.assertTrue(any("aliased private RAM" in e for e in v["errors"]))

    def test_negative_substituted_trace_from_another_build_fails(self):
        bad = copy.deepcopy(self.manifest)
        bad["guest_image_hashes"]["genesis.boot_rom_128k"] = "f" * 64
        v = verify_ledger(self.lock, self.ledger, bad)
        self.assertFalse(v["integrity_ok"])
        self.assertTrue(any("guest_image_hashes mismatch" in e for e in v["errors"]))

    def test_negative_truncated_witness_fails(self):
        bad = copy.deepcopy(self.manifest)
        bad["trace"]["dropped"] = 1
        v = verify_ledger(self.lock, self.ledger, bad)
        self.assertFalse(v["integrity_ok"])
        self.assertTrue(any("trace loss" in e for e in v["errors"]))

    def test_negative_silenced_audio_source_fails(self):
        bad = copy.deepcopy(self.manifest)
        bad["audio"]["stems"]["snes.dsp_sdsp"]["peak"] = 0
        v = verify_ledger(self.lock, self.ledger, bad)
        self.assertFalse(v["integrity_ok"])
        self.assertTrue(any("silent stem" in e for e in v["errors"]))

    def test_negative_dropped_job_or_missing_consumer_fails(self):
        bad = copy.deepcopy(self.ledger)
        for r in bad["rows"]:
            if r["instance_id"] == "atari2600.cpu_6507":
                r["consumer"] = ""
        v = verify_ledger(self.lock, bad, self.manifest)
        self.assertFalse(v["integrity_ok"])
        self.assertTrue(any("no real consumer" in e for e in v["errors"]))

    def test_negative_host_injected_output_fails(self):
        bad = copy.deepcopy(self.manifest)
        bad["execution_scope"] = "host_injected"
        v = verify_ledger(self.lock, self.ledger, bad)
        self.assertFalse(v["integrity_ok"])
        self.assertTrue(any("host-computed output" in e for e in v["errors"]))


if __name__ == "__main__":
    unittest.main()
