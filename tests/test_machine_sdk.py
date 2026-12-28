"""Headless end-to-end test of the developer SDK with an original 6502 guest."""

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BoardError, BootHush

CPU = "atari7800.cpu_6502c"
RAM = "dreamcast.main_ram_16m"
LOCK = ROOT / "boards" / "idea0002-full-v17.lock.json"


class DualPlaythroughTests(unittest.TestCase):
    """Exercise real process and pipe lifetimes with a stand-in for the CLI."""

    VALID = {"snes_comparison": {"status": "ok", "segments": {"scene": {"frames_compared": 1}}}}

    def setUp(self):
        self.bh = BootHush(sys.executable)
        self.port = ["--board", Path("test dir") / "test.bhm", "--snes-range", "scene:0:0:1"]

    def paired(self, source, consumer, timeout=10):
        run = subprocess.run

        def test_cli(args, **kwargs):
            self.assertEqual(args, [str(self.bh.executable), "--machine", "custom",
                                    *map(str, self.port), "--compare-snes", "-"])
            return run([sys.executable, "-c", "import sys; " + consumer], **kwargs)

        with patch("boothush.subprocess.run", side_effect=test_cli):
            return self.bh.dual_playthrough([sys.executable, "-c", "import sys; " + source],
                                            self.port, timeout=timeout)

    def test_binary_pipe_and_bounded_diagnostics(self):
        result = self.paired(
            "sys.stderr.write('a' * 200000 + 'done'); sys.stdout.buffer.write(bytes(range(256)) * 5000)",
            f"assert sys.stdin.buffer.read() == bytes(range(256)) * 5000; print({json.dumps(self.VALID)!r})")
        info = result["dual_playthrough"]
        self.assertTrue(info["source_stderr_truncated"])
        self.assertEqual(len(info["source_stderr"]), 4096)
        self.assertTrue(info["source_stderr"].endswith("done"))
        self.assertEqual(info["source_exit_code"], 0)
        self.assertGreater(info["wall_seconds"], 0)

    def test_errors_from_either_process(self):
        with self.assertRaises(BoardError) as error:
            self.paired("sys.stderr.write('bad input'); sys.exit(7)",
                        f"sys.stdin.buffer.read(); print({json.dumps(self.VALID)!r})")
        self.assertEqual(error.exception.returncode, 7)
        self.assertIn("bad input", error.exception.stderr)
        with self.assertRaises(BoardError) as error:
            self.paired("import time; time.sleep(60)", """print('{"error":"bad range"}'); sys.exit(2)""")
        self.assertEqual(error.exception.report["error"], "bad range")
        self.assertNotEqual(error.exception.report["dual_playthrough"]["source_exit_code"], 0)
        with self.assertRaisesRegex(BoardError, "incomplete"):
            self.paired("pass", "print('{}')")

    def test_deadline_reaps_blocked_reader_and_writer(self):
        with self.assertRaises(subprocess.TimeoutExpired):
            self.paired("import time; time.sleep(60)", "sys.stdin.buffer.read()", timeout=.25)
        with self.assertRaises(subprocess.TimeoutExpired):
            self.paired("import time; time.sleep(60)", f"print({json.dumps(self.VALID)!r})", timeout=.5)

    def test_reject_ambiguous_commands(self):
        with self.assertRaises(ValueError):
            self.bh.dual_playthrough("source arg", self.port)
        for arg in ("--machine", "--compare-snes", "--play-window", "--gamepad"):
            with self.assertRaises(ValueError):
                self.bh.dual_playthrough(["source"], [*self.port, arg])
        with self.assertRaises(ValueError):
            self.bh.dual_playthrough(["source"], self.port, timeout=float("inf"))


