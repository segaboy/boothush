"""Exercise the v18 inventory, strict execution, and both ARM raster apertures."""
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from test_32x_vdp import select
from tideworks_gpu import ARM, DRAM, WORKER, RAM, Guest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BoardError, BootHush

OLD = ROOT / "boards/idea0002-full-v17.lock.json"
LOCK = ROOT / "boards/raster-v18/idea0002-full-v18.lock.json"
PIN = "3ffda29e6cf10cde6b824031c2abb7d08448b92483a528f7a4ecb7dfd695e8b2"
BASE, STRIDE = 0x12000000, 0x100
DMG, VRAM = "gameboy.ppu_dmg", "gameboy.vram_8k"
VDP1 = "saturn.vdp1_vram_512k"

# Native results for all-set source bits, except RDP fill and VI scanout.
# The order below fixes the guest slot ABI independently of the generator.
EXPECTED = {
    "3do.madam": 0x7fff, "atari5200.antic": 3, "atari5200.gtia": 0xfe,
    "atari7800.maria": 3, "colecovision.vdp_tms9928a": 15, DMG: 3,
    "gamegear.vdp_lcd": 15, "gbc.ppu_cgb": 3, "intellivision.stic_8900": 7,
    "jaguar.tom_asic": 0xffff, "lynx.suzy_blitter": 15,
    "n64.rdp": (0xf801, 0x07c1), "n64.vi": (0xff0000, 0x00ff00),
    "neogeo.lspc2_video": 15, "nes.ppu_2c02": 3, "ngpc.k2ge_video": 3,
    "odyssey2.vdc_8244": 8, "pce.vce_huc6260": 0x1ff, "pce.vdc_huc6270": 15,
    "saturn.scu": 0xffffffff, "segacd.asic_315_5548": 15, "sms.vdp_315_5124": 15,
    "snes.ppu1_5c77": 15, "snes.ppu2_5c78": 0x7fff, "wsc.sphinx_video": 15,
}


def read_row(program, offset):
    for x in range(8):
        # LDR r1,[r0,#result] / STR r1,[r2,#output] in shared 3DO RAM.
        program.code.extend((0xe5901040 + 4*x, 0xe5821000 + offset + 4*x))


