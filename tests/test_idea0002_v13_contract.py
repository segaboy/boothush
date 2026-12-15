"""Check v13 RSP/Jaguar routing, memory isolation and preservation of the full board."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

BOARDS = ROOT / "boards"
ID = "idea0002-full-v13"
DIGEST = "ddbf40404cd625cb835700bb5807f3c32aaa04a6bff65f0750e6cd8da6489337"


def read(name):
    return json.loads((BOARDS / f"{ID}.{name}.json").read_bytes())


class V13ContractTests(unittest.TestCase):
    def test_rebuild_and_preserve(self):
        proc = subprocess.run(
            [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v13.py",
             "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
            capture_output=True, text=True, timeout=40,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        prev = json.loads((BOARDS / "idea0002-full-v12.lock.json").read_bytes())
        current = read("lock")
        self.assertEqual(current["lock_sha256"], DIGEST)
        self.assertEqual(current["address_maps"][:-7], prev["address_maps"])
        self.assertEqual(current["routes"][:-7], prev["routes"])
        self.assertEqual(current["output_contracts"], prev["output_contracts"])
        before = {i["instance_id"]: i for i in prev["instances"]}
        after = {i["instance_id"]: i for i in current["instances"]}
        self.assertEqual(before.keys(), after.keys())
        self.assertEqual({k for k in after if before[k] != after[k]}, {"n64.rsp", "jaguar.tom_gpu"})

    def test_processor_interfaces(self):
        rc, out, err = run_bh("--board-validate", BOARDS / f"{ID}.lock.json")
        self.assertEqual(rc, 0, out + err)
        summary = json.loads(out)["summary"]
        self.assertEqual(summary["counts"]["total_instances"], 254)
        self.assertEqual(summary["counts"]["implemented_instances"], 226)
        self.assertEqual(summary["counts"]["implemented_processors"], 40)
        self.assertFalse(summary["full_board_runnable"])
        ledger = read("ledger")
        self.assertEqual({i["instance_id"] for i in ledger["rows"] if i["evidence_status"] == "registered"},
                         set(summary["supported_instance_ids"]))
        lock, generated = read("lock"), read("generated")
        parts = {i["instance_id"] for i in lock["instances"] if i["role"] in {"cpu", "audio_cpu", "sub_cpu"}}
        executable = {m["master_id"] for m in lock["address_maps"] if m["exec"]}
        self.assertEqual(len(parts), 40)
        self.assertEqual(executable, parts - {"ps1.gte_cop2"})
        self.assertEqual(executable, set(generated["toolchains"]))
        self.assertEqual(generated["address_maps"], lock["address_maps"])
        self.assertEqual(generated["board_lock_sha256"], DIGEST)

    def reject(self, mutate, expected):
        selection = read("selection")
        selection["catalog_path"] = str(BOARDS / "catalog-v13.json")
        mutate(selection)
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            source, target = Path(tmp) / "bad.selection.json", Path(tmp) / "bad.lock.json"
            source.write_text(json.dumps(selection), encoding="utf-8")
            rc, out, err = run_bh("--board-resolve", source, "--output", target)
            self.assertEqual(rc, 2, (out + err)[:400])
            self.assertEqual(json.loads(out)["error_code"], expected)
            self.assertFalse(target.exists())

    def test_invalid_worker_ports(self):
        for i in range(-7, 0):
            with self.subTest(index=i):
                self.reject(lambda s: s["routes"].pop(i), "invalid_route")
                self.reject(lambda s: s["address_maps"][i].update(target_offset=1), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-7].update(write=True), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-6].update({"exec": True}), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-1].update(allowed_widths=[1, 2, 4]), "invalid_address_map")
        self.reject(lambda s: s["guest_abi"].update(vr4300_sp_status=0x04040000), "invalid_local_processor")
        self.reject(lambda s: s.update(catalog_path=str(BOARDS / "catalog-v12.json")), "invalid_local_processor")
        for name in ("n64.rsp_imem_4k", "n64.rsp_dmem_4k", "jaguar.tom_local_ram_4k"):
            self.reject(lambda s: s["memory_overrides"].append(
                dict(instance_id=name, mode="cap", usable_bytes=4095)), "invalid_local_memory")
