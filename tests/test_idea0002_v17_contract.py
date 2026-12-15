"""Dual ARM original programs for the v17 VDP2 background and immutable wiring."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh
from test_32x_vdp import select, halfword
from tideworks_gpu import ARM, WORKER, DRAM, RAM, Guest, pair

BOARDS = ROOT / "boards"
ID = "idea0002-full-v17"
LOCK = BOARDS / f"{ID}.lock.json"
DIGEST = "ccd62e0b46571c147eb3a003a2752845d5a98f9e26393ccba72623d0a9082c54"
VDP, VRAM = "saturn.vdp2", "saturn.vdp2_vram_512k"
BASE, REGS = 0x11000000, 0x11080000


class Vdp2Tests(unittest.TestCase):
    def test_regenerate(self):
        subprocess.run([sys.executable, "-B", ROOT / "scripts/generate_idea0002_v17.py",
                        "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
                       check=True, timeout=40, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        prior = json.loads((BOARDS / "idea0002-full-v16.lock.json").read_bytes())
        lock = json.loads(LOCK.read_bytes())
        self.assertEqual(lock["lock_sha256"], DIGEST)
        self.assertEqual(lock["address_maps"][:-4], prior["address_maps"])
        self.assertEqual(lock["routes"][:-6], prior["routes"])
        self.assertEqual(lock["display_modes"], prior["display_modes"])
        self.assertEqual(lock["guest_abi"], {**prior["guest_abi"], "version": 17,
                         "saturn_vdp2_vram_base": BASE, "saturn_vdp2_base": REGS})
        for item in (lock, prior):
            item["instances"] = {i["instance_id"]: i for i in item["instances"]}
        self.assertEqual(lock["instances"].pop(VDP)["backend_kind"], "saturn_vdp2")
        self.assertEqual(prior["instances"].pop(VDP)["backend_kind"], "unimplemented")
        self.assertEqual(lock["instances"], prior["instances"])
        lock["output_contracts"]["play_display"].pop("saturn_vdp2_background")
        self.assertEqual(lock["output_contracts"], prior["output_contracts"])
        code, out, err = run_bh("--board-validate", LOCK)
        self.assertEqual(code, 0, (out+err)[:500])
        summary = json.loads(out)["summary"]
        counts = summary["counts"]
        self.assertEqual((counts["total_instances"], counts["implemented_instances"]), (254, 229))
        self.assertEqual((counts["implemented_processors"], counts["implemented_display_functions"]), (40, 8))
        ledger = json.loads((BOARDS / f"{ID}.ledger.json").read_bytes())
        self.assertEqual(set(summary["supported_instance_ids"]),
                         {row["instance_id"] for row in ledger["rows"] if row["evidence_status"] == "registered"})

    def reject(self, mutate, expected):
        sel = json.loads((BOARDS / f"{ID}.selection.json").read_bytes())
        sel["catalog_path"] = str(BOARDS / "catalog-v17.json")
        mutate(sel)
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            source, target = Path(tmp) / "input.json", Path(tmp) / "lock.json"
            source.write_text(json.dumps(sel), encoding="utf-8")
            rc, out, err = run_bh("--board-resolve", source, "--output", target)
            self.assertEqual(rc, 2, (out+err)[:500])
            self.assertEqual(json.loads(out)["error_code"], expected)
            self.assertFalse(target.exists())

    def test_invalid_wiring(self):
        for i in range(-6, 0):
            self.reject(lambda s: s["routes"].pop(i), "invalid_route")
        for i in range(-4, 0):
            self.reject(lambda s: s["address_maps"].pop(i), "invalid_address_map")
        self.reject(lambda s: s["address_maps"][-1].update(allowed_widths=[2,4]), "invalid_address_map")
        self.reject(lambda s: s["guest_abi"].update(version=16), "invalid_saturn_vdp2")
        self.reject(lambda s: s["guest_abi"].update(saturn_vdp2_base=0), "invalid_saturn_vdp2")
        for change in (dict(before="saturn.vdp1"), dict(mode="key"), dict(memory_id="ps1.vram_1m")):
            self.reject(lambda s: s["output_contracts"]["play_display"]["saturn_vdp2_background"].update(change),
                        "invalid_display_mode")

    def scene(self, enable=1, wide=False, reserved=False, fault=None):
        arm, worker = Guest(), Guest(worker=True)
        arm.write(4, 0, 0x08000027, 0x05000000, 0x03000000)
        arm.write(0, 0xa0000000, pair(0,0), pair(2,1), pair(31,0))  # first pixel red from PS1
        select(arm, 0x08000000)
        arm.write(0x44, 5)
        arm.write(0x50, 0)
        arm.write(0x5c, 319 | (479 << 10) | (1 << 20))
        select(arm, 0x04000000)
        arm.write(4, pair(31,31))  # blue at (2,0) and (3,0)
        select(arm, REGS)
        if wide:
            arm.write(0, enable)
        halfword(arm, 6 if reserved else 0, enable)
        halfword(arm, 2, 2047)
        arm.signal(1)
        worker.wait(1)
        select(worker, BASE + 0x7fffc)
        halfword(worker, 2, 0xffff)  # hidden by red PS1 pixel
        select(worker, BASE + 0x7f800)
        worker.write(0, pair(0x83e0, 0x001f))  # green and transparent over blue
        halfword(worker, 4, 0x8000)           # opaque black over blue
        select(worker, REGS)
        halfword(worker, 4, 511)
        worker.signal(2)
        arm.wait(2)
        arm.code.extend((0xe1d010b2, 0xe5821004, 0xe1d010b4, 0xe5821008))  # scroll readback
        arm.code.extend((0xe3a03405, 0xe5831008))  # publish
        select(arm, BASE)
        arm.write(0, 0)  # post-latch change
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            images = []
            for cpu, target, program in ((ARM, DRAM, arm), (WORKER, RAM, worker)):
                filename = cpu + ".bin"
                (root / filename).write_bytes(program.image())
                images.append(dict(cpu_id=cpu, entry_pc=0, target_id=target, path=filename))
            (root / "bitmap.bin").write_bytes(struct.pack("<H", 0xffff))
            images.append(dict(target_id=VRAM, data_only=True, path="bitmap.bin"))
            config = root / "images.json"
            config.write_text(json.dumps(dict(board_lock_sha256=DIGEST, images=images)), encoding="ascii")
            panel = root / "panel.json"
            panel.write_text(json.dumps({"$panel": {"details": True}}), encoding="ascii")
            code, out, err = run_bh("--machine", "custom", "--board", LOCK, "--images", config,
                                     "--ticks", 10000, "--timeout-ms", 5000, "--inspect-bank", DRAM+":0x3004:8",
                                     "--evidence", root / "capture", "--activity-json", root / "activity.json",
                                     "--dashboard-labels", panel)
            self.assertEqual(code, int(fault is not None), (out+err)[:500])
            result = json.loads(out)
            if fault:
                self.assertEqual((result["fault"]["device"], result["fault"]["code"]), (VDP, fault))
                return
            self.assertEqual(result["inspections"][0]["bytes"], struct.pack("<II", 1023,255).hex())
            report = result["devices"][VDP]
            self.assertEqual((report["frames"], report["pixels_read"], report["visible_pixels"]),
                             (enable, enable*640*256, enable*3))
            activity = json.loads((root / "activity.json").read_bytes())
            self.assertEqual(activity["gpus"][VDP], report)
            bank = activity["banks"][VRAM]
            self.assertEqual(bank["reads"], enable*640*256)
            self.assertEqual(bank["read_bytes"], enable*640*256*2)
            self.assertEqual(bank["read_end_exclusive"], enable*524288)
            expected = bytearray(640*480*3)
            expected[0] = expected[8] = 255
            if enable:
                expected[4] = 255
                expected[1923:1926] = bytes([255]*3)
            else:
                expected[11] = 255
            self.assertTrue((root/"capture/frame.ppm").read_bytes() == b"P6\n640 480\n255\n"+expected)

    def test_two_arm_priority_wrap_and_transparency(self):
        self.scene()
        self.scene(enable=0)

    def test_invalid_mmio(self):
        self.scene(wide=True, fault="illegal_access_width")
        self.scene(reserved=True, fault="invalid_register_access")
        self.scene(enable=2, fault="invalid_register_access")
