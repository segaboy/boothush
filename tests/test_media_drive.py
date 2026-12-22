"""Exercise the v20 media drive and save commits with real ARM60 guests, headlessly."""
import ctypes
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from test_32x_vdp import select
from tideworks_gpu import ARM, DRAM, Guest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BoardError, BootHush

OLD = ROOT / "boards/idea0002-full-v19.lock.json"
LOCK = ROOT / "boards/idea0002-full-v20.lock.json"
ALL = ROOT / "boards/all-chips-v20.bhm"
PIN = "d57fa3e05e59c3c793f5e28130036bae27183f8d9fb21bc360ae2413d0e957b3"
DRIVE, BASE, SECTOR = "board.media_drive", 0x1A000000, 2048
STATUS, ERROR, SECTORS, LBA, COUNT, TARGET, OFFSET, COMMAND, COMPLETED = range(4, 40, 4)
READ, COMMIT, CANCEL = 1, 2, 3
DONE, FAILED, DISC, SAVE = 2, 4, 8, 16
SAVE_AREA = (DRAM, 0x4000, 64)

# Independent of the generator. A reorder changes the guest ABI.
TARGETS = (
    "3do.dram_2m", "3do.vram_1m", "dreamcast.main_ram_16m", "dreamcast.vram_8m",
    "dreamcast.audio_ram_2m", "ps1.main_ram_2m", "ps1.vram_1m", "ps1.spu_ram_512k",
    "saturn.work_ram_low_1m", "saturn.work_ram_high_1m", "saturn.vdp1_vram_512k",
    "saturn.vdp2_vram_512k", "saturn.addon_ram_cart_4m", "n64.rdram_4m",
    "n64.addon_expansion_rdram_4m", "jaguar.dram_2m",
)


def sector(index):
    return hashlib.sha256(struct.pack("<I", index)).digest() * 64


class Program(Guest):
    """Drive commands, with status words recorded from DRAM+0x3000."""
    def __init__(self):
        super().__init__()
        self.slot = 0
        select(self, BASE)

    def record(self, register):
        self.code.extend((0xe5901000 | register, 0xe5821000 | self.slot))  # LDR r1 / STR r1,[r2]
        self.slot += 4

    def settle(self):
        # LDR r1,[r0,#STATUS] / TST r1,#1 / BNE. Then record the outcome.
        self.code.extend((0xe5901000 | STATUS, 0xe3110001, 0x1afffffc))
        for register in (STATUS, ERROR, COMPLETED):
            self.record(register)

    def start(self, lba, count, target, offset):
        self.write(LBA, lba)
        self.write(COUNT, count)
        self.write(TARGET, target)
        self.write(OFFSET, offset)
        self.write(COMMAND, READ)

    def clock(self):
        # LDR r3,=timer / LDR r1,[r3] / STR r1,[r2,#slot]
        self.pool.append((len(self.code), 0x05000004))
        self.code.extend((0xe59f3000, 0xe5931000, 0xe5821000 | self.slot))
        self.slot += 4

    def store(self, offset, value):
        self.pool.append((len(self.code), value))
        self.code.extend((0xe59f1000, 0xe5821000 | offset))  # LDR r1,=value / STR r1,[r2]