class RasterBoard(unittest.TestCase):
    def setUp(self):
        self.api = BootHush(os.environ["BOOTHUSH_EXE"])
        temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)

    def test_regenerate(self):
        subprocess.run([sys.executable, "-B", ROOT / "scripts/generate_idea0002_v18_raster.py",
                        "--boothush", self.api.executable, "--check"], check=True, timeout=45,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        old, new = (json.loads(path.read_bytes()) for path in (OLD, LOCK))
        self.assertEqual(new["lock_sha256"], PIN)
        self.assertEqual(new["guest_abi"], dict(old["guest_abi"], version=18,
                                               raster_base=BASE, raster_stride=STRIDE))
        self.assertEqual(new["address_maps"][:-50], old["address_maps"])
        self.assertEqual(new["routes"][:-76], old["routes"])
        self.assertEqual(new["output_contracts"], old["output_contracts"])
        self.assertEqual(new["display_modes"], old["display_modes"])

    def test_catalog_and_ledger(self):
        before, after = ({i["instance_id"]: i for i in self.api.catalog(path)["instances"]}
                         for path in (OLD, LOCK))
        self.assertEqual(set(before), set(after))
        self.assertEqual(sorted(k for k, row in before.items() if not row["implemented"]), list(EXPECTED))
        self.assertEqual({k for k in after if before[k] != after[k]}, set(EXPECTED))
        for key in EXPECTED:
            self.assertEqual(after[key]["backend_kind"], "raster_" + key.replace(".", "_"))
            self.assertTrue(after[key]["implemented"])
        summary = self.api.validate(LOCK)["summary"]
        self.assertTrue(summary["full_board_runnable"])
        self.assertFalse(summary["unsupported_instance_ids"])
        self.assertEqual(set(summary["supported_instance_ids"]), set(after))
        counts = summary["counts"]
        self.assertEqual((counts["total_instances"], counts["implemented_instances"]), (254, 254))
        self.assertEqual((counts["implemented_processors"], counts["implemented_display_functions"]), (40, 32))
        ledger = json.loads((ROOT / "boards/raster-v18/idea0002-full-v18.ledger.json").read_bytes())
        self.assertEqual(ledger["board_lock_sha256"], PIN)
        self.assertEqual({row["instance_id"] for row in ledger["rows"]
                          if row["evidence_status"] == "registered"}, set(after))

    def test_reject_miswiring(self):
        for change, error in (("swap", "invalid_raster_socket"), ("missing", "invalid_raster_socket"),
                              ("wrong_bank", "invalid_route"), ("width", "invalid_address_map"),
                              ("stride", "invalid_raster_layout"), ("unmarked", "invalid_raster_layout")):
            with self.subTest(change=change):
                data = json.loads(LOCK.read_bytes())
                del data["lock_sha256"]
                if change == "swap":
                    parts = {i["instance_id"]: i for i in data["instances"]}
                    a, b = parts[DMG], parts["gbc.ppu_cgb"]
                    a["backend_kind"], b["backend_kind"] = b["backend_kind"], a["backend_kind"]
                elif change == "missing":
                    data["routes"].remove(next(r for r in data["routes"]
                                               if r["from_id"] == "saturn.scu" and r["to_id"] == VDP1))
                elif change == "wrong_bank":
                    next(r for r in data["routes"] if r["from_id"] == DMG)["to_id"] = "snes.vram_64k"
                elif change == "width":
                    next(w for w in data["address_maps"] if w["target_id"] == DMG)["allowed_widths"] = [2]
                elif change == "unmarked":
                    # ABI 18 is also the PC Engine video board, which has no raster bus.
                    del data["guest_abi"]["raster_base"], data["guest_abi"]["raster_stride"]
                else:
                    data["guest_abi"]["raster_stride"] = 4
                # Each invalid board has a fresh valid digest. Exercise structural validation.
                payload = json.dumps(data, sort_keys=True, separators=(",", ":"), ensure_ascii=False)
                data["lock_sha256"] = sha256(payload.encode()).hexdigest()
                path = self.work / "invalid.lock.json"
                path.write_text(json.dumps(data), encoding="utf-8")
                with self.assertRaises(BoardError) as caught:
                    self.api.validate(path)
                self.assertEqual(caught.exception.report["error_code"], error)

    def test_both_v18_boards_stay_distinct(self):
        video = ROOT / "boards/idea0002-full-v18.lock.json"
        reports = [self.api.validate(path) for path in (LOCK, video)]
        self.assertEqual({r["summary"]["board_id"] for r in reports}, {"idea0002-full-v18"})
        self.assertEqual([r["lock_sha256"] for r in reports],
                         [PIN, "4cd8e3703e81e8580cb5f8945a550abac7e1365384e48f4f65a961bc67b88b6e"])
        self.assertEqual([r["summary"]["counts"]["implemented_instances"] for r in reports], [254, 231])

    def execute(self, board, program, inspect=(), cpu=ARM):
        src = self.work / (cpu + ".bin")
        src.write_bytes(program.image())
        images = src.with_suffix(".json")
        self.api.write_images(images, board, [dict(cpu_id=cpu, target_id=DRAM if cpu == ARM else RAM,
                                                  entry_pc=0, path=src)])
        result = self.api.run(board, images, ticks=4096, strict_full=True, inspect=inspect)
        self.assertEqual(result["status"], "tick_limit")
        self.assertFalse(result["trace"]["dropped"])
        return result

    def test_all_slots_from_both_masters(self):
        for cpu in (ARM, WORKER):
            with self.subTest(cpu=cpu):
                guest = Guest(worker=cpu == WORKER)
                for slot, key in enumerate(EXPECTED):
                    select(guest, BASE + STRIDE * slot)
                    if key == "segacd.asic_315_5548":
                        guest.write(0x28, 128)  # nonzero aligned source stamp
                        guest.write(0, 128)
                    if key not in ("n64.rdp", "n64.vi"):
                        guest.code.extend([0xe3e01000] + [0xe580102c]*8)  # MVN r1,#0 and 32-byte upload
                    if key == "intellivision.stic_8900":
                        guest.write(4, 7)
                    if key == "jaguar.tom_asic":
                        guest.write(8, 12)  # copy source
                    if key == "n64.rdp":
                        guest.write(4, 0xf80107c1)  # alternating red/green pattern for VI
                    guest.write(0x20, 1)
                    read_row(guest, 32 * slot)
                result = self.execute(LOCK, guest, [(DRAM, 0x3000, 32 * len(EXPECTED)), (VDP1, 0, 32)], cpu)
                rows, dma = result["inspections"]
                self.assertEqual(dma["bytes"], "ff"*32)
                raw = bytes.fromhex(rows["bytes"])
                for slot, (key, value) in enumerate(EXPECTED.items()):
                    words = value * 4 if isinstance(value, tuple) else (value,) * 8
                    self.assertEqual(struct.unpack_from("<8I", raw, 32*slot), words, key)
                    stats = result["devices"][key]
                    self.assertEqual((stats["commands"], stats["result_reads"]), (1, 8), key)
                    self.assertEqual(stats["dma_bytes"] if key == "saturn.scu" else stats["output_samples"],
                                     32 if key == "saturn.scu" else 8, key)

    def test_subset(self):
        board = self.work / "subset.bhm"
        summary = self.api.write_machine(board, LOCK, [ARM, DMG], boot_cpu=ARM)["summary"]
        self.assertIn(VRAM, summary["supported_instance_ids"])
        self.assertNotIn("gbc.ppu_cgb", summary["supported_instance_ids"])
        guest = Guest()
        select(guest, BASE + STRIDE * 5)
        guest.write(0x2c, 0x3355)  # low and high bitplanes
        guest.write(0x20, 1)
        read_row(guest, 0)
        result = self.execute(board, guest, [(DRAM, 0x3000, 32), (VRAM, 0, 4)])
        row, tile = result["inspections"]
        self.assertEqual(bytes.fromhex(row["bytes"]), struct.pack("<8I", 0, 1, 2, 3, 0, 1, 2, 3))
        self.assertEqual(tile["bytes"], "55330000")

    def test_bad_local_extent(self):
        guest = Guest()
        select(guest, BASE + STRIDE * 5)
        guest.write(0x28, 8192)  # first byte beyond the DMG bank
        with self.assertRaises(BoardError) as caught:
            self.execute(LOCK, guest)
        report = caught.exception.report
        self.assertEqual(report["status"], "bus_fault")
        self.assertEqual(report["fault"]["device"], DMG)
        self.assertEqual(report["devices"][DMG]["commands"], 0)


if __name__ == "__main__":
    unittest.main()
