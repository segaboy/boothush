"""Check v19 lock preservation and exercise ARM60 byte windows headlessly."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from test_32x_vdp import select
from tideworks_gpu import ARM, DRAM, Guest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BoardError, BootHush

OLD = ROOT / "boards/raster-v18/idea0002-full-v18.lock.json"
LOCK = ROOT / "boards/idea0002-full-v19.lock.json"
ALL = ROOT / "boards/all-chips-v19.bhm"
PIN = "cede2a10eb89029444576d3810c07b36f9e513cb8bd707bdae4d1ea8fed1a7cc"
AUX, HISTORY, STRIDE = 0x18000000, 0x19000000, 0x1000

# Independent of the generator. A channel reorder changes the guest ABI.
REGISTERS = (
    ("gameboy.addon_mbc3", 0x00000, 65536, [1]),
    ("gameboy.addon_mbc7", 0x10000, 65536, [1]),
    ("nes.addon_mmc3", 0x20000, 65536, [1]),
    ("snes.addon_obc1", 0x30000, 8192, [1]),
    ("snes.addon_dsp2", 0x32000, 2, [1]),
    ("snes.addon_srtc", 0x32010, 2, [1]),
    ("snes.addon_sdd1", 0x32100, 64, [4]),
    ("genesis.vdp_315_5313", 0x40000, 16, [2, 4]),
    ("atari2600.tia_co10444", 0x40100, 128, [1]),
    ("atari2600.riot_6532", 0x40200, 32, [1]),
)
SARA = "atari2600.addon_sara_ram_128b"
CHANNELS = (
    "atari2600.cbs_ram_plus_256b", "atari2600.starpath_ram_6k", "colecovision.adam_ram_64k",
    "genesis.svp_dram_128k", "intellivision.ecs_ram_2k", "jaguar.jerry_local_ram_8k",
    "n64.addon_expansion_rdram_4m", "nes.fds_chr_ram_8k", "nes.fds_prg_ram_32k",
    "nes.mmc5_exram_1k", "pce.addon_arcade_ram_2m", "pce.cd_work_ram_64k",
    "pce.super_system_ram_192k", "ps1.pocketstation_sram_2k", "ps1.spu_ram_512k",
    "saturn.addon_backup_512k", "saturn.addon_ram_cart_1m", "saturn.addon_ram_cart_4m",
    "segacd.pcm_ram_64k", "snes.bs_psram_512k", "snes.bs_sram_32k",
)


def put(guest, address, value):
    select(guest, address)
    guest.code.extend((0xe3a01000 | value, 0xe5c01000))  # MOV r1,#value / STRB r1,[r0]


def record(guest, address, index):
    select(guest, address)
    # LDRB r1,[r0] / STRB r1,[r2,#index]. Guest sets r2 to DRAM+0x3000.
    guest.code.extend((0xe5d01000, 0xe5c21000 | index))


class AuxBoard(unittest.TestCase):
    def setUp(self):
        self.api = BootHush(os.environ["BOOTHUSH_EXE"])
        temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)

    def test_regenerate(self):
        subprocess.run([sys.executable, "-B", ROOT / "scripts/generate_idea0002_v19.py",
                        "--boothush", self.api.executable, "--check"], check=True, timeout=45,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        old, new = (json.loads(path.read_bytes()) for path in (OLD, LOCK))
        self.assertEqual(new["lock_sha256"], PIN)
        self.assertEqual(new["guest_abi"], dict(old["guest_abi"], version=19, aux_base=AUX,
                                               history_base=HISTORY, history_stride=STRIDE))
        for key in ("instances", "display_modes", "output_contracts"):
            self.assertEqual(new[key], old[key], key)
        self.assertEqual(new["address_maps"][:-32], old["address_maps"])
        self.assertEqual(new["routes"][:-32], old["routes"])

    def test_all_chips_resolves_exact_lock(self):
        resolved = self.work / "full.lock.json"
        self.api.resolve(ALL, resolved)
        self.assertEqual(json.loads(resolved.read_bytes()), json.loads(LOCK.read_bytes()))
        report = self.api.validate(ALL)
        self.assertEqual(report["lock_sha256"], PIN)
        summary = report["summary"]
        self.assertTrue(summary["full_board_runnable"])
        self.assertFalse(summary["unsupported_instance_ids"])
        self.assertEqual(len(set(summary["supported_instance_ids"])), 254)

    def test_arm_windows(self):
        board = json.loads(LOCK.read_bytes())
        expected = [(target, AUX + off, size, widths, "register_bus")
                    for target, off, size, widths in REGISTERS]
        expected.append((SARA, AUX + 0x40300, 128, [1], "memory_bus"))
        expected.extend((name, HISTORY + STRIDE*i, 256, [1], "memory_bus")
                        for i, name in enumerate(CHANNELS))
        for index, (target, base, size, widths, kind) in enumerate(expected, -32):
            with self.subTest(target=target):
                self.assertEqual(board["address_maps"][index], dict(
                    master_id=ARM, target_id=target, base=base, size=size, target_offset=0,
                    allowed_widths=widths, read=True, write=True, exec=False, wait_states=0))
                self.assertEqual(board["routes"][index], dict(
                    route_id=f"route.v19.{ARM}.{target}", from_id=ARM, to_id=target, kind=kind,
                    protocol="aux19_mmio", width_bits=8*max(widths), wait_states=0))

    def execute(self, guest, inspect=(), preloads=()):
        code = self.work / "probe.arm"
        code.write_bytes(guest.image())
        segments = [dict(cpu_id=ARM, target_id=DRAM, path=code, entry_pc=0)]
        for target, offset, data in preloads:
            path = self.work / (target + ".bin")
            path.write_bytes(data)
            segments.append(dict(target_id=target, offset=offset, data_only=True, path=path))
        manifest = self.work / "images.json"
        self.api.write_images(manifest, ALL, segments)
        result = self.api.run(ALL, manifest, ticks=4096, strict_full=True, inspect=inspect)
        self.assertEqual(result["status"], "tick_limit")
        self.assertFalse(result["trace"]["dropped"])
        return result

    def test_history_channels_are_independent(self):
        guest = Guest()
        windows = [(SARA, AUX + 0x40300, 127)] + [
            (name, HISTORY + STRIDE*i, 255) for i, name in enumerate(CHANNELS)]
        # Write every bank before reading any of them to detect aliasing.
        expected = bytearray()
        inspect = []
        addresses = []
        for i, (name, base, last) in enumerate(windows):
            for offset, value in ((0, 1+i), (last, 0xf0-i)):
                put(guest, base+offset, value)
                addresses.append(base+offset)
                expected.append(value)
                inspect.append((name, offset, 1))
        for i, address in enumerate(addresses):
            record(guest, address, i)
        result = self.execute(guest, [(DRAM, 0x3000, len(expected)), *inspect])
        readback, *banks = result["inspections"]
        self.assertEqual(readback["bytes"], expected.hex())
        self.assertEqual("".join(bank["bytes"] for bank in banks), expected.hex())

    def test_cartridge_preloads(self):
        guest = Guest()
        mbc3, mbc7, mmc3 = AUX, AUX + 0x10000, AUX + 0x20000
        images = (
            ("gameboy.mbc3_rom_128k", 0x8000, b"\x31"),
            ("gameboy.mbc7_rom_1m", 0x4000, b"\x72"),
            ("board.mbc7_tilt_input", 0, b"\x34\x12\x78\x56"),
            ("nes.mmc3_prg_rom_256k", 0x2000, b"\x93"),
            ("nes.mmc3_chr_rom_128k", 0x800, b"\x94"),
        )
        put(guest, mbc3 + 0x2000, 2)
        put(guest, mbc7, 0x0a)
        put(guest, mbc7 + 0x4000, 0x40)
        put(guest, mbc7 + 0xa000, 0x55)
        put(guest, mbc7 + 0xa010, 0xaa)
        for register, page in ((6, 1), (0, 2)):
            put(guest, mmc3 + 0x8000, register)
            put(guest, mmc3 + 0x8001, page)
        reads = (mbc3 + 0x4000, mbc7 + 0x4000, mbc7 + 0xa020, mbc7 + 0xa030,
                 mbc7 + 0xa040, mbc7 + 0xa050, mmc3 + 0x8000, mmc3)
        for i, address in enumerate(reads):
            record(guest, address, i)
        result = self.execute(guest, [(DRAM, 0x3000, len(reads))], images)
        self.assertEqual(result["inspections"][0]["bytes"], "3172341278569394")
        for target, _, _ in images:
            self.assertEqual(result["memory_banks"][target]["reads"], 1, target)
        for target, *_ in REGISTERS[:3]:
            for key in ("blocked_reads", "blocked_writes"):
                self.assertEqual(result["devices"][target][key], 0, target)

    def test_word_access_to_byte_mapper_faults(self):
        guest = Guest()
        select(guest, AUX)
        guest.write(0, 0x0a)
        with self.assertRaises(BoardError) as caught:
            self.execute(guest)
        report = caught.exception.report
        self.assertEqual(report["status"], "bus_fault")
        fault = report["fault"]
        self.assertEqual((fault["code"], fault["device"], fault["address"]),
                         ("illegal_access_width", "gameboy.addon_mbc3", AUX))


if __name__ == "__main__":
    unittest.main()
