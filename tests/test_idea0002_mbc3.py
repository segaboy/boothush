"""Guest-only banking and deterministic MBC3 clock checks on the v6 board."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ports" / "quake-idea0002"))
from guest_asm import AsmGb

LOCK = ROOT / "boards" / "idea0002-full-v6.lock.json"
CPU = "gameboy.cpu_lr35902"
ROM = "gameboy.mbc3_rom_128k"
RAM = "gameboy.mbc3_ram_32k"
WRAM = "gameboy.wram_8k"


def mbc3_guest():
    gb = AsmGb()
    # HL points at the WRAM output independent of cartridge mappings.
    gb.emit([0x21, 0x00, 0xd0])

    def write(address, value):
        gb.ld_a_imm(value)
        gb.ld_mem_a(address)

    def record(address):
        gb.ld_a_mem(address)
        gb.emit([0x22])  # LD (HL+),A

    def rtc(register, value):
        write(0x4000, register)
        write(0xa000, value)

    def latch():
        write(0x6000, 0)
        write(0x6000, 1)

    def sample(register):
        write(0x4000, register)
        record(0xa000)

    def wait(tag, batches=5):
        # 256 * 256 inner iterations per batch, about 0.251 modeled seconds.
        # The guest burns its own CPU cycles. No host clock or fast-forward.
        gb.emit([0x06, batches])
        gb.label(tag + "_outer")
        gb.emit([0x0e, 0])  # LD C,0
        gb.label(tag + "_mid")
        gb.emit([0x16, 0])  # LD D,0
        gb.label(tag + "_inner")
        gb.emit([0x15])  # DEC D
        gb.jr_nz(tag + "_inner")
        gb.emit([0x0d])  # DEC C
        gb.jr_nz(tag + "_mid")
        gb.emit([0x05])  # DEC B
        gb.jr_nz(tag + "_outer")

    record(0x0123)
    record(0x4123)
    write(0x2000, 7)
    record(0x4123)
    write(0xa000, 0xff)  # Disabled write cannot reach SRAM.
    record(0xa000)
    write(0x0000, 0x0a)
    record(0xa000)
    gb.ld_a_mem(0x4123)
    gb.ld_mem_a(0xa000)  # Copy bank 7 marker into SRAM bank 0.
    write(0x2000, 0x88)  # Bank 8 mirrors bank 0 on the 128 KiB cartridge.
    record(0x4123)
    write(0x2000, 0x80)  # Register zero aliases bank 1.
    record(0x4123)
    for bank in (1, 2):
        write(0x4000, bank)
        write(0xa000, bank * 0x11)
        record(0xa000)
    write(0x4000, 3)
    write(0xa000, 0x33)
    write(0xbfff, 0x99)
    record(0xa000)
    record(0xbfff)
    write(0x4000, 0)
    record(0xa000)
    write(0x4000, 4)     # Neither an SRAM bank nor a clock register.
    write(0xa000, 0xaa)
    record(0xa000)

    rtc(12, 0x41)  # Stop at day 511, 23:59:59.
    rtc(11, 255)
    rtc(10, 23)
    rtc(9, 59)
    rtc(8, 59)
    rtc(8, 60)  # Model rejects out-of-range unit values.
    rtc(9, 60)
    rtc(10, 24)
    wait("halted")
    latch()
    for reg in range(8, 13):
        sample(reg)
    rtc(12, 1)  # Resume, preserve upper day bit.
    wait("running")
    sample(8)  # No new edge, snapshot is still at 59 seconds.
    write(0x6000, 1)
    sample(8)
    latch()
    for reg in range(8, 13):
        sample(reg)
    # 1.26 + 0.75 seconds. The clock must retain subsecond time across latches.
    wait("carry", batches=3)
    latch()
    sample(8)
    sample(12)
    rtc(12, 0)  # Explicit clear of sticky carry.
    latch()
    sample(12)
    write(0x0000, 0)
    record(0xa000)
    gb.emit([0x76])  # HALT
    return gb.link()


class Mbc3Tests(unittest.TestCase):
    def test_execution_from_switched_rom_bank(self):
        rom = bytearray(0x20000)
        # LD A,7 / LD ($2000),A / JP $4000 from the fixed bank.
        rom[0x100:0x108] = bytes.fromhex("3e07 ea0020 c30040")
        for bank in (3, 7):
            offset = bank * 0x4000
            # LD A,marker / LD ($c000),A / HALT in the chosen bank.
            rom[offset:offset + 6] = bytes([0x3e, bank * 0x11, 0xea, 0, 0xc0, 0x76])
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as td:
            base = Path(td)
            (base / "guest.bin").write_bytes(rom)
            (base / "images.json").write_text(json.dumps({
                "schema_version": "boothush.guest_images.v1",
                "board_lock_sha256": json.loads(LOCK.read_text(encoding="utf-8"))["lock_sha256"],
                "images": [{"target_id": ROM, "path": "guest.bin", "offset": 0,
                            "cpu_id": CPU, "entry_pc": 0x100, "init_sp": 0xdff0}],
            }), encoding="utf-8")
            cmd = [os.environ["BOOTHUSH_EXE"], "--machine", "custom", "--board", str(LOCK),
                   "--images", str(base / "images.json"), "--ticks", "16", "--timeout-ms", "5000",
                   "--inspect-bank", f"{WRAM}:0:1", "--inspect-bank", f"{ROM}:0x2000:1"]
            for bank, args in ((7, []), (3, ["--overlay", f"{ROM}:0x101:03"])):
                with self.subTest(bank=bank):
                    proc = subprocess.run(cmd + args, capture_output=True, text=True, timeout=10,
                                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
                    self.assertEqual(proc.returncode, 0, (proc.stdout + proc.stderr)[:1000])
                    result = json.loads(proc.stdout)
                    self.assertEqual(result["status"], "tick_limit")
                    self.assertEqual(result["masters"][CPU]["instructions"], 6)
                    cart = result["devices"]["gameboy.addon_mbc3"]
                    self.assertEqual((cart["rom_bank"], cart["rom_reads"], cart["control_writes"]),
                                     (bank, 14, 1))
                    self.assertEqual([s["bytes"] for s in result["inspections"]], [str(bank) * 2, "00"])
            self.assertEqual((base / "guest.bin").read_bytes(), rom)

    def test_mapper_clock_rollover_and_rom_overlay(self):
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as td:
            base = Path(td)
            (base / "guest.bin").write_bytes(mbc3_guest())
            rom = b"".join(bytes([i + 0x40]) * 0x4000 for i in range(8))
            (base / "rom.bin").write_bytes(rom)
            (base / "images.json").write_text(json.dumps({
                "schema_version": "boothush.guest_images.v1",
                "board_lock_sha256": json.loads(LOCK.read_text(encoding="utf-8"))["lock_sha256"],
                "images": [
                    {"target_id": ROM, "path": "rom.bin", "offset": 0},
                    {"target_id": WRAM, "path": "guest.bin", "offset": 0,
                     "cpu_id": CPU, "entry_pc": 0xc000, "init_sp": 0xdff0},
                ]}), encoding="utf-8")
            expected = bytes.fromhex("404147ff0040411122339947ff 3b3b17ff41 3b3b 0000000080 0180 00ff")
            cmd = [os.environ["BOOTHUSH_EXE"], "--machine", "custom", "--board", str(LOCK),
                   "--images", str(base / "images.json"), "--ticks", "1765000", "--timeout-ms", "10000",
                   "--inspect-bank", f"{WRAM}:0x1000:{len(expected)}", "--inspect-bank", f"{RAM}:0:1",
                   "--inspect-bank", f"{RAM}:0x2000:1", "--inspect-bank", f"{RAM}:0x4000:1",
                   "--inspect-bank", f"{RAM}:0x6000:1", "--inspect-bank", f"{RAM}:0x7fff:1"]

            def run(*args):
                proc = subprocess.run(cmd + list(args), capture_output=True, text=True, timeout=15,
                                      creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
                self.assertEqual(proc.returncode, 0, (proc.stdout + proc.stderr)[:1000])
                result = json.loads(proc.stdout)
                self.assertEqual(result["status"], "tick_limit")
                self.assertEqual(result["trace"]["dropped"], 0)
                self.assertEqual(list(result["masters"]), [CPU])
                self.assertGreater(result["masters"][CPU]["guest_time_ns"], 3_000_000_000)
                cart = result["devices"]["gameboy.addon_mbc3"]
                for name, count in (("rom_reads", 6), ("ram_reads", 6), ("ram_writes", 5),
                                    ("rtc_reads", 15), ("rtc_writes", 7), ("latches", 4),
                                    ("invalid_writes", 3), ("control_writes", 44),
                                    ("blocked_reads", 3), ("blocked_writes", 2)):
                    self.assertEqual(cart[name], count, name)
                return result

            baseline = run()
            self.assertEqual(baseline, run())
            self.assertEqual([s["bytes"] for s in baseline["inspections"]],
                             [expected.hex(), "47", "11", "22", "33", "99"])
            intervention = run("--overlay", f"{ROM}:0x1c123:85")
            changed = bytearray(expected)
            changed[2] = changed[11] = 0x85
            self.assertEqual([s["bytes"] for s in intervention["inspections"]],
                             [changed.hex(), "85", "11", "22", "33", "99"])
            self.assertEqual((base / "rom.bin").read_bytes(), rom)
