"""Tideworks guest acceptance. All game execution is in BootHush."""
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
import wave

from test_idea0002_st018 import fixture_wad, llvm_tools
from build_tideworks import BOARD, TICK_US, build, schedule
from score_instruments import DEVICE_IDS


def state(result):
    return struct.unpack("<20i", bytes.fromhex(result["inspections"][0]["bytes"]))


class TideworksTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            llvm_tools()
        except FileNotFoundError as err:
            if os.environ.get("BOOTHUSH_ARM_LLVM_BIN"):
                raise
            raise unittest.SkipTest(str(err)) from err
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        wad = cls.root / "fixture.wad"
        fixture_wad(wad)
        cls.full = build(cls.root / "full", wad, ensemble=True)
        cls.silent = build(cls.root / "silent", wad, music=False)

    def boot(self, steps, polls, *args, full=False, error=None, map_error=0):
        path = self.root / "input.json"
        path.write_text(json.dumps(schedule(steps)), encoding="ascii")
        images = self.full if full else self.silent
        deadline = 7800000 if full else polls * TICK_US + 55000
        command = [os.environ["BOOTHUSH_EXE"], "--machine", "custom", "--board", BOARD,
                   "--images", images, "--input", images.parent / "route.json" if full else path,
                   "--ticks", 150000000, "--timeout-ms", 50000, "--until-us", deadline,
                   "--inspect-bank", "3do.dram_2m:0x10000:80",
                   "--inspect-bank", "3do.dram_2m:0x10100:4",
                   "--inspect-bank", "genesis.work_ram_64k:0x600:8",
                   "--inspect-bank", "3do.dram_2m:0x10110:16", *args]
        proc = subprocess.run(list(map(str, command)), timeout=60, capture_output=True, text=True,
                              creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(proc.returncode, 2 if error else 0, (proc.stdout + proc.stderr)[:500])
        result = json.loads(proc.stdout)
        if error:
            self.assertEqual(result["error_code"], error)
        else:
            self.assertEqual(result["status"], "guest_time_limit")
            self.assertEqual(result["trace"]["dropped"], 0)
            self.assertEqual(result["inspections"][1]["bytes"], struct.pack("<I", map_error).hex())
        return result

    def test_complete_game_replay_audio_and_frames(self):
        evidence = self.root / "capture"
        run = self.boot([], 0, "--evidence", evidence, "--video-fps", 15, full=True)
        self.assertEqual(len(run["masters"]), 8)
        self.assertEqual(state(run)[:8], (3472, 2944, 64, 100, 1, 1, 1, 1))
        self.assertEqual(state(run)[10:12], (0, 109))
        self.assertEqual(run["inspections"][2]["bytes"], "010000000000000b")
        touch, use, statements, flags = struct.unpack("<4I", bytes.fromhex(run["inspections"][3]["bytes"]))
        self.assertEqual((touch, use, flags), (109, 2, 2))
        self.assertGreater(statements, 5 * touch)
        self.assertEqual(run["input_accounting"]["delivered"], 7)
        self.assertEqual(run["input_accounting"]["pending"], 0)
        self.assertEqual(run["video"]["published_frames"], 117)
        self.assertEqual(run["video"]["dropped_frames"], 0)
        frames = run["video"]["samples"]
        self.assertEqual(len(frames), 116)
        self.assertGreaterEqual(len({f["sha256"] for f in frames}), 100)
        for frame in frames:
            data = (evidence / "frames" / frame["file"]).read_bytes()
            self.assertEqual(sha256(data).hexdigest(), frame["sha256"])
        self.assertFalse(run["audio"]["truncated"])
        self.assertEqual(set(run["audio"]["stems"]), set(DEVICE_IDS))
        self.assertTrue(all(s["nonzero_samples"] and not s["clipped"] for s in run["audio"]["stems"].values()))
        self.assertEqual(run["audio"]["mix"]["overrange_samples"], 0)
        with wave.open(str(evidence / "mix.wav")) as audio:
            self.assertEqual((audio.getnframes(), audio.getframerate()), (343980, 44100))
            digest = sha256(audio.readframes(audio.getnframes())).hexdigest()
        replay = self.boot([], 0, "--check-stream", full=True)
        self.assertEqual(replay["play"]["mixed_samples"], 343980)
        self.assertEqual(replay["play"]["pcm_sha256"], digest)
        for key in ("masters", "inspections", "ticks_completed", "input_accounting"):
            self.assertEqual(run[key], replay[key], key)

    def test_key_gate_wall_and_use_without_key(self):
        forward = self.boot([(1, 25)], 25)
        self.assertEqual(state(forward)[:8], (1456, 1408, 0, 100, 1, 0, 0, 0))
        locked = state(self.boot([(4, 5), (1, 16), (8, 5), (64, 1)], 27))
        self.assertEqual(locked[4:8], (0, 0, 0, 0))
        self.assertEqual(locked[17], 20)

    def test_damage_defeat_and_restart(self):
        route = [(1, 16), (64, 1), (0, 145)]
        defeated = self.boot(route, 162)
        self.assertEqual(defeated["input_accounting"]["controls_reads"], 162)
        lost = state(defeated)
        self.assertEqual(lost[3:8], (0, 1, 1, 0, 0))
        again = state(self.boot(route + [(256, 1)], 163))
        self.assertEqual(again[:8], (640, 1408, 0, 100, 0, 0, 0, 0))
        self.assertEqual(again[10:12], (2, 0))

    def test_hull_visibility_and_invalid_bsp(self):
        bsp = (self.silent.parent / "tideworks.bsp").read_bytes()
        def address(lump, offset, data):
            start, = struct.unpack_from("<I", bsp, 4 + lump * 8)
            return f"3do.dram_2m:0x{0x40000 + start + offset:x}:{data}"
        self.boot([], 1, "--overlay", "3do.dram_2m:0x40000:00", map_error=1)
        self.boot([], 1, "--overlay", address(9, 4, "0000"), map_error=5)
        # Change the root's negative child to solid without editing the material grid.
        blocked = self.boot([(1, 16)], 16, "--overlay", address(9, 6, "feff"))
        self.assertEqual(state(blocked)[:2], (640, 1408))
        route = [(1, 16), (64, 1)]
        visible = self.boot(route, 17, "--evidence", self.root / "visible")
        hidden = self.boot(route, 17, "--evidence", self.root / "hidden",
                           "--overlay", address(4, 0, "01"))
        self.assertEqual(state(visible), state(hidden))
        self.assertNotEqual(visible["video"]["frame_ppm_sha256"], hidden["video"]["frame_ppm_sha256"])

    def test_guest_spawns_from_bsp_entities(self):
        bsp = (self.silent.parent / "tideworks.bsp").read_bytes()
        def change(original, replacement, code=0):
            self.assertEqual(len(original), len(replacement))
            where = 0x40000 + bsp.index(original)
            overlay = f"3do.dram_2m:0x{where:x}:{replacement.hex()}"
            return self.boot([(1, 2)], 2, "--overlay", overlay, map_error=code)
        self.assertEqual(state(change(b"640 1408", b"896 1408"))[0], 896 + 96)
        change(b"640 1408", b"641 1408", 11)
        change(b"tide_key", b"tide_bad", 11)
        change(b"640 1408", b"640  640", 12)

    def test_bad_inputs_and_exclusive_streaming(self):
        self.boot([(512, 1)], 1, error="input_load_error")
        self.boot([], 1, "--check-stream", error="unsupported_play_profile")
        self.boot([], 1, "--check-stream", "--evidence", self.root / "bad", error="invalid_arguments")
        self.assertFalse((self.root / "bad").exists())
        with self.assertRaises(FileExistsError):
            build(self.full.parent)

    def test_program_validation_and_runaway_budget(self):
        data = (self.silent.parent / "progs.dat").read_bytes()
        code, = struct.unpack_from("<I", data, 8)
        for offset, raw, error in (
            (4, "0000", 13),                # Wrong program ABI.
            (code + 8, "ffff", 15),         # Unsupported opcode.
            (code + 8 + 4, "ff7f", 15),     # Bad STORE_F destination.
            (code + 5*8 + 4, "ff7f", 15),   # Bad conditional branch.
            (code + 5*8 + 4, "0000", 16),   # Self-loop on first poll.
        ):
            with self.subTest(offset=offset, raw=raw):
                self.boot([], 2, "--overlay", f"3do.dram_2m:0x{0x50000+offset:x}:{raw}",
                          map_error=error)

    def test_program_controls_gate_and_exit(self):
        data = (self.silent.parent / "progs.dat").read_bytes()
        code, = struct.unpack_from("<I", data, 8)
        def invert(pc):
            offset = code + pc*8
            self.assertEqual(struct.unpack_from("<H", data, offset)[0], 50)  # IFNOT
            return f"3do.dram_2m:0x{0x50000+offset:x}:3100"  # IF
        denied = state(self.boot([(1, 16), (64, 1)], 17, "--overlay", invert(12)))
        self.assertEqual((denied[4], denied[5], denied[17]), (1, 0, 20))
        finish = [(1, 16), (64, 1), (129, 43), (32, 16), (1, 32), (64, 1)]
        denied = state(self.boot(finish, 109, "--overlay", invert(17)))
        self.assertEqual(denied[4:8], (1, 1, 1, 0))
        self.assertEqual(denied[17], 20)
