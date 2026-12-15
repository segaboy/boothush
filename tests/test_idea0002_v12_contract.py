"""V12 preserves v11 and exercises both secondary processors against their actual banks."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

BOARDS = ROOT / "boards"
ID = "idea0002-full-v12"
DIGEST = "d92063f878f9091225a2ced97f51fbc2dfaeda1e054fb9c59bf8cb9ddb6aa361"
PAIRS = (("saturn", "saturn.work_ram_high_1m"), ("sega32x", "sega32x.sdram_256k"))


def read(name):
    return json.loads((BOARDS / f"{ID}.{name}.json").read_bytes())


def sh2_pair(exchange, command=None):
    # Load the local exchange address from the aligned literal at +0x20.
    code = [0xd107]
    if command is None:
        # Wait for a request byte, add two, publish reply.
        code += [0x8410, 0x8800, 0x89fc, 0x7002, 0x8011]
    else:
        # Publish request, wait for reply, consume it by adding one.
        code += [0xe000 | command, 0x8010, 0x8411, 0x8800, 0x89fc, 0x7001, 0x8012]
    code += [0x001b, 0xaffd, 0x0009]
    return struct.pack(f">{len(code)}H", *code).ljust(32, b"\0") + struct.pack(">I", exchange)


class V12ContractTests(unittest.TestCase):
    def test_regeneration_and_identity(self):
        check = subprocess.run(
            [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v12.py",
             "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
            capture_output=True, text=True, timeout=40,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(check.returncode, 0, check.stdout + check.stderr)
        prev = json.loads((BOARDS / "idea0002-full-v11.lock.json").read_bytes())
        current = read("lock")
        self.assertEqual(current["lock_sha256"], DIGEST)
        self.assertEqual(current["address_maps"][:-2], prev["address_maps"])
        self.assertEqual(current["routes"][:-5], prev["routes"])
        self.assertEqual(current["output_contracts"], prev["output_contracts"])
        before = {i["instance_id"]: i for i in prev["instances"]}
        after = {i["instance_id"]: i for i in current["instances"]}
        self.assertEqual(before.keys(), after.keys())
        self.assertEqual({k for k in after if before[k] != after[k]}, {"ps1.gte_cop2"})
        self.assertEqual(after["ps1.gte_cop2"]["timing_model"], "command_driven")
        self.assertNotIn("ps1.gte_cop2", read("generated")["toolchains"])
        self.assertEqual(len(read("generated")["toolchains"]), 37)
        rc, out, err = run_bh("--board-validate", BOARDS / f"{ID}.lock.json")
        self.assertEqual(rc, 0, out + err)
        summary = json.loads(out)["summary"]
        self.assertEqual(summary["counts"]["total_instances"], 254)
        self.assertEqual(summary["counts"]["implemented_processors"], 38)
        self.assertEqual({row["instance_id"] for row in read("ledger")["rows"]
                          if row["evidence_status"] == "registered"}, set(summary["supported_instance_ids"]))

    def reject(self, mutate, expected):
        sel = read("selection")
        sel["catalog_path"] = str(BOARDS / "catalog-v12.json")
        mutate(sel)
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            src, dst = Path(tmp) / "bad.selection.json", Path(tmp) / "bad.lock.json"
            src.write_text(json.dumps(sel), encoding="utf-8")
            rc, out, err = run_bh("--board-resolve", src, "--output", dst)
            self.assertEqual(rc, 2, (out + err)[:400])
            self.assertEqual(json.loads(out)["error_code"], expected)
            self.assertFalse(dst.exists())

    def test_reject_alias_and_misrouting(self):
        for idx in range(-5, 0):
            self.reject(lambda s: s["routes"].pop(idx), "invalid_route")
        for idx in (-2, -1):
            for change in (dict(size=0x20000), dict(target_offset=0), {"exec": False}, dict(write=False)):
                self.reject(lambda s: s["address_maps"][idx].update(change), "invalid_address_map")
        self.reject(lambda s: s["guest_abi"].update(sh2_secondary_exchange=0), "invalid_sh2_pair")
        self.reject(lambda s: s["address_maps"][-1].update(target_id="ps1.gte_cop2"), "invalid_gte")
        self.reject(lambda s: s.update(catalog_path=str(BOARDS / "catalog-v11.json")), "invalid_gte")

    def test_simultaneous_donor_exchanges(self):
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            images, args = [], []
            for cmd, (donor, bank) in zip((5, 29), PAIRS):
                for side, offset, program in (
                        ("master", 0, sh2_pair(0x0601ff00, cmd)),
                        ("slave", 65536, sh2_pair(0x0600ff00))):
                    cpu = f"{donor}.cpu_sh2_{side}"
                    path = cpu + ".bin"
                    (root / path).write_bytes(program)
                    images.append(dict(cpu_id=cpu, target_id=bank, entry_pc=0x06000000, offset=offset, path=path))
                args.extend(["--inspect-bank", f"{bank}:0x1ff00:3", "--inspect-bank", f"{bank}:0xff00:3"])
            manifest = root / "images.json"
            manifest.write_text(json.dumps(dict(schema_version="boothush.guest_images.v1",
                                               board_lock_sha256=DIGEST, images=images)), encoding="ascii")
            rc, out, err = run_bh("--machine", "custom", "--board", BOARDS / f"{ID}.lock.json",
                                  "--images", manifest, "--ticks", 2000, "--timeout-ms", 5000, *args)
            self.assertEqual(rc, 0, (out + err)[:800])
            result = json.loads(out)
            self.assertEqual(set(result["masters"]), {im["cpu_id"] for im in images})
            self.assertEqual([r["bytes"] for r in result["inspections"]],
                             ["050708", "000000", "1d1f20", "000000"])