class MediaDrive(unittest.TestCase):
    def setUp(self):
        self.api = BootHush(os.environ["BOOTHUSH_EXE"])
        temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)
        self.disc = self.work / "disc.bin"
        self.disc.write_bytes(b"".join(map(sector, range(64))))

    def images(self, guest, *, media=True, save=None, machine=ALL):
        code = self.work / "probe.arm"
        code.write_bytes(guest.image())
        manifest = self.work / "images.json"
        manifest.unlink(missing_ok=True)
        self.api.write_images(manifest, machine, [dict(cpu_id=ARM, target_id=DRAM, path=code, entry_pc=0)],
                              media=self.disc if media else None, save=save)
        return manifest

    def execute(self, guest, inspect=(), *, until_us=60000, save_file=None, **options):
        manifest = self.images(guest, **options)
        report = self.api.run(ALL, manifest, ticks=5_000_000, until_us=until_us, timeout_ms=30000,
                              inspect=[(DRAM, 0x3000, max(4, guest.slot)), *inspect], save_file=save_file)
        self.assertEqual(report["status"], "guest_time_limit", report)
        words, *banks = (bytes.fromhex(x["bytes"]) for x in report["inspections"])
        return report, struct.unpack(f"<{len(words)//4}I", words), banks

    def test_board(self):
        subprocess.run([sys.executable, "-B", ROOT / "scripts/generate_idea0002_v20.py",
                        "--boothush", self.api.executable, "--check"], check=True, timeout=45,
                       stdout=subprocess.DEVNULL, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        old, new = (json.loads(path.read_bytes()) for path in (OLD, LOCK))
        self.assertEqual(new["lock_sha256"], PIN)
        self.assertEqual(new["guest_abi"], dict(
            old["guest_abi"], version=20, media_base=BASE, media_sector_bytes=SECTOR, media_seek_ns=8000000,
            media_sector_ns=250000, media_save_ns=10000000, media_targets=list(TARGETS)))
        self.assertEqual([i for i in new["instances"] if i["instance_id"] != DRIVE], old["instances"])
        self.assertEqual(new["address_maps"][:-1], old["address_maps"])
        self.assertEqual(new["routes"][:-17], old["routes"])
        ledger = json.loads((ROOT / "boards/idea0002-full-v20.ledger.json").read_bytes())
        self.assertEqual({row["evidence_status"] for row in ledger["rows"]}, {"registered"})
        summary = self.api.validate(ALL)["summary"]
        self.assertTrue(summary["full_board_runnable"])
        self.assertEqual(len(set(summary["supported_instance_ids"])), 255)

    def test_miswired_drive_is_rejected(self):
        def route(lock):
            lock["routes"].pop()

        def order(lock):
            lock["guest_abi"]["media_targets"].reverse()

        def timing(lock):
            lock["guest_abi"]["media_sector_ns"] = 1

        def window(lock):
            lock["address_maps"][-1]["size"] = 128

        def version(lock):
            lock["guest_abi"]["version"] = 19

        for change in (route, order, timing, window, version):
            with self.subTest(change=change.__name__):
                lock = json.loads(LOCK.read_bytes())
                change(lock)
                lock.pop("lock_sha256")
                canonical = json.dumps(lock, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
                lock["lock_sha256"] = hashlib.sha256(canonical.encode()).hexdigest()
                path = self.work / f"{change.__name__}.lock.json"
                path.write_text(json.dumps(lock), encoding="utf-8")
                with self.assertRaises(BoardError) as error:
                    self.api.validate(path)
                self.assertEqual(error.exception.report["error_code"], "invalid_media_drive")

    def test_read_every_target(self):
        guest = Program()
        guest.record(0)
        guest.record(SECTORS)
        for i in range(len(TARGETS)):
            guest.start(i, 2, i, 0x8000 + 4*i)
            guest.settle()
        report, words, banks = self.execute(
            guest, [(name, 0x8000 + 4*i, 2*SECTOR) for i, name in enumerate(TARGETS)], until_us=200000)
        self.assertEqual(words[:2], (0x31444D42, 64))
        self.assertEqual(words[2:], (DONE | DISC, 0, 2) * len(TARGETS))
        for i, data in enumerate(banks):
            self.assertEqual(data, sector(i) + sector(i + 1), TARGETS[i])
        drive = report["devices"][DRIVE]
        self.assertEqual((drive["reads"], drive["sectors_read"], drive["failures"]), (16, 32, 0))
        self.assertEqual(drive["sha256"], hashlib.sha256(self.disc.read_bytes()).hexdigest())

    def test_transfer_takes_board_time(self):
        guest = Program()
        guest.start(8, 8, 2, 0)  # seek
        guest.clock()
        guest.settle()
        guest.clock()
        guest.start(16, 4, 2, 0x4000)  # sequential, no seek
        guest.settle()
        guest.clock()
        words = self.execute(guest)[1]
        self.assertAlmostEqual(words[4] - words[0], 8000 + 8*250, delta=20)
        self.assertAlmostEqual(words[8] - words[4], 4*250, delta=20)

    def test_partial_progress_and_cancel(self):
        def busy(until_us):
            guest = Program()
            guest.start(0, 32, 2, 0)
            return self.execute(guest, [("dreamcast.main_ram_16m", SECTOR, 2*SECTOR)], until_us=until_us)[2][0]

        # Sector 0 has no seek. Each arrives whole, at its own deadline.
        self.assertEqual(busy(200), bytes(2*SECTOR))
        self.assertEqual(busy(600), sector(1) + bytes(SECTOR))
        guest = Program()
        guest.start(0, 32, 2, 0)
        guest.write(COMMAND, CANCEL)
        guest.settle()
        guest.start(0, 1, 2, 0)
        guest.settle()
        words = self.execute(guest)[1]
        self.assertEqual(words, (FAILED | DISC, 7, 0, DONE | DISC, 0, 1))

    def test_guest_errors(self):
        guest = Program()
        for request in ((64, 1, 0, 0), (63, 2, 0, 0), (0, 0, 0, 0), (0xffffffff, 2, 0, 0),
                        (0, 1, 16, 0), (0, 1, 0, 2*1024*1024 - 2047), (0, 0x200000, 0, 0)):
            guest.start(*request)
            guest.settle()
        words = self.execute(guest)[1]
        self.assertEqual(words[1::3], (2, 2, 2, 2, 3, 3, 2))
        self.assertEqual(set(words[0::3]), {FAILED | DISC})
        guest = Program()
        guest.start(0, 1, 0, 0x8000)
        guest.settle()
        self.assertEqual(self.execute(guest, media=False)[1], (FAILED, 1, 0))

    def test_busy_registers_fault(self):
        guest = Program()
        guest.start(0, 4, 2, 0)
        guest.write(LBA, 1)
        with self.assertRaises(BoardError) as error:
            self.execute(guest)
        self.assertEqual(error.exception.report["fault"]["code"], "invalid_register_access")

    def test_media_must_match_manifest(self):
        manifest = self.images(Program())
        good = self.disc.read_bytes()
        for data in (good[:-1], good[:-1] + b"?", b""):
            self.disc.write_bytes(data)
            with self.assertRaises(BoardError) as error:
                self.api.run(ALL, manifest, ticks=1000)
            self.assertEqual(error.exception.report["error_code"], "image_load_error")
        with self.assertRaises(BoardError):
            self.disc.write_bytes(good)
            self.api.run(OLD, self.images(Program(), machine=OLD), ticks=1000)

    def commit(self, value):
        guest = Program()
        guest.code.extend((0xe5921000 | 0xffc, 0xe5821000 | guest.slot))  # keep an unrelated word
        guest.slot += 4
        guest.pool.append((len(guest.code), 0x4000))
        guest.code.extend((0xe59f4000, 0xe5941000, 0xe5821000 | guest.slot))  # old save word
        guest.slot += 4
        guest.pool.append((len(guest.code), value))
        guest.code.extend((0xe59f1000, 0xe5841000))
        guest.write(COMMAND, COMMIT)
        guest.settle()
        return guest

    def test_guest_commits_save(self):
        save = self.work / "game.sav"
        first = self.execute(self.commit(0x11223344), save=SAVE_AREA, save_file=save)
        self.assertEqual(first[1][1:4], (0, DONE | DISC | SAVE, 0))
        self.assertEqual(first[0]["devices"][DRIVE]["save_commits"], 1)
        self.assertTrue(save.read_bytes().endswith(struct.pack("<I", 0x11223344) + bytes(60)))
        second = self.execute(self.commit(0x55667788), save=SAVE_AREA, save_file=save)
        self.assertEqual(second[1][1], 0x11223344)
        # Without a host file the game learns that nothing can be kept.
        self.assertEqual(self.execute(self.commit(1), save=SAVE_AREA)[1][1:4], (0, FAILED | DISC, 5))

    def test_commit_survives_a_later_fault(self):
        save = self.work / "game.sav"
        guest = self.commit(0x0badcafe)
        select(guest, 0x1F000000)
        guest.code.append(0xe5901000)
        with self.assertRaises(BoardError):
            self.execute(guest, save=SAVE_AREA, save_file=save)
        self.assertIn(struct.pack("<I", 0x0badcafe), save.read_bytes())

    def test_library_mounts_save(self):
        name = "boothush_board.dll" if os.name == "nt" else "libboothush_board.so"
        path = Path(os.environ.get("BOOTHUSH_BOARD_LIBRARY") or self.api.executable.parent / name)
        if not path.is_file():
            self.skipTest("board library not built")
        lib = ctypes.CDLL(str(path.resolve()))
        lib.bh_board_open.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_void_p),
                                      ctypes.c_char_p, ctypes.c_size_t]
        lib.bh_board_close.argtypes = [ctypes.c_void_p]
        lib.bh_board_close.restype = None
        lib.bh_board_mount_save.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        lib.bh_board_commit_save.argtypes = [ctypes.c_void_p]
        lib.bh_board_run_until.argtypes = [ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64, ctypes.c_uint32]
        manifest = self.images(self.commit(0x01020304), save=SAVE_AREA)
        save = self.work / "s\u00e5ve.sav"
        error, handle = ctypes.create_string_buffer(512), ctypes.c_void_p()
        self.assertEqual(lib.bh_board_open(str(ALL).encode(), str(manifest).encode(), ctypes.byref(handle),
                                           error, len(error)), 0, error.value)
        try:
            self.assertNotEqual(lib.bh_board_commit_save(handle), 0)
            self.assertEqual(lib.bh_board_mount_save(handle, str(save).encode()), 0)
            self.assertNotEqual(lib.bh_board_mount_save(handle, str(save).encode()), 0)
            for step in range(1, 31):
                self.assertEqual(lib.bh_board_run_until(handle, step * 1000, 1_000_000, 10000), 0)
            self.assertIn(b"\4\3\2\1", save.read_bytes())
            self.assertEqual(lib.bh_board_commit_save(handle), 0)
            save.write_bytes(save.read_bytes()[:-1] + b"!")
            self.assertNotEqual(lib.bh_board_commit_save(handle), 0)
        finally:
            lib.bh_board_close(handle)

    def test_cartridge_carries_media_and_save(self):
        guest = self.commit(0x31415926)
        guest.start(5, 1, 2, 0)
        guest.settle()
        manifest = self.images(guest, save=SAVE_AREA)
        cart, save = self.work / "game.bhc", self.work / "game.sav"
        info = self.api.pack_cartridge(cart, ALL, manifest, game_id="org.example.disc", title="Disc",
                                       version="1.0.0", build=1)
        self.assertIn("device:" + DRIVE, info["manifest"]["requires"])
        self.assertIn("game/disc.bin", info["manifest"]["sha256"])
        report = self.api.run_cartridge(cart, ticks=5_000_000, until_us=60000, save_file=save,
                                        inspect=[("dreamcast.main_ram_16m", 0, SECTOR)])
        self.assertEqual(report["inspections"][0]["bytes"], sector(5).hex())
        self.assertIn(struct.pack("<I", 0x31415926), save.read_bytes())


if __name__ == "__main__":
    unittest.main()
