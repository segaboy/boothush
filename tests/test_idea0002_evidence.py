"""Exercise custom board bounds, artifact identity and causal controls through BootHush."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh
from guest_asm import Asm68k

sys.path.insert(0, str(ROOT / "scripts"))
from verify_idea0002 import check_sluice_controls, execute_full_driver, verify_ledger


class BoardEvidenceTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.lock = ROOT / "boards" / "idea0002-full-v1.lock.json"
        self.data = json.loads(self.lock.read_text(encoding="utf-8"))
        guest = Asm68k(0, 4096)
        guest.reset_vectors(0x10fffc, "copy")
        guest.label("copy")
        guest.move_b_abs_dn(0x100000, 0)
        guest.move_b_dn_abs(0, 0x100010)
        guest.bcc("bra", "copy")
        (self.root / "boot.bin").write_bytes(guest.link())
        self.images = [{"target_id": "genesis.boot_rom_128k", "path": "boot.bin"}]
        self.manifest = self.root / "images.json"

    def invoke(self, *args, code=0):
        self.manifest.write_text(json.dumps({"board_lock_sha256": self.data["lock_sha256"],
                                             "images": self.images}), encoding="utf-8")
        rc, out, err = run_bh("--machine", "custom", "--board", self.lock, "--images", self.manifest,
                              "--timeout-ms", "5000", *args)
        self.assertEqual(rc, code, out + err)
        return json.loads(out)

    def test_multiple_segments_overlay_and_exact_frame_schedule(self):
        for i in range(2):
            data = bytes([0x21 + i])
            (self.root / f"{i}.bin").write_bytes(data)
            self.images.append({"target_id": "genesis.work_ram_64k", "offset": i, "path": f"{i}.bin",
                                "sha256": hashlib.sha256(data).hexdigest()})
        def capture(name, *extra):
            return self.invoke("--ticks", "55000", "--evidence", self.root / name, "--video-fps", "60",
                               "--inspect-bank", "genesis.work_ram_64k:0x10:1", *extra)
        first = capture("one")
        self.assertEqual(first, capture("repeat"))
        self.assertEqual(first["inspections"][0]["bytes"], "21")
        self.assertEqual([s["offset"] for s in first["guest_image_segments"]], [0, 0, 1])
        samples = first["video"]["samples"]
        self.assertGreaterEqual(len(samples), 3)
        for i, item in enumerate(samples, 1):
            self.assertEqual(item["requested_ns"], (i * 10**9 + 59) // 60)
            self.assertGreaterEqual(item["observed_ns"], item["requested_ns"])
            frame = self.root / "one" / "frames" / item["file"]
            self.assertEqual(hashlib.sha256(frame.read_bytes()).hexdigest(), item["sha256"])
        self.assertEqual(first["video"]["dropped_frames"], 0)
        changed = capture("override", "--overlay", "genesis.work_ram_64k:0:7e")
        self.assertEqual(changed["inspections"][0]["bytes"], "7e")
        self.assertEqual(changed["guest_image_segments"], first["guest_image_segments"])
        self.assertEqual(changed["applied_overlays"][0]["sha256"], hashlib.sha256(b"~").hexdigest())
        self.images[-1]["sha256"] = "0" * 64
        self.assertEqual(self.invoke(code=2)["error_code"], "image_load_error")

    def test_invalid_parameters_have_no_guest_or_evidence_side_effects(self):
        out = self.root / "must-not-exist"
        for option, value in (("--ticks", "1x"), ("--ticks", "-1"), ("--timeout-ms", "4294967297"),
                              ("--video-fps", "61"), ("--mute-audio", "missing"),
                              ("--inspect-bank", "genesis.work_ram_64k:65535:2"),
                              ("--inspect-bank", "unknown:0:1"), ("--inspect-bank", "bad"),
                              ("--inspect-bank", "genesis.work_ram_64k:-1:2"),
                              ("--overlay", "genesis.work_ram_64k:1x:10"),
                              ("--overlay", "genesis.work_ram_64k:-1:10")):
            with self.subTest(option=option, value=value):
                r = self.invoke("--evidence", out, option, value, code=2)
                self.assertIn("error_code", r)
                self.assertFalse(out.exists())
        replay = self.root / "input.json"
        replay.write_text(json.dumps({"events": [{"device_id": "atari2600.riot_6532", "pin": "swcha",
                                                  "time_ns": 0, "value": 256}]}))
        self.assertEqual(self.invoke("--input", replay, code=2)["error_code"], "input_load_error")
        self.images[0]["offset"] = -1
        self.assertEqual(self.invoke(code=2)["error_code"], "image_load_error")
        self.images[0]["offset"] = 0
        self.assertEqual(self.invoke("--evidence", self.manifest / "capture", code=2)["error_code"], "output_error")

    def test_bad_locks_and_overrides_are_refused_by_resolver(self):
        for field, value in (("base", 1 << 32), ("base", 1e60), ("size", -1), ("allowed_widths", [3]),
                             ("bank_size", 32768), ("bank_count", 4294967296), ("wait_states", -1),
                             ("byte_lane", "wrong"), ("target_offset", 2**62)):
            with self.subTest(field=field):
                selection = json.loads(self.lock.with_name("idea0002-full-v1.selection.json").read_text())
                selection["catalog_path"] = str(self.lock.parent / "catalog.json")
                next(w for w in selection["address_maps"] if w.get("bank_count"))[field] = value
                path = self.root / "bad.json"
                path.write_text(json.dumps(selection))
                rc, out, _ = run_bh("--board-resolve", path, "--output", self.root / "unused")
                self.assertEqual(rc, 2, out)
                self.assertEqual(json.loads(out)["error_code"], "invalid_address_map")

    def test_unobserved_control_or_substituted_proof_fails(self):
        folder = self.root / "verification"
        execute_full_driver(Path(os.environ["BOOTHUSH_EXE"]), folder)
        runs = [json.loads((folder / name / "run_manifest.json").read_text()) for name in
                ("run_a", "run_no_input", "run_1bit_pvs", "run_mute_sdsp", "run_mute_tia")]
        runs[2] = runs[1]
        with self.assertRaises(RuntimeError):
            check_sluice_controls(*runs)
        ledger = json.loads((folder / "verified_ledger.json").read_text())
        self.assertFalse(verify_ledger(self.data, ledger)["integrity_ok"])
        row = next(r for r in ledger["rows"] if r["evidence_status"] == "game_proven")
        row["trace_event_ids"] = [runs[0]["trace"]["retained"] + 1]
        self.assertFalse(verify_ledger(self.data, ledger, runs[0])["integrity_ok"])
