"""Pack and run original custom-board guests without opening a window."""
from base64 import b64decode
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "examples"))
import machine_guests as guests
from boothush import BoardError, BootHush


class CartridgeTests(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.api = BootHush(os.environ["BOOTHUSH_EXE"])

    def pack_guest(self, name):
        with tempfile.TemporaryDirectory(dir=self.root) as work:
            inputs = guests.generate(self.api, name, Path(work) / "images")
            path = self.root / f"{name}.bhc"
            info = self.api.pack_cartridge(
                path, inputs["board"], inputs["manifest"], game_id=f"org.example.{name}",
                title=name, version="1.0.0", build=3)
            self.assertEqual(info["lock_sha256"], inputs["lock_sha256"])
        return path

    def test_starboard_example_replays_and_rebuilds_across_paths(self):
        def example(output):
            return json.loads(subprocess.check_output(
                [sys.executable, "-B", "-E", ROOT / "examples" / "starboard.py",
                 self.api.executable, output], cwd=self.root, timeout=45))

        first = example(self.root / "first build")
        second = example(self.root / "other" / "build")
        archive = Path(first["cartridge"])
        self.assertEqual(first["sha256"], sha256(archive.read_bytes()).hexdigest())
        self.assertEqual(first["sha256"], second["sha256"])
        self.assertEqual(first["console"]["name"], "Starboard")
        self.assertEqual((first["neutral_x"], first["right_x"]), (8, 15))
        self.assertEqual(first["published_frames"], 7)
        self.assertEqual(first["controls_reads"], 14)
        self.assertEqual(Path(first["frame"]).read_bytes(), Path(second["frame"]).read_bytes())
        moved = archive.rename(self.root / "installed game.bhc")
        info = self.api.verify_cartridge(moved)
        self.assertEqual(info["sha256"], first["sha256"])
        self.assertEqual(info["manifest"]["console"], first["console"])
        self.assertEqual(info["manifest"]["channel"], "dev")
        with self.api.open_cartridge(moved) as cart:
            lock, images = cart.board, cart.images
            self.assertEqual(self.api.validate(lock)["lock_sha256"], first["lock_sha256"])
            self.assertEqual(json.loads(images.read_bytes())["board_lock_sha256"], first["lock_sha256"])
        self.assertFalse(lock.exists())
        self.assertFalse(images.exists())

    def test_console_identity_and_art_are_independent_of_game_and_wiring(self):
        inputs = guests.generate(self.api, "atari-dreamcast", self.root / "game")
        # Two distinct one-pixel PNG fixtures. The game and console own separate covers.
        game, console = self.root / "game.png", self.root / "console.png"
        game.write_bytes(b64decode(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGP4//8/AAX+Av4N70a4AAAAAElFTkSuQmCC"))
        console.write_bytes(b64decode(
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGOYyWAMAAICAM0lr1+pAAAAAElFTkSuQmCC"))
        digests = set()
        for name in ("Starboard", "Starboard Deluxe"):
            path = self.root / f"{name}.bhc"
            self.api.pack_cartridge(
                path, inputs["board"], inputs["manifest"], game_id="org.example.game",
                title="Game", version="0.2.0", build=2,
                console={"id": "org.example.starboard", "name": name},
                extras={"art/cover.png": game, "console/cover.png": console})
            info = self.api.verify_cartridge(path)
            digests.add(info["sha256"])
            self.assertEqual(info["lock_sha256"], inputs["lock_sha256"])
            self.assertEqual(info["manifest"]["game_id"], "org.example.game")
            self.assertEqual(info["manifest"]["console"]["id"], "org.example.starboard")
            self.assertEqual(info["manifest"]["console"]["name"], name)
            with ZipFile(path) as z:
                self.assertEqual(z.read("art/cover.png"), game.read_bytes())
                self.assertEqual(z.read("console/cover.png"), console.read_bytes())
        self.assertEqual(len(digests), 2)

    def test_six_processors_run_after_removing_loose_images(self):
        path = self.pack_guest("mips-16bit")
        inspect = [(bank, 0x400, 2) for bank in guests.SHARED] + [(guests.RDRAM, 0x400, 1)]
        report = self.api.run_cartridge(path, ticks=50_000, inspect=inspect)
        self.assertEqual(report["status"], "tick_limit")
        self.assertEqual(len(report["masters"]), 6)
        self.assertEqual([i["bytes"] for i in report["inspections"]],
                         ["4142", "4243", "4344", "4445", "4546", "46"])

    def test_audio_chip_bindings_survive_packaging(self):
        path = self.pack_guest("nes-genesis")
        report = self.api.run_cartridge(path, ticks=50_000, evidence=self.root / "audio")
        self.assertEqual(report["status"], "tick_limit")
        self.assertFalse(report["audio"]["truncated"])
        for chip in (guests.PSG, guests.FM):
            stem = report["audio"]["stems"][chip]
            self.assertEqual(stem["clock_master_id"], "nes.cpu_2a03")
            self.assertGreater(stem["nonzero_samples"], 100)
        self.assertGreater(report["audio"]["mix"]["nonzero_samples"], 100)

    def test_stale_guest_payload_is_rejected_before_publishing(self):
        source = self.root / "game"
        inputs = guests.generate(self.api, "atari-dreamcast", source)
        (source / (guests.SDRAM + ".bin")).write_bytes(b"changed after binding")
        archive = self.root / "stale.bhc"
        with self.assertRaises((BoardError, ValueError)):
            self.api.pack_cartridge(archive, inputs["board"], inputs["manifest"],
                                    game_id="org.example.stale", title="Stale", version="1.0.0", build=1)
        self.assertFalse(archive.exists())

    @unittest.skipUnless(os.environ.get("BOOTHUSH_BOARD_LIBRARY"), "set BOOTHUSH_BOARD_LIBRARY for C ABI")
    def test_c_host_can_run_the_verified_board_and_images(self):
        import ctypes as c

        path = self.pack_guest("atari-dreamcast")
        dll = c.CDLL(str(Path(os.environ["BOOTHUSH_BOARD_LIBRARY"]).resolve(strict=True)))
        dll.bh_board_open.argtypes = [c.c_char_p, c.c_char_p, c.POINTER(c.c_void_p), c.c_char_p, c.c_size_t]
        dll.bh_board_run_until.argtypes = [c.c_void_p, c.c_uint64, c.c_uint64, c.c_uint32]
        dll.bh_board_read_bank.argtypes = [c.c_void_p, c.c_char_p, c.c_uint64, c.POINTER(c.c_uint8), c.c_size_t]
        dll.bh_board_close.argtypes = [c.c_void_p]
        dll.bh_board_close.restype = None
        handle, error = c.c_void_p(), c.create_string_buffer(512)
        with self.api.open_cartridge(path) as cart:
            rc = dll.bh_board_open(str(cart.board).encode(), str(cart.images).encode(),
                                   c.byref(handle), error, len(error))
            self.assertEqual(rc, 0, error.value)
            try:
                self.assertEqual(dll.bh_board_run_until(handle, 1000, 50_000, 5000), 0)
                observed = c.c_uint8()
                rc = dll.bh_board_read_bank(handle, guests.SDRAM.encode(), 0xFFFFFF, c.byref(observed), 1)
                self.assertEqual(rc, 0)
                self.assertEqual(observed.value, 0x5A)
            finally:
                dll.bh_board_close(handle)


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        os.environ["BOOTHUSH_EXE"] = str(Path(sys.argv.pop(1)).resolve())
    unittest.main()
