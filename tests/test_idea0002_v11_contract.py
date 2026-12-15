"""Check the v11 PVR2 + GP0/GP1 contract and reject inconsistent wiring."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh
from tideworks_gpu import Guest, pair

BOARDS = ROOT / "boards"
PREFIX = BOARDS / "idea0002-full-v11"
DIGEST = "2913bf3d2b8a95f7390cf92f6e307e3b470d4cf2a7ffca25ff7d882a58ca1a6b"
PVR, RAM = "dreamcast.pvr2_clx2", "dreamcast.vram_8m"
GPU, LATCH = "ps1.gpu", "board.play_controls"
ARM, ST = "3do.cpu_arm60", "snes.addon_st018"


def read(name):
    return json.loads(PREFIX.with_suffix(f".{name}.json").read_bytes())


class V11ContractTests(unittest.TestCase):
    def run_display(self, overlay=True, start=4, fault=None):
        # The ARM programs rendezvous through shared DRAM+0x3000. PS1 scanout
        # wraps at both edges. The PVR base has an extra 32-bit word per row.
        arm, worker = Guest(), Guest(worker=True)
        arm.write(4, 0, 0x08000027, 0x05000000 | 1023 | (511 << 10), 0x03000000 | int(not overlay))
        arm.write(0, 0xa0000000, pair(1023, 511), pair(2, 2), pair(31, 0), pair(0, 0x8000))
        arm.code.append(0xe3a00408)  # r0 = PVR2
        arm.write(0x44, 5)
        arm.write(0x50, start)
        arm.signal(1)
        worker.wait(1)
        worker.code.append(0xe3a00408)
        size = 319 | (479 << 10) | (2 << 20)
        worker.write(0x5c, size)
        worker.code.extend((0xe5901050, 0xe5821004))  # read SOF1 into DRAM+0x3004
        worker.code.append(0xe3a00404)  # r0 = Dreamcast VRAM
        worker.write(4, pair(0x07e0, 0x001f))
        worker.write(4 + 1280, 0xffffffff)  # padding must not appear
        worker.write(4 + 1284, pair(0xf800, 0xffff))
        worker.signal(2)
        arm.wait(2)
        arm.code.extend((0xe590105c, 0xe5821008, 0xe3a03405, 0xe5831008))  # read size and publish
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            (root / "arm.bin").write_bytes(arm.image())
            (root / "worker.bin").write_bytes(worker.image())
            (root / "corner.bin").write_bytes(struct.pack("<H", 0x07ff))
            manifest = root / "images.json"
            manifest.write_text(json.dumps(dict(
                schema_version="boothush.guest_images.v1", board_lock_sha256=DIGEST,
                images=[
                    dict(cpu_id=ARM, target_id="3do.dram_2m", path="arm.bin", offset=0, entry_pc=0),
                    dict(cpu_id=ST, target_id="snes.st018_ram_16k", path="worker.bin", offset=0, entry_pc=0),
                    dict(target_id=RAM, path="corner.bin", offset=4 + 479*1284 + 1278, data_only=True)
                ])), encoding="ascii")
            code, out, err = run_bh("--machine", "custom", "--board", PREFIX.with_suffix(".lock.json"),
                                    "--images", manifest, "--ticks", 10000, "--timeout-ms", 5000,
                                    "--inspect-bank", "3do.dram_2m:0x3000:12", "--evidence", root / "capture")
            self.assertEqual(code, int(fault is not None), (out + err)[:1000])
            result = json.loads(out)
            if fault:
                self.assertEqual(result["status"], "bus_fault")
                self.assertEqual((result["fault"]["device"], result["fault"]["code"]), (PVR, fault))
                return
            self.assertEqual(result["video"]["published_frames"], 1)
            self.assertEqual(result["video"]["source"], PVR)
            self.assertEqual(result["inspections"][0]["bytes"], struct.pack("<3I", 2, start, size).hex())
            report = result["devices"][PVR]
            self.assertEqual((report["register_writes"], report["frames"], report["pixels_read"]),
                             (3, 1, 640 * 480))
            self.assertEqual(report["visible_pixels"], 640 * 480 - (2 if overlay else 0))
            self.assertEqual(result["devices"][GPU]["display_reads"], 640 * 480 if overlay else 0)
            expected = bytearray(640 * 480 * 3)
            expected[:6] = bytes((255, 0, 0) if overlay else (0, 255, 0)) + bytes((0, 0, 255))
            expected[1920:1926] = bytes((255, 0, 0)) + (bytes(3) if overlay else b"\xff" * 3)
            expected[-3:] = bytes((0, 255, 255))
            frame = (root / "capture" / "frame.ppm").read_bytes()
            self.assertTrue(frame == b"P6\n640 480\n255\n" + expected,
                            f"scanout differs at start or corner: {frame[:32]!r}, {frame[-9:]!r}")

    def test_standby_interval(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            (d / "wait.bin").write_bytes(struct.pack("<II", 0xef000000, 0xeafffffd))
            cpu = dict(cpu_id=ARM, target_id="3do.dram_2m", path="wait.bin", entry_pc=0)
            for delay in (64, 512, 4096, 0, 1000, 8192):
                cpu["standby_cycles"] = delay
                manifest = d / "test.json"
                manifest.write_text(json.dumps(dict(board_lock_sha256=DIGEST, images=[cpu])))
                code, out, err = run_bh("--machine","custom","--board",PREFIX.with_suffix(".lock.json"),
                                         "--images",manifest,"--ticks",10,"--timeout-ms",5000)
                if delay in (0, 1000, 8192):
                    self.assertNotEqual(code, 0)
                    self.assertIn("standby_cycles", out + err)
                    continue
                self.assertEqual(code, 0, (out + err)[:300])
                master = json.loads(out)["masters"][ARM]
                self.assertEqual(master["instructions"], 10)
                self.assertEqual(master["cycles"], 5*(delay+2))

    def test_dual_arm_scanout(self):
        self.run_display()
        self.run_display(overlay=False)

    def test_invalid_scanout(self):
        self.run_display(start=2, fault="invalid_register_access")
        self.run_display(start=0x7ffffc, fault="invalid_display_route")

    def test_reproducible_and_registered(self):
        result = subprocess.run(
            [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v11.py",
             "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
            capture_output=True, text=True, timeout=40,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        code, out, err = run_bh("--board-validate", PREFIX.with_suffix(".lock.json"))
        self.assertEqual(code, 0, out + err)
        summary = json.loads(out)["summary"]
        self.assertEqual(summary["lock_sha256"], DIGEST)
        self.assertFalse(summary["full_board_runnable"])
        self.assertEqual(summary["counts"]["programmable_processors"], 40)
        self.assertEqual(summary["counts"]["implemented_instances"], 223)
        ledger = read("ledger")
        self.assertEqual(ledger["board_lock_sha256"], DIGEST)
        self.assertEqual(len(ledger["rows"]), 254)
        for status, key in (("registered", "supported_instance_ids"),
                            ("unimplemented", "unsupported_instance_ids")):
            self.assertEqual({i["instance_id"] for i in ledger["rows"] if i["evidence_status"] == status},
                             set(summary[key]))
        self.assertIn(PVR, summary["supported_instance_ids"])

    def test_preserve_v10_instances_and_abi(self):
        prior = json.loads((BOARDS / "idea0002-full-v10.lock.json").read_bytes())
        current, generated = read("lock"), read("generated")
        self.assertEqual(generated["board_lock_sha256"], DIGEST)
        for key in ("guest_abi", "address_maps", "output_contracts"):
            self.assertEqual(generated[key], current[key])
        self.assertEqual(current["guest_abi"], dict(prior["guest_abi"], version=11, pvr2_base=0x08000000))
        old = {i["instance_id"]: i for i in prior["instances"]}
        new = {i["instance_id"]: i for i in current["instances"]}
        self.assertEqual(old.keys(), new.keys())
        self.assertEqual({k for k in old if old[k] != new[k]}, {PVR, LATCH})
        self.assertEqual(new[PVR]["backend_kind"], "pvr2_display")
        self.assertEqual(new[ARM]["endianness"], "little")
        self.assertEqual(current["address_maps"][:-2], prior["address_maps"])
        for master, window in zip((ARM, ST), current["address_maps"][-2:]):
            self.assertEqual(window, dict(master_id=master, target_id=PVR, base=0x08000000, size=0x2000,
                                          target_offset=0, allowed_widths=[4], wait_states=0, read=True,
                                          write=True, **{"exec": False}))
        self.assertFalse(any(r["from_id"] == GPU and r["to_id"] == LATCH for r in current["routes"]))
        screen = current["output_contracts"]["play_display"]
        for d, dev, mem, fmt in ((screen, PVR, RAM, "RGB565"), (screen["overlay"], GPU, "ps1.vram_1m", "BGR555")):
            self.assertEqual((d["device_id"], d["memory_id"], d["format"]), (dev, mem, fmt))
            self.assertEqual((d["width"], d["height"]), (640, 480))

    def reject(self, change, expected):
        selection = read("selection")
        selection["catalog_path"] = str(BOARDS / "catalog-v11.json")
        change(selection)
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            src = Path(tmp) / "bad.selection.json"
            dest = Path(tmp) / "bad.lock.json"
            src.write_text(json.dumps(selection), encoding="utf-8")
            code, out, err = run_bh("--board-resolve", src, "--output", dest)
            self.assertEqual(code, 2, (out + err)[:500])
            self.assertEqual(json.loads(out)["error_code"], expected, out)
            self.assertFalse(dest.exists())

    def test_bad_register_windows_and_wiring(self):
        for field, value in dict(base=0x08000004, target_offset=4, size=8, allowed_widths=[2, 4],
                                 wait_states=1, read=False, write=False, master_id=ARM).items():
            with self.subTest(field=field):
                self.reject(lambda s: s["address_maps"][-1].update({field: value}), "invalid_address_map")
        self.reject(lambda s: s["address_maps"].pop(-2), "invalid_address_map")
        self.reject(lambda s: next(w for w in s["address_maps"] if w["target_id"] == RAM and
                                   w["master_id"] == ST).update(write=False), "invalid_address_map")
        self.reject(lambda s: s["memory_overrides"].append(
            dict(instance_id=RAM, mode="cap", usable_bytes=4096)), "invalid_pvr2_vram")
        for i in range(-5, 0):
            with self.subTest(missing=i):
                self.reject(lambda s: s["routes"].pop(i), "invalid_route")
        self.reject(lambda s: s["routes"][-2].update(width_bits=8), "invalid_route")
        self.reject(lambda s: s["routes"].append(dict(s["routes"][-1], route_id="direct", from_id=GPU)),
                    "invalid_route")
        self.reject(lambda s: s["guest_abi"].update(pvr2_base=0), "invalid_pvr2")
        self.reject(lambda s: s["guest_abi"].update(version=10), "invalid_pvr2")
        self.reject(lambda s: s.update(catalog_path=str(BOARDS / "catalog-v10.json")), "invalid_pvr2")

    def test_bad_display_contract(self):
        for target in ("base", "overlay"):
            for field, value in dict(width=320, height=240, format="RGB24", origin="other").items():
                with self.subTest(target=target, field=field):
                    def change(s):
                        display = s["output_contracts"]["play_display"]
                        (display if target == "base" else display["overlay"])[field] = value
                    self.reject(change, "invalid_display_mode")
        self.reject(lambda s: s["output_contracts"]["play_display"]["overlay"].update(mode="opaque"),
                    "invalid_display_mode")
        self.reject(lambda s: s["output_contracts"]["play_display"].pop("overlay"), "invalid_display_mode")
        self.reject(lambda s: s["display_modes"][-1].update(bpp=32), "invalid_display_mode")
