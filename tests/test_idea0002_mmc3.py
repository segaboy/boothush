"""Exercise a TKROM cartridge via a 68000 guest in the custom board profile."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

sys.path.insert(0, str(ROOT / "ports" / "quake-idea0002"))
from guest_asm import Asm68k

LOCK = ROOT / "boards" / "idea0002-full-v6.lock.json"
BASE = 0x460000
DEVICE = "nes.addon_mmc3"
PRG = "nes.mmc3_prg_rom_256k"
CHR = "nes.mmc3_chr_rom_128k"
RAM = "nes.mmc3_prg_ram_8k"
CIRAM = "nes.vram_2k"


class Mmc3Tests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.asm = Asm68k()
        self.asm.reset_vectors(0x10FFFC, "start")
        self.asm.label("start")
        self.pos = 0

    def write(self, address, value):
        self.asm.move_b_imm_abs(value, BASE + address)

    def observe(self, *addresses):
        for addr in addresses:
            self.asm.move_b_abs_dn(BASE + addr, 0)
            self.asm.move_b_dn_abs(0, 0x100000 + self.pos)
            self.pos += 1

    def build(self):
        self.asm.label("done")
        self.asm.bcc("bra", "done")
        # Original, address-identifying data, no commercial ROM or NES firmware.
        prg = b"".join(bytes([n]) * 8192 for n in range(32))
        chr_data = b"".join(bytes([0x80 + n]) * 1024 for n in range(128))
        lock = json.loads(LOCK.read_text(encoding="utf-8"))
        images = []
        for bank, data in (("genesis.boot_rom_128k", self.asm.link()), (PRG, prg), (CHR, chr_data)):
            path = self.root / (bank + ".bin")
            path.write_bytes(data)
            images.append({"target_id": bank, "path": path.name, "offset": 0,
                           "sha256": hashlib.sha256(data).hexdigest()})
        self.manifest = self.root / "images.json"
        self.manifest.write_text(json.dumps({"schema_version": "boothush.guest_images.v1",
                                             "board_lock_sha256": lock["lock_sha256"],
                                             "images": images}), encoding="utf-8")

    def run_board(self, name, *extra, expected=0):
        rc, out, err = run_bh("--machine", "custom", "--board", LOCK, "--images", self.manifest,
                              "--ticks", 2000, "--timeout-ms", 5000, "--evidence", self.root / name,
                              "--inspect-bank", f"genesis.work_ram_64k:0:{max(1, self.pos)}", *extra)
        self.assertEqual(rc, expected, out + err)
        result = json.loads(out)
        self.assertEqual(result["trace"]["dropped"], 0)
        if not expected:
            self.assertEqual(result["status"], "tick_limit")
        return result

    def test_prg_chr_modes_mirrored_registers_and_read_only_rom(self):
        # Both even and odd registers decode throughout each 8 KiB range.
        for index, value in enumerate((5, 11, 3, 9, 21, 0xFE, 0xE9, 0xF0)):
            self.write(0x9FFE, index)
            self.write(0x9FFF, value)
        self.write(0x0001, 0xEE)
        for mode in (0, 0xC0):
            self.write(0x8000, mode)
            self.observe(0x8000, 0x9FFF, 0xA000, 0xBFFF, 0xC000, 0xDFFF, 0xE000, 0xFFFF)
            self.observe(0x0001, 0x07FF, 0x0800, 0x0FFF, 0x1001, 0x17FF, 0x1800, 0x1FFF)
        self.build()
        first = self.run_board("first")
        self.assertEqual(first, self.run_board("repeat"))
        self.assertEqual(first["devices"][DEVICE]["bank_writes"], 8)
        self.assertEqual(first["devices"][DEVICE]["control_writes"], 18)
        self.assertEqual(first["devices"][DEVICE]["blocked_writes"], 1)
        for bank in (PRG, CHR):
            self.assertEqual(first["memory_banks"][bank]["reads"], 16)
            self.assertEqual(first["memory_banks"][bank]["writes"], 0)
        data = bytes.fromhex(first["inspections"][0]["bytes"])
        self.assertEqual(data, bytes.fromhex("090910101e1e1f1f 84858a8b838995fe "
                                             "1e1e101009091f1f 838995fe84858a8b"))
        changed = self.run_board("changed", "--overlay", f"{PRG}:0x12000:7a")
        obs = bytes.fromhex(changed["inspections"][0]["bytes"])
        self.assertEqual(obs, bytes([0x7A]) + data[1:20] + bytes([0x7A]) + data[21:])
        self.assertNotEqual(first["artifacts"]["trace_sha256"], changed["artifacts"]["trace_sha256"])

    def test_mirroring_and_ram_permissions(self):
        self.write(0xA000, 0)
        self.write(0x2001, 0x55)
        self.write(0x2401, 0xA6)
        self.observe(0x2001, 0x2401, 0x2801, 0x2C01)
        self.write(0xBFFE, 1)
        self.observe(0x2001, 0x2401, 0x2801, 0x2C01)
        self.write(0xBFFF, 0x80)
        self.write(0x6000, 0x34)
        self.write(0x7FFF, 0x78)
        self.write(0xA001, 0xC0)
        self.write(0x6000, 0x88)
        self.observe(0x6000, 0x7FFF)
        self.write(0xA001, 0)
        self.write(0x7FFF, 0x99)
        self.observe(0x6000, 0x7FFF)
        self.write(0xA001, 0x80)
        self.observe(0x6000, 0x7FFF)
        self.build()
        result = self.run_board("permissions")
        self.assertEqual(result["inspections"][0]["bytes"], "55a655a65555a6a63478ffff3478")
        stats = result["memory_banks"]
        self.assertEqual((stats[RAM]["reads"], stats[RAM]["writes"]), (4, 2))
        self.assertEqual(stats[RAM]["high_water_written_offset"], 8192)
        self.assertEqual((stats[CIRAM]["reads"], stats[CIRAM]["writes"]), (8, 2))
        self.assertEqual(result["devices"][DEVICE]["blocked_reads"], 2)
        self.assertEqual(result["devices"][DEVICE]["blocked_writes"], 2)

    def test_latch_reload_acknowledge_and_zero_reload(self):
        def clock():
            self.asm.move_b_abs_dn(BASE + 0x2000, 0)
            self.asm.move_b_abs_dn(BASE + 0x1000, 0)
            self.asm.move_b_abs_dn(BASE + 0x1001, 0)  # sustained high
            self.observe(0x4001, 0x4000)

        self.write(0xC000, 2)
        self.write(0xC001, 0)
        self.write(0xE001, 0)
        clock()                         # reload 2
        self.write(0xC000, 7)
        clock()                         # decrement to 1, no immediate load of 7
        self.write(0xDFFF, 0)
        clock()                         # force reload 7 over a nonzero counter
        self.write(0xC000, 1)
        self.write(0xC001, 0)
        clock()
        clock()                         # assert at zero
        clock()                         # still asserted after automatic reload
        self.write(0xFFFE, 0)
        self.observe(0x4000)
        clock()                         # counter still runs with IRQ disabled
        self.write(0xC000, 0)
        self.write(0xFFFF, 0)
        clock()                         # Sharp variant asserts on reload of zero
        self.write(0xE000, 0)
        self.observe(0x4000)
        self.build()
        result = self.run_board("irq")
        self.assertEqual(result, self.run_board("irq-repeat"))
        self.assertEqual(result["inspections"][0]["bytes"],
                         "0200" "0100" "0700" "0100" "0001" "0101" "00" "0000" "0001" "00")
        stats = result["devices"][DEVICE]
        self.assertEqual((stats["a12_clocks"], stats["a12_rejected"]), (8, 0))
        self.assertEqual((stats["irq_assertions"], stats["irq_acks"]), (2, 2))
        self.assertFalse(stats["irq_pending"])
        self.assertEqual(stats["irq_counter"], 0)

    def test_short_low_pulses_do_not_clock_the_counter(self):
        a = self.asm
        a.movea_l_imm(BASE, 0)
        a.movea_l_imm(BASE + 0x1000, 1)
        self.write(0xC000, 0xFF)
        a.move_b_ind_dn(1, 0)
        for delay in (0, 1, 2, 0, 1, 2, 0, 1, 2):
            a.move_b_ind_dn(0, 0)
            for _ in range(delay):
                a.nop()
            a.move_b_ind_dn(1, 0)
        self.observe(0x4001)
        self.build()
        result = self.run_board("edges")
        rows = [json.loads(s) for s in (self.root / "edges" / "trace.jsonl").read_text().splitlines()]
        transitions = [r for r in rows if r["device"] == DEVICE and r["address"] in (BASE, BASE + 0x1000)]
        self.assertEqual(len(transitions), 19)
        # Verify low durations against the actual bus timestamps, including
        # the guest's NOPs and wait cycles, independently of the counter state.
        falls = [r["time_ns"] * 1789773 // 1000000000 for r in transitions]
        durations = [b - a for a, b in zip(falls[1::2], falls[2::2])]
        self.assertTrue({2, 3}.issubset(durations), durations)
        rejected = sum(t < 3 for t in durations)
        stats = result["devices"][DEVICE]
        self.assertEqual(stats["a12_rejected"], rejected)
        self.assertEqual(stats["a12_clocks"], 10 - rejected)
        self.assertEqual(int(result["inspections"][0]["bytes"], 16), 255 - (9 - rejected))

    def test_invalid_address_width_and_read_only_status(self):
        for address, word, fault in ((0x3000, False, "unmapped_device_register"),
                                     (0x4000, False, "unmapped_device_register"),
                                     (0x8000, True, "illegal_access_width")):
            with self.subTest(address=address):
                self.asm = Asm68k()
                self.asm.reset_vectors(0x10FFFC, "start")
                self.asm.label("start")
                if word:
                    self.asm.move_w_imm_abs(0x0203, BASE + address)
                else:
                    self.write(address, 0x01)
                self.build()
                result = self.run_board(f"bad-{address}", expected=1)
                self.assertEqual(result["fault"]["device"], DEVICE)
                self.assertEqual(result["fault"]["code"], fault)
                self.assertEqual(result["fault"]["address"], BASE + address)