class MachineSDKTests(unittest.TestCase):
    def setUp(self):
        self.bh = BootHush(os.environ["BOOTHUSH_EXE"])
        temp = tempfile.TemporaryDirectory(prefix="sdk space ", dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.board = self.root / "machine.bhm"
        self.images = self.root / "images.json"

    def test_catalog_and_exact_full_lock(self):
        reference = json.loads(LOCK.read_text(encoding="utf-8"))
        catalog = self.bh.catalog(LOCK)
        self.assertEqual(catalog["donors"], reference["donors"])
        chips = {row["instance_id"]: row for row in catalog["instances"]}
        self.assertEqual(set(chips), {row["instance_id"] for row in reference["instances"]})
        self.assertIs(chips[CPU]["implemented"], True)
        self.assertIs(chips[RAM]["implemented"], True)
        report = self.bh.write_machine(self.board, LOCK, "all")
        self.assertEqual(report["lock_sha256"], reference["lock_sha256"])
        self.assertEqual(self.bh.validate(self.board)["lock_sha256"], report["lock_sha256"])
        locked = self.root / "full.lock.json"
        self.bh.resolve(self.board, locked)
        self.assertEqual(json.loads(locked.read_text(encoding="utf-8")), reference)
        with self.assertRaises(BoardError):
            self.bh.resolve(self.board, locked)
        self.assertEqual(json.loads(locked.read_text(encoding="utf-8")), reference)

    def test_unicode_catalog_and_machine_paths(self):
        directory = self.root / "console \u6e38\u620f"
        directory.mkdir()
        base = directory / "mod\u00e8le.lock.json"
        base.write_bytes(LOCK.read_bytes())
        machine = directory / "syst\u00e8me \u03b1.bhm"
        catalog = self.bh.catalog(base)
        self.bh.write_machine(machine, base, "all", base_sha256=catalog["lock_sha256"])
        self.assertEqual(self.bh.validate(machine)["lock_sha256"], catalog["lock_sha256"])
        self.assertEqual(self.bh.validate(base)["lock_sha256"], catalog["lock_sha256"])
        self.assertEqual(json.loads(machine.read_bytes())["base"], base.name)
        lock = directory / "r\u00e9solu.lock.json"
        self.bh.resolve(machine, lock)
        self.assertEqual(self.bh.catalog(lock)["lock_sha256"], catalog["lock_sha256"])

    def test_create_pin_run_and_tamper(self):
        base = self.root / "base.lock.json"
        base.write_bytes(LOCK.read_bytes())
        valid = self.bh.write_machine(self.board, base, [CPU, RAM], boot_cpu=CPU)
        document = json.loads(self.board.read_text(encoding="utf-8"))
        self.assertEqual(document["base"], base.name)
        self.assertEqual(document["base_sha256"], json.loads(base.read_bytes())["lock_sha256"])
        self.assertNotEqual(document["base_sha256"], valid["lock_sha256"])
        guest = self.root / "program.bin"
        # LDA #$5a / STA $0321 / JMP $0205
        code = bytes.fromhex("a9 5a 8d 21 03 4c 05 02")
        guest.write_bytes(code)
        images = [dict(target_id=RAM, cpu_id=CPU, path=guest, offset=512, entry_pc=512)]
        manifest = self.bh.write_images(self.images, self.board, images, mix_q8={"master": 256})
        self.assertEqual(manifest["mix_q8"], {"master": 256})
        self.assertEqual(manifest["board_lock_sha256"], valid["lock_sha256"])
        self.assertEqual(manifest["images"][0]["path"], guest.name)
        self.assertEqual(manifest["images"][0]["sha256"], hashlib.sha256(code).hexdigest())
        self.assertEqual(images[0]["path"], guest)
        self.assertNotIn("sha256", images[0])
        lock = self.root / "resolved.lock.json"
        self.bh.resolve(self.board, lock)
        for board in (self.board, lock):
            result = self.bh.run(board, self.images, ticks=100, inspect=[(RAM, 0x321, 1)])
            self.assertEqual(result["status"], "tick_limit")
            self.assertEqual(result["lock_sha256"], valid["lock_sha256"])
            self.assertEqual(result["inspections"][0]["bytes"], "5a")
        with self.assertRaises(FileExistsError):
            self.bh.write_images(self.images, self.board, images)
        with self.assertRaises(FileExistsError):
            self.bh.write_machine(self.board, base, "all")
        self.assertEqual(json.loads(self.board.read_bytes()), document)
        self.assertEqual(json.loads(self.images.read_bytes()), manifest)
        guest.write_bytes(b"\x00" * len(code))
        with self.assertRaises(BoardError) as error:
            self.bh.run(self.board, self.images, ticks=100)
        self.assertIn("sha256 mismatch", error.exception.report["error"])
        with self.assertRaises(ValueError):
            self.bh.write_images(self.root / "other.json", self.board,
                                 [dict(images[0], sha256=manifest["images"][0]["sha256"])])
        self.assertFalse((self.root / "other.json").exists())

    def test_fast_run_reference_and_suite(self):
        # Publish one white RGB332 frame and wait forever at $0205.
        self.bh.write_machine(self.board, LOCK, [CPU, RAM], boot_cpu=CPU,
                              player=dict(cpu=CPU, memory=RAM, offset=0x4000, port=0x6000))
        guest = self.root / "program.bin"
        code = bytearray(0x4000)
        code[0x200:0x208] = bytes.fromhex("a9 01 8d 02 60 4c 05 02")
        guest.write_bytes(code + b"\xff" * (320 * 240))
        self.bh.write_images(self.images, self.board, [
            dict(target_id=RAM, cpu_id=CPU, path=guest, entry_pc=512)])
        reference = b"\xff" * (256 * 224 * 3)
        (self.root / "frames.rgb").write_bytes(reference)
        dump = self.bh.inspect_snes(self.root, hash_streams=True)
        self.assertEqual(dump["video"]["frames_rgb_sha256"], hashlib.sha256(reference).hexdigest())
        rgb = self.root / "port.rgb"
        report = self.root / "metrics.json"
        result = self.bh.run(self.board, self.images, ticks=100000, until_us=20000,
                             warp_idle=True, idle_ranges=[(CPU, 0x205, 0x208)], skip_media=True,
                             video_rgb=rgb, video_rgb_256=True, compare_snes=self.root,
                             snes_ranges=["white:0:0:1"], snes_report=report)
        self.assertGreater(result["warp"]["jumps"], 0)
        self.assertEqual(rgb.read_bytes(), reference)
        live = result["snes_comparison"]
        self.assertEqual(live["segments"]["white"]["pixel_fraction_exact"], 1)
        self.assertEqual(json.loads(report.read_bytes()), live)
        self.assertEqual(self.bh.compare_snes(self.root, rgb, snes_ranges="white:0:0:1"), live)
        # One RGB frame and 735 silent stereo samples. A truncated packet
        # must fail even if the producer exits successfully.
        source = [sys.executable, "-c", "import sys; sys.stdout.buffer.write("
                  "b'\\xff' * (256 * 224 * 3) + bytes(735 * 4))"]
        port = ["--board", self.board, "--images", self.images, "--ticks", 100000,
                "--timeout-ms", 5000, "--until-us", 20000, "--snes-range", "white:0:0:1"]
        pair = self.bh.dual_playthrough(source, port, timeout=10)
        self.assertEqual(pair["snes_comparison"]["segments"], live["segments"])
        with self.assertRaises(BoardError):
            self.bh.dual_playthrough([sys.executable, "-c", "print('short')"], port, timeout=10)
        suite = self.root / "suite.json"
        case = dict(name="white", argv=["--board", str(self.board), "--images", str(self.images),
                                        "--ticks", "100", "--timeout-ms", "5000"],
                    expect=dict(status="tick_limit"))
        suite.write_text(json.dumps(dict(schema_version="boothush.verify_suite.v1", cases=[case])),
                         encoding="utf-8")
        self.assertEqual(self.bh.verify_suite(suite, jobs=1)["passed"], 1)
        listed = self.bh.verify_cases([case], list_only=True)
        self.assertEqual(listed["cases"], ["white"])
        junit = self.root / "sdk-suite.xml"
        inline = self.bh.verify_cases([case], jobs=1, filter="white", exclude="never", repeat=2, junit=junit)
        self.assertEqual((inline["passed"], inline["repeat"], inline["cases"][0]["deterministic"]), (1, 2, True))
        self.assertEqual(inline["summary"]["slowest_case"], "white")
        self.assertIn('name="white"', junit.read_text(encoding="utf-8"))
        diff_dir = self.root / "sdk-diffs"
        csv_file = self.root / "sdk-metrics.csv"
        diffed = self.bh.compare_snes(self.root, rgb, snes_ranges="white:0:0:1",
                                      snes_diff_dir=diff_dir, snes_csv=csv_file,
                                      min_psnr=90.0, max_mae=0.5)
        self.assertTrue(diffed["thresholds"]["passed"])
        self.assertTrue(Path(diffed["segments"]["white"]["worst_diff_bmp"]).is_file())
        self.assertEqual(diffed["segments"]["white"]["worst_frame_psnr_db"], 99)
        self.assertEqual(diffed["segments"]["white"]["p95_frame_mae"], 0)
        self.assertEqual(diffed["segments"]["white"]["mean_channel_bias_rgb"], [0, 0, 0])
        self.assertEqual(len(csv_file.read_text(encoding="utf-8").strip().splitlines()), 2)
        ov_res = self.bh.run(self.board, self.images, ticks=100, coalesce_polls=True,
                             overlays=[(RAM, 0, b"\xab\xcd")], inspect=[(RAM, 0, 2)])
        self.assertEqual(ov_res["inspections"][0]["bytes"], "abcd")

    def test_reject_bad_form_data_without_outputs(self):
        for options in ({"unknown": 1}, {"base_sha256": "0" * 64}, {"boot_cpu": "missing"}):
            with self.subTest(options=options), self.assertRaises(BoardError) as error:
                self.bh.write_machine(self.board, LOCK, [CPU, RAM], **options)
            self.assertEqual(error.exception.returncode, 2)
            self.assertTrue(error.exception.report["error_code"])
        self.assertEqual(list(self.root.iterdir()), [])
        for bounds in ({"ticks": 0}, {"ticks": 1, "timeout_ms": 0}, {"ticks": 2**63}):
            with self.subTest(bounds=bounds), self.assertRaises(ValueError):
                self.bh.run(self.board, self.images, **bounds)

    def test_existing_lock_guest_time_cap_and_evidence(self):
        base = ROOT / "boards" / "idea0002-full-v10.lock.json"
        guest = self.root / "nes \u65e5.bin"
        payload = bytearray(32768)
        payload[:8] = bytes.fromhex("a9 5a 8d 21 03 4c 05 80")
        payload[32764:32766] = bytes.fromhex("00 80")  # Reset vector at $fffc
        guest.write_bytes(payload)
        images = self.root / "pi\u00e8ces.json"
        self.bh.write_images(images, base, [dict(path=guest, target_id="nes.boot_rom_32k")])
        with self.assertRaises(BoardError) as failed:
            self.bh.run(base, images, ticks=1, until_us=10000)
        self.assertEqual(failed.exception.report["status"], "tick_limit")
        evidence = self.root / "\u00e9vidence"
        result = self.bh.run(base, images, ticks=1000, until_us=40,
                             inspect=[("nes.ram_2k", 0x321, 1)], evidence=evidence)
        self.assertEqual(result["status"], "guest_time_limit")
        self.assertEqual(result["inspections"][0]["bytes"], "5a")
        saved = json.loads((evidence / "run_manifest.json").read_bytes())
        self.assertEqual(saved["lock_sha256"], result["lock_sha256"])


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        os.environ["BOOTHUSH_EXE"] = sys.argv.pop(1)

    # Run the catalog sweep once per CTest suite, outside the shorter
    # unittest discovery budget. This checks resolution only, not execution.
    class CatalogSweep(unittest.TestCase):
        def test_each_programmable_processor_resolves(self):
            bh = BootHush(os.environ["BOOTHUSH_EXE"])
            catalog = bh.catalog(LOCK)
            cpus = [item["instance_id"] for item in catalog["instances"]
                    if item["implemented"] and item["programmable"]]
            self.assertGreaterEqual(len(cpus), 39)
            with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
                for i, cpu in enumerate(cpus):
                    with self.subTest(cpu=cpu):
                        report = bh.write_machine(Path(tmp) / f"{i}.bhm", LOCK, [cpu],
                                                  base_sha256=catalog["lock_sha256"])
                        self.assertEqual(report["summary"]["boot_cpu"], cpu)
                        self.assertIn(cpu, report["summary"]["supported_instance_ids"])

    unittest.main()
