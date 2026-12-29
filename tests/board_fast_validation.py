"""Synthetic v18 guest, reference streams and parallel headless verification."""
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from time import perf_counter
import unittest
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BootHush

CPU = "genesis.cpu_m68000"
RAM = "genesis.work_ram_64k"
DRAM = "genesis.svp_dram_128k"
Z80 = "genesis.cpu_z80a"
ZRAM = "genesis.z80_sram_8k"
RED = bytes((255, 0, 0)) * (256 * 224)
IDLE = ["--warp-idle", "--idle-range", CPU + ":0x11a:0x132"]


class FastValidation(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.exe = Path(sys.argv[1]).resolve(strict=True)
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        cls.addClassCleanup(tmp.cleanup)
        cls.root = root = Path(tmp.name)
        sdk = BootHush(cls.exe)
        board = root / "paired.bhm"
        sdk.write_machine(
            board, ROOT / "boards/idea0002-full-v18.lock.json", [],
            donors=["genesis", "pce"], boot_cpu=CPU, board_id="test.warp",
            player=dict(cpu=CPU, memory=DRAM, offset=0, port=0x500000, video="pce_genesis"),
            windows=[dict(cpu=CPU, target="pce.vce_huc6260", base=0x230000, size=8, widths=[1]),
                     dict(cpu=Z80, target=RAM, base=0x8000, size=256, widths=[1])])
        # Publish a red backdrop. Wait for a brief button pulse, then wait for
        # each new 60 Hz tick. Count wakeups in work RAM and mirror the timer
        # into SVP DRAM. Poll loops start at 0x11a and 0x128 respectively.
        rom = root / "wait.bin"
        rom.write_bytes(struct.pack(">II", 0x110000, 0x100).ljust(256, b"\0") + bytes.fromhex(
            "13fc 0038 00230004 13fc 0000 00230005 13fc 0000 00500002 7200 "
            "1439 00500000 67f8 13c2 00100001 "
            "1039 00500003 b001 67f6 5201 13c1 00100000 13c0 00420000 60e6"))
        sdk.write_images(root / "images.json", board, [
            dict(target_id="genesis.boot_rom_128k", path=rom, extra_audio_ids=["genesis.fm_ym2612"])])
        (root / "input.json").write_text(json.dumps({"events": [
            dict(time_ns=ns, device_id="board.player_io", pin="buttons", value=value)
            for ns, value in [(9000000, 8), (12000000, 0)]]}), encoding="ascii")
        (root / "labels.json").write_text(json.dumps({
            CPU: dict(idle_begin=0x11a, idle_end=0x132)}), encoding="ascii")
        (root / "frames.rgb").write_bytes(bytes(len(RED)) + RED + RED)
        (root / "audio.pcm").write_bytes(b"".join(
            struct.pack("<hh", v, -v // 2) * 735 for v in [0, 400, 1200]))
        with wave.open(str(root / "port.wav"), "wb") as wav:
            wav.setparams((1, 2, 44100, 0, "NONE", ""))
            wav.writeframes(b"".join(struct.pack("<h", v) * 735 for v in [0, 100, 300]))

    def invoke(self, *args, code=0):
        result = subprocess.run([self.exe, *args], cwd=self.root, timeout=20, capture_output=True)
        self.assertEqual(result.returncode, code, (result.stdout[:1500], result.stderr[:500]))
        return json.loads(result.stdout)

    @staticmethod
    def guest(us, images="images.json"):
        return ["--machine", "custom", "--board", "paired.bhm", "--images", images,
                "--ticks", "10000000", "--timeout-ms", "15000", "--until-us", str(us),
                "--input", "input.json", "--inspect-bank", RAM + ":0:2", "--inspect-bank", DRAM + ":0:1"]

    def test_dump_and_comparison(self):
        inspected = self.invoke("--inspect-snes", ".", "--hash", "--report", "inspect.json")
        self.assertEqual(inspected, json.loads((self.root / "inspect.json").read_bytes()))
        self.assertEqual(inspected["video"]["nonblack_segments"], [dict(start=1, end=3)])
        self.assertEqual(inspected["video"]["max_luma_step"], 85)
        self.assertEqual(inspected["audio"]["stereo_samples"], 3 * 735)
        for key, name in [("video", "frames.rgb"), ("audio", "audio.pcm")]:
            self.assertEqual(inspected[key][name.replace(".", "_") + "_sha256"],
                             sha256((self.root / name).read_bytes()).hexdigest())
        # Verify a nonzero error small enough to disappear after quantization,
        # and verify worst-frame 768x224 side-by-side diff BMP export.
        (self.root / "port.rgb").write_bytes(RED + bytes((254, 0, 0)) * (256 * 224))
        compare = ["--compare-snes", ".", "--port-frames", "port.rgb"]
        diff_dir = self.root / "diffs"
        report = self.invoke(*compare, "--snes-range", "exact:0:1:1", "--snes-range", "dim:1:2:1",
                             "--port-wav", "port.wav", "--snes-diff-dir", diff_dir,
                             "--min-active-rms-ratio", "0.9", "--max-active-rms-ratio", "1.1",
                             "--min-active-audio-frac", "0.6", "--max-audio-silence-delta", "0")
        self.assertTrue(report["thresholds"]["passed"])
        self.assertAlmostEqual(report["audio"]["active_frame_fraction"], 2.0 / 3.0, places=4)
        af_fail = self.invoke(*compare, "--snes-range", "exact:0:1:1", "--port-wav", "port.wav",
                              "--min-active-audio-frac", "0.9", code=1)
        self.assertFalse(af_fail["thresholds"]["passed"])
        self.assertIn("active_frame_fraction", af_fail["thresholds"]["failures"][0])
        self.assertEqual(report["audio"]["silence_frame_delta"], 0)
        self.assertAlmostEqual(report["audio"]["active_rms_ratio_mean"], 1.0, places=3)
        # Tight --min-active-rms-ratio fails cleanly; min > max rejected (exit 2)
        ar_fail = self.invoke(*compare, "--snes-range", "exact:0:1:1", "--port-wav", "port.wav",
                              "--min-active-rms-ratio", "2.0", code=1)
        self.assertFalse(ar_fail["thresholds"]["passed"])
        self.assertIn("active_rms_ratio_median", ar_fail["thresholds"]["failures"][0])
        self.invoke(*compare, "--snes-range", "exact:0:1:1", "--port-wav", "port.wav",
                    "--min-active-rms-ratio", "2.0", "--max-active-rms-ratio", "1.0", code=2)
        self.assertEqual(report["schema_version"], "boothush.snes_comparison.v1")
        self.assertEqual(report["segments"]["exact"]["pixel_fraction_exact"], 1)
        dim = report["segments"]["dim"]
        self.assertEqual(dim["pixel_fraction_exact"], 0)
        self.assertEqual(dim["pixel_fraction_after_3bit_quantization"], 1)
        self.assertAlmostEqual(dim["mean_abs_channel_error_0_to_255"], 1 / 3, places=5)
        self.assertGreater(dim["worst_frame_psnr_db"], 50.0)
        self.assertEqual(report["segments"]["exact"]["worst_frame_psnr_db"], 99)
        bmp_path = Path(dim["worst_diff_bmp"])
        self.assertTrue(bmp_path.is_file())
        bmp_raw = bmp_path.read_bytes()
        self.assertEqual(bmp_raw[:2], b"BM")
        bw, bh = struct.unpack_from("<II", bmp_raw, 18)
        self.assertEqual((bw, bh), (768, 224))
        # Pixel (0, 0) in bottom row (sy=223): SNES=red (0,0,255 BGR), PORT=(0,0,254), 4x diff=(0,0,4)
        self.assertEqual(bmp_raw[54:57], bytes((0, 0, 255)))
        self.assertEqual(bmp_raw[54 + 256 * 3:54 + 256 * 3 + 3], bytes((0, 0, 254)))
        self.assertEqual(bmp_raw[54 + 512 * 3:54 + 512 * 3 + 3], bytes((0, 0, 4)))
        self.assertAlmostEqual(report["audio"]["envelope_correlation"], 1)
        self.assertEqual(report["audio"]["frames"], 3)
        self.assertEqual(report["audio"]["best_lag_frames"], 0)
        self.assertAlmostEqual(report["audio"]["best_lag_correlation"], 1)
        self.assertGreater(report["audio"]["port_rms_mean"], 0)
        self.assertGreater(report["audio"]["snes_rms_mean"], 0)
        self.assertGreaterEqual(report["audio"]["port_rms_max"], report["audio"]["port_rms_p95"])
        self.assertGreaterEqual(report["audio"]["port_rms_p95"], report["audio"]["port_rms_mean"])
        self.assertGreaterEqual(report["audio"]["snes_rms_max"], report["audio"]["snes_rms_p95"])
        self.assertGreaterEqual(report["audio"]["snes_rms_p95"], report["audio"]["snes_rms_mean"])
        self.assertAlmostEqual(dim["mean_rmse"], (1.0 / 3.0) ** 0.5, places=5)
        self.assertEqual(report["segments"]["exact"]["exact_frame_fraction"], 1.0)
        self.assertEqual(dim["exact_frame_fraction"], 0.0)
        self.assertEqual(report["audio"]["active_audio_frames"], 2)
        self.assertAlmostEqual(report["audio"]["active_rms_ratio_median"], 1.0, places=3)
        self.assertAlmostEqual(report["audio"]["rms_ratio"], 1.0, places=3)
        # Verify 1-frame audio lag detection and --max-audio-lag regression gate
        lag_dir = self.root / "lag_ref"
        lag_dir.mkdir()
        (lag_dir / "frames.rgb").write_bytes(RED * 6)
        (lag_dir / "audio.pcm").write_bytes(b"".join(
            struct.pack("<hh", v, v) * 735 for v in [0, 100, 1200, 200, 50, 0]))
        with wave.open(str(lag_dir / "shifted.wav"), "wb") as wav:
            wav.setparams((1, 2, 44100, 0, "NONE", ""))
            wav.writeframes(b"".join(
                struct.pack("<h", v) * 735 for v in [0, 0, 100, 1200, 200, 50]))
        lag_fail = self.invoke("--compare-snes", lag_dir, "--port-frames", "port.rgb",
                               "--snes-range", "r:0:0:1", "--port-wav", lag_dir / "shifted.wav",
                               "--max-audio-lag", "0", code=1)
        self.assertEqual(lag_fail["audio"]["best_lag_frames"], 1)
        self.assertAlmostEqual(lag_fail["audio"]["best_lag_correlation"], 1.0, places=5)
        self.assertFalse(lag_fail["thresholds"]["passed"])
        lag_ok = self.invoke("--compare-snes", lag_dir, "--port-frames", "port.rgb",
                             "--snes-range", "r:0:0:1", "--port-wav", lag_dir / "shifted.wav",
                             "--max-audio-lag", "1")
        self.assertTrue(lag_ok["thresholds"]["passed"])
        for invalid in ["bad:0:2:2", "bad:1:0:2", "bad:0:0:0"]:
            self.assertEqual(self.invoke(*compare, "--snes-range", invalid, code=2)["status"], "error")
        bad = self.root / "bad"
        bad.mkdir()
        (bad / "frames.rgb").write_bytes(b"short")
        self.assertEqual(self.invoke("--inspect-snes", "bad", code=2)["status"], "error")

    def test_warp_and_input(self):
        guest = self.guest(2030000)
        start = perf_counter()
        normal = self.invoke(*guest)
        split = perf_counter()
        fast = self.invoke(*guest, *IDLE, "--skip-media")
        finish = perf_counter()
        print(f"2.03 guest seconds: normal {split-start:.4f}s, warp {finish-split:.4f}s, "
              f"{(split-start)/(finish-split):.2f}x including process startup")
        for result in [normal, fast]:
            self.assertEqual(result["status"], "guest_time_limit")
            self.assertEqual([i["bytes"] for i in result["inspections"]], ["7908", "79"])
            self.assertEqual(result["input_accounting"]["delivered"], 2)
            self.assertEqual(result["video"]["published_frames"], 1)
        self.assertEqual(normal["inspections"], fast["inspections"])
        self.assertGreater(fast["warp"]["jumps"], 100)
        self.assertGreater(fast["warp"]["cycles"], 0)
        # Gate on deterministic work reduction. Host scheduling can skew time.
        self.assertLess(fast["ticks_completed"] * 20, normal["ticks_completed"])
        self.invoke(*guest, "--warp-idle", "--idle-range", CPU + ":20:10", code=2)

    def test_shared_ram_wakes_peer(self):
        # A Z80 polling the 68000's byte through a different address window
        # must wake on every change and copy that byte into its own SRAM.
        listener = self.root / "listener.bin"
        listener.write_bytes(bytes.fromhex("06 00 3a 00 80 b8 28 fa 47 32 00 01 18 f4"))
        BootHush(self.exe).write_images(self.root / "dual.json", self.root / "paired.bhm", [
            dict(target_id="genesis.boot_rom_128k", path=self.root / "wait.bin"),
            dict(target_id=ZRAM, path=listener, entry_pc=0)])
        guest = self.guest(70000, "dual.json") + ["--inspect-bank", ZRAM + ":0x100:1"]
        normal = self.invoke(*guest)
        fast = self.invoke(*guest, *IDLE, "--idle-range", Z80 + ":2:8", "--skip-media")
        self.assertEqual(fast["inspections"], normal["inspections"])
        self.assertEqual([i["bytes"] for i in fast["inspections"]], ["0408", "04", "04"])
        self.assertEqual(fast["memory_banks"][ZRAM]["writes"], 4)
        self.assertLess(fast["ticks_completed"] * 10, normal["ticks_completed"])

    def test_timer_can_advance_past_busy_worker(self):
        # A busy, unprofiled Z80 should not force the 68000 to poll its
        # immutable ROM clock loop instruction by instruction.
        busy = self.root / "busy.bin"
        busy.write_bytes(bytes.fromhex("18 fe"))
        BootHush(self.exe).write_images(self.root / "busy.json", self.root / "paired.bhm", [
            dict(target_id="genesis.boot_rom_128k", path=self.root / "wait.bin"),
            dict(target_id=ZRAM, path=busy, entry_pc=0)])
        guest = self.guest(103000, "busy.json")
        normal = self.invoke(*guest)
        fast = self.invoke(*guest, *IDLE, "--skip-media")
        self.assertEqual(fast["status"], "guest_time_limit")
        self.assertEqual(normal["inspections"], fast["inspections"])
        self.assertEqual(normal["masters"][Z80], fast["masters"][Z80])
        for field in ("cycles", "pc", "d0", "d1"):
            self.assertEqual(normal["masters"][CPU][field], fast["masters"][CPU][field])
        self.assertLess(fast["masters"][CPU]["instructions"] * 5, normal["masters"][CPU]["instructions"])

    def test_timer_with_shared_data_observes_early_write(self):
        # The host reads both the 60 Hz counter and a shared byte. The
        # worker's store occurs well before the first timer edge.
        mixed, signal = self.root / "mixed.bin", self.root / "signal.bin"
        mixed.write_bytes(struct.pack(">II", 0x110000, 0x100).ljust(256, b"\0") + bytes.fromhex(
            "1039 00500003 1439 00100001 67f2 13c2 00100000 60fe"))
        signal.write_bytes(bytes.fromhex("06 ff 10 fe 3e 07 32 01 80 18 fe"))
        BootHush(self.exe).write_images(self.root / "mixed.json", self.root / "paired.bhm", [
            dict(target_id="genesis.boot_rom_128k", path=mixed),
            dict(target_id=ZRAM, path=signal, entry_pc=0)])
        guest = self.guest(3000, "mixed.json")
        normal = self.invoke(*guest)
        fast = self.invoke(*guest, "--warp-idle", "--idle-range", CPU + ":0x100:0x10e", "--skip-media")
        self.assertEqual(normal["inspections"][0]["bytes"], "0707")
        self.assertEqual(fast["inspections"], normal["inspections"])
        self.assertEqual(fast["masters"], normal["masters"])

    def test_live_comparison(self):
        csv_path = self.root / "live.csv"
        audio_csv = self.root / "live_audio.csv"
        live_md = self.root / "live_summary.md"
        manifest = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                               "--video-fps", "60", "--video-rgb", "live.rgb", "--video-rgb-256",
                               "--compare-snes", ".", "--snes-range", "red:0:1:2", "--snes-audio",
                               "--min-psnr", "90", "--max-mae", "0.5", "--max-audio-silent-frames", "2",
                               "--max-audio-p95-rms-diff", "5000", "--snes-summary-md", live_md,
                               "--snes-csv", csv_path, "--snes-audio-csv", audio_csv, "--snes-report", "live.json")
        self.assertEqual((self.root / "live.rgb").read_bytes(), RED * 2)
        report = manifest["snes_comparison"]
        self.assertEqual(report, json.loads((self.root / "live.json").read_bytes()))
        self.assertTrue(report["thresholds"]["passed"])
        md_live = live_md.read_text(encoding="utf-8")
        self.assertIn("Luma Corr", md_live)
        self.assertIn("p95_diff", md_live)
        # Verify --snes-audio-first / --snes-audio-count on guest machine run
        awin = self.invoke(*self.guest(52000), "--warp-idle", "--idle-labels", "labels.json",
                           "--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:2",
                           "--snes-audio", "--snes-audio-first", "1", "--snes-audio-count", "2", "--capture-seconds", "1")
        self.assertEqual((awin["snes_comparison"]["audio"]["first_frame"], awin["snes_comparison"]["audio"]["frames"]), (1, 2))
        self.assertIn("active_median", live_md.read_text(encoding="utf-8"))
        self.assertIn("silence_delta", live_md.read_text(encoding="utf-8"))
        # Verify --max-audio-silence-delta fails cleanly when silent frame count differs
        sd_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                              "--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:2",
                              "--snes-audio", "--max-audio-silence-delta", "0", code=1)
        self.assertFalse(sd_fail["snes_comparison"]["thresholds"]["passed"])
        self.assertIn("silence_frame_delta", sd_fail["snes_comparison"]["thresholds"]["failures"][0])
        # Verify --max-audio-p95-rms-diff fails cleanly when threshold is tight
        p95_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                               "--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:2",
                               "--snes-audio", "--max-audio-p95-rms-diff", "0.01", code=1)
        self.assertFalse(p95_fail["snes_comparison"]["thresholds"]["passed"])
        self.assertEqual(Path(report["audio"]["audio_csv_path"]), audio_csv)
        self.assertIn("port_silent_frames", report["audio"])
        self.assertIn("worst_audio_frame", report["audio"])
        self.assertIn("max_frame_rms_diff", report["audio"])
        self.assertIn("p95_frame_rms_diff", report["audio"])
        # Verify --max-audio-silent-frames 0 fails cleanly when silent port audio frames exist
        sil_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                               "--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:2",
                               "--snes-audio", "--max-audio-silent-frames", "0", code=1)
        self.assertFalse(sil_fail["snes_comparison"]["thresholds"]["passed"])
        acsv_lines = audio_csv.read_text(encoding="utf-8").strip().splitlines()
        self.assertEqual(len(acsv_lines), 3)
        self.assertEqual(acsv_lines[0], "frame,port_rms,snes_rms,rms_ratio")
        self.assertTrue(acsv_lines[1].startswith("0,"))
        # Refusing to overwrite existing --snes-audio-csv and requiring audio comparison
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:2",
                    "--snes-audio", "--snes-audio-csv", audio_csv, code=2)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:2",
                    "--snes-audio-csv", self.root / "no_audio.csv", code=2)
        # Failing threshold returns exit 1 with structured threshold failures
        fail_th = self.invoke("--compare-snes", ".", "--port-frames", "live.rgb",
                              "--snes-range", "miss:0:0:1", "--min-psnr", "50", code=1)
        self.assertEqual(fail_th["status"], "failed")
        self.assertFalse(fail_th["thresholds"]["passed"])
        self.assertTrue(fail_th["thresholds"]["failures"])
        self.assertEqual(report["segments"]["red"]["frames_compared"], 2)
        self.assertEqual(report["segments"]["red"]["pixel_fraction_exact"], 1)
        self.assertEqual(report["segments"]["red"]["p95_frame_mae"], 0)
        self.assertEqual(report["segments"]["red"]["p99_frame_mae"], 0)
        self.assertEqual(report["segments"]["red"]["mean_channel_bias_rgb"], [0, 0, 0])
        self.assertEqual(report["audio"]["frames"], 2)
        self.assertGreater(manifest["warp"]["jumps"], 0)
        csv_lines = csv_path.read_text(encoding="utf-8").strip().splitlines()
        self.assertEqual(len(csv_lines), 3)
        self.assertTrue(csv_lines[0].startswith("segment,port_frame,snes_frame,mae,psnr_db,"))
        self.assertTrue(csv_lines[1].startswith("red,0,1,0.000000,99.000000,"))
        # Verify offline --snes-stride 2 works on both live machine run & standalone --compare-snes
        strided = self.invoke(*self.guest(52000), "--warp-idle", "--idle-labels", "labels.json",
                              "--video-fps", "60", "--compare-snes", ".", "--snes-stride", "2",
                              "--snes-range", "full:0:0:3", "--snes-audio", "--capture-seconds", "1")
        self.assertEqual(strided["snes_comparison"]["stride"], 2)
        self.assertEqual(strided["snes_comparison"]["segments"]["full"]["frames_compared"], 2)
        self.assertEqual(strided["snes_comparison"]["audio"]["frames"], 3)
        cli_strided = self.invoke("--compare-snes", ".", "--port-frames", "live.rgb",
                                  "--snes-range", "red:0:1:2", "--snes-stride", "2")
        self.assertEqual(cli_strided["stride"], 2)
        self.assertEqual(cli_strided["segments"]["red"]["frames_compared"], 1)
        # Verify top_worst_frames and --snes-top-diffs 2 exporting 2 distinct 768x224 diff BMPs (+ --snes-diff-scale)
        top_dir = self.root / "top_diffs"
        top_rep = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                              "--snes-range", "both:0:0:2", "--snes-diff-dir", top_dir, "--snes-top-diffs", "2",
                              "--snes-diff-scale", "16")
        self.assertEqual(top_rep["diff_scale"], 16)
        self.assertEqual(top_rep["segments"]["both"]["exact_frames"], 0)
        self.assertEqual(top_rep["segments"]["both"]["max_channel_err_port_frame"], 0)
        # Verify 16x amplification on 1-level red diff frame (port_frame=1, right panel pixel R == 16)
        dim_bmp = Path(top_rep["segments"]["both"]["top_worst_frames"][1]["diff_bmp"]).read_bytes()
        self.assertEqual(dim_bmp[54 + 512 * 3 + 2], 16)
        # Reject out-of-range --snes-diff-scale or missing --snes-diff-dir
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-range", "both:0:0:2",
                    "--snes-diff-scale", "16", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-range", "both:0:0:2",
                    "--snes-diff-dir", top_dir, "--snes-diff-scale", "17", code=2)
        self.assertLess(top_rep["segments"]["both"]["luma_correlation"], -0.99)
        # Verify temporal video luma sync & lag detection (--min-luma-corr / --max-video-lag)
        luma_dir = self.root / "luma_sync"
        luma_dir.mkdir(exist_ok=True)
        black = bytes(256 * 224 * 3)
        mid_red = bytes((128, 0, 0)) * (256 * 224)
        (luma_dir / "frames.rgb").write_bytes(black + mid_red + RED + black)
        sync_port = luma_dir / "sync_port.rgb"
        sync_port.write_bytes(black + mid_red + RED + black)
        sync_ok = self.invoke("--compare-snes", luma_dir, "--port-frames", sync_port,
                              "--snes-range", "fade:0:0:4", "--min-luma-corr", "0.99", "--max-video-lag", "0",
                              "--max-luma-diff", "0.01", "--max-luma-step-delta", "0.01", "--min-exact-frames", "4", "--min-exact-frame-frac", "1.0", "--max-black-frame-delta", "0")
        self.assertTrue(sync_ok["thresholds"]["passed"])
        self.assertGreater(sync_ok["segments"]["fade"]["port_luma_std"], 10.0)
        self.assertAlmostEqual(sync_ok["segments"]["fade"]["max_luma_step_delta"], 0.0, places=5)
        lsd_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                               "--snes-range", "both:0:0:2", "--max-luma-step-delta", "1.0", code=1)
        self.assertFalse(lsd_fail["thresholds"]["passed"])
        self.assertIn("max_luma_step_delta", lsd_fail["thresholds"]["failures"][0])
        self.assertEqual(sync_ok["segments"]["fade"]["exact_frame_fraction"], 1.0)
        eff_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                               "--snes-range", "both:0:0:2", "--min-exact-frame-frac", "0.5", code=1)
        self.assertFalse(eff_fail["thresholds"]["passed"])
        self.assertIn("exact_frame_fraction", eff_fail["thresholds"]["failures"][0])
        self.assertEqual(sync_ok["segments"]["fade"]["black_frame_delta"], 0)
        self.assertAlmostEqual(sync_ok["segments"]["fade"]["luma_correlation"], 1.0, places=5)
        self.assertAlmostEqual(sync_ok["segments"]["fade"]["mean_luma_diff"], 0.0, places=5)
        self.assertGreater(sync_ok["segments"]["fade"]["port_mean_luma"], 0.0)
        self.assertEqual(sync_ok["segments"]["fade"]["best_luma_lag_frames"], 0)
        # Verify --min-exact-frames and --max-black-frame-delta fail cleanly when violated
        bf_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                              "--snes-range", "both:0:0:2", "--min-exact-frames", "1", "--max-black-frame-delta", "0", code=1)
        self.assertFalse(bf_fail["thresholds"]["passed"])
        self.assertEqual(bf_fail["segments"]["both"]["black_frame_delta"], -1)
        self.assertEqual(len(bf_fail["thresholds"]["failures"]), 2)
        ldiff_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                                 "--snes-range", "both:0:0:2", "--max-luma-diff", "1.0", code=1)
        self.assertFalse(ldiff_fail["thresholds"]["passed"])
        self.assertIn("mean_luma_diff", ldiff_fail["thresholds"]["failures"][0])
        lag_port = luma_dir / "lag_port.rgb"
        lag_port.write_bytes(black + black + mid_red + RED)
        lag_fail = self.invoke("--compare-snes", luma_dir, "--port-frames", lag_port,
                               "--snes-range", "fade:0:0:4", "--min-luma-corr", "0.99", "--max-video-lag", "0", code=1)
        self.assertFalse(lag_fail["thresholds"]["passed"])
        self.assertEqual(abs(lag_fail["segments"]["fade"]["best_luma_lag_frames"]), 1)
        self.assertAlmostEqual(lag_fail["segments"]["fade"]["best_luma_correlation"], 1.0, places=5)
        self.assertEqual(len(lag_fail["thresholds"]["failures"]), 2)
        # Verify --max-luma-corr-drop baseline regression gate on multi-frame luma_sync
        luma_base = luma_dir / "luma_base.json"
        self.invoke("--compare-snes", luma_dir, "--port-frames", sync_port,
                    "--snes-range", "fade:0:0:4", "--report", luma_base)
        lc_ok = self.invoke("--compare-snes", luma_dir, "--port-frames", sync_port,
                            "--snes-range", "fade:0:0:4", "--snes-baseline", luma_base, "--max-luma-corr-drop", "0.01")
        self.assertTrue(lc_ok["baseline"]["passed"])
        self.assertAlmostEqual(lc_ok["baseline"]["segments"]["fade"]["luma_corr_delta"], 0.0, places=5)
        lc_fail = self.invoke("--compare-snes", luma_dir, "--port-frames", lag_port,
                              "--snes-range", "fade:0:0:4", "--snes-baseline", luma_base, "--max-luma-corr-drop", "0.01", code=1)
        self.assertFalse(lc_fail["baseline"]["passed"])
        self.assertIn("luma_correlation dropped", lc_fail["baseline"]["failures"][0])
        self.invoke("--compare-snes", luma_dir, "--port-frames", sync_port,
                    "--snes-range", "fade:0:0:4", "--max-luma-corr-drop", "0.01", code=2)
        tw = top_rep["segments"]["both"]["top_worst_frames"]
        self.assertEqual(len(tw), 2)
        self.assertGreaterEqual(tw[0]["mae"], tw[1]["mae"])
        for entry in tw:
            self.assertTrue(Path(entry["diff_bmp"]).is_file())
        # Verify --min-worst-psnr and --max-worst-mae single-frame spike gates
        worst_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                                 "--snes-range", "both:0:0:2", "--min-worst-psnr", "30",
                                 "--max-worst-mae", "10", code=1)
        self.assertFalse(worst_fail["thresholds"]["passed"])
        self.assertEqual(len(worst_fail["thresholds"]["failures"]), 2)
        worst_ok = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                               "--snes-range", "dim:1:2:1", "--min-worst-psnr", "40",
                               "--max-worst-mae", "1.0", "--max-p50-mae", "1.0", "--max-p95-mae", "1.0",
                               "--max-diff-frames", "1", "--max-channel-err", "1", "--min-q3-frac", "0.99")
        self.assertTrue(worst_ok["thresholds"]["passed"])
        self.assertEqual(worst_ok["segments"]["dim"]["channel_mae_rgb"], [1.0, 0.0, 0.0])
        self.assertEqual(worst_ok["segments"]["dim"]["diff_frames"], 1)
        self.assertEqual(worst_ok["segments"]["dim"]["best_port_frame"], 1)
        self.assertAlmostEqual(worst_ok["segments"]["dim"]["min_frame_mae"], 1.0 / 3.0, places=5)
        self.assertEqual((worst_ok["segments"]["dim"]["port_black_frames"], worst_ok["segments"]["dim"]["snes_black_frames"]), (0, 0))
        self.assertAlmostEqual(worst_ok["segments"]["dim"]["p50_frame_mae"], 1.0 / 3.0, places=5)
        self.assertEqual(worst_ok["segments"]["dim"]["worst_diff_bbox"], [0, 0, 255, 223])
        self.assertEqual(worst_ok["segments"]["dim"]["top_worst_frames"][0]["diff_bbox"], [0, 0, 255, 223])
        # --max-diff-frames 0, --max-channel-err 0, --max-p50-mae and --max-p95-mae fail cleanly when frame differs
        df_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                              "--snes-range", "dim:1:2:1", "--max-diff-frames", "0", "--max-channel-err", "0",
                              "--max-p50-mae", "0.1", "--max-p95-mae", "0.1", code=1)
        self.assertFalse(df_fail["thresholds"]["passed"])
        self.assertEqual(len(df_fail["thresholds"]["failures"]), 4)
        # Verify --snes-roi X:Y:W:H region-of-interest crop and --min-exact-frac
        roi_frame = bytearray(RED)
        # Modify a single 4x4 patch at (16, 20)..(19, 23)
        for py in range(20, 24):
            for px in range(16, 20):
                off = (py * 256 + px) * 3
                roi_frame[off] = 0
        roi_port = self.root / "roi_port.rgb"
        roi_port.write_bytes(bytes(roi_frame))
        # ROI outside the modified patch is 100% pixel-exact (PSNR 99.0, diff_frames 0)
        roi_exact = self.invoke("--compare-snes", ".", "--port-frames", roi_port,
                                "--snes-range", "clean:0:1:1", "--snes-roi", "64:64:32:32",
                                "--min-exact-frac", "1.0", "--max-diff-frames", "0")
        self.assertEqual(roi_exact["roi"], [64, 64, 32, 32])
        self.assertEqual(roi_exact["segments"]["clean"]["diff_frames"], 0)
        self.assertEqual(roi_exact["segments"]["clean"]["exact_frames"], 1)
        self.assertNotIn("max_channel_err_port_frame", roi_exact["segments"]["clean"])
        self.assertEqual(roi_exact["segments"]["clean"]["pixel_fraction_exact"], 1.0)
        self.assertTrue(roi_exact["thresholds"]["passed"])
        # ROI covering the 4x4 modified patch pinpoints exact screen-space diff_bbox [16, 20, 19, 23]
        roi_md = self.root / "roi_summary.md"
        roi_hit = self.invoke("--compare-snes", ".", "--port-frames", roi_port,
                              "--snes-range", "patch:0:1:1", "--snes-roi", "10:10:32:32",
                              "--min-exact-frac", "0.95", "--snes-summary-md", roi_md)
        self.assertEqual(roi_hit["segments"]["patch"]["worst_diff_bbox"], [16, 20, 19, 23])
        self.assertAlmostEqual(roi_hit["segments"]["patch"]["worst_diff_bbox_area_frac"], 16.0 / 1024.0, places=5)
        self.assertAlmostEqual(roi_hit["segments"]["patch"]["pixel_fraction_exact"], 1.0 - 16.0 / 1024.0, places=5)
        self.assertIn("**ROI**: `10:10:32x32`", roi_md.read_text(encoding="utf-8"))
        # Tight --max-worst-bbox-frac & --min-exact-frac fail cleanly when patch differs; out-of-bounds ROI rejected (exit 2)
        roi_fail = self.invoke("--compare-snes", ".", "--port-frames", roi_port,
                               "--snes-range", "patch:0:1:1", "--snes-roi", "10:10:32:32",
                               "--min-exact-frac", "0.99", "--max-worst-bbox-frac", "0.01", code=1)
        self.assertFalse(roi_fail["thresholds"]["passed"])
        self.assertEqual(len(roi_fail["thresholds"]["failures"]), 2)
        self.invoke("--compare-snes", ".", "--port-frames", roi_port,
                    "--snes-range", "patch:0:1:1", "--snes-roi", "240:0:32:32", code=2)
        # Also verify --snes-roi + --min-exact-frac on inline guest board run
        roi_guest = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                                "--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1",
                                "--snes-roi", "0:0:64:64", "--min-exact-frac", "1.0")
        self.assertEqual(roi_guest["snes_comparison"]["roi"], [0, 0, 64, 64])
        self.assertTrue(roi_guest["snes_comparison"]["thresholds"]["passed"])
        q3_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                              "--snes-range", "both:0:0:2", "--min-q3-frac", "0.99", code=1)
        self.assertFalse(q3_fail["thresholds"]["passed"])
        # Verify --snes-scenes JSON scene matrix (both standalone and guest CLI)
        scenes_file = self.root / "scenes.json"
        scenes_file.write_text(json.dumps(dict(
            schema_version="boothush.snes_scenes.v1",
            scenes=[
                dict(name="scene-red", port_first=0, snes_first=1, count=1),
                dict(name="scene-dim", port_first=1, snes_first=2, count=1, dump_dir="."),
            ],
        )), encoding="ascii")
        sc_cli = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file)
        self.assertEqual(sorted(sc_cli["segments"].keys()), ["scene-dim", "scene-red"])
        self.assertEqual(sc_cli["segments"]["scene-dim"]["channel_mae_rgb"], [1.0, 0.0, 0.0])
        sc_guest = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                               "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                               "--snes-audio", "--capture-seconds", "1", "--max-audio-clip", "0")
        self.assertEqual(sorted(sc_guest["snes_comparison"]["segments"].keys()), ["scene-dim", "scene-red"])
        self.assertEqual(sc_guest["snes_comparison"]["audio"]["port_clipped_samples"], 0)
        self.assertIn("port_peak_sample", sc_guest["snes_comparison"]["audio"])
        self.assertIn("snes_peak_sample", sc_guest["snes_comparison"]["audio"])
        self.assertTrue(sc_guest["snes_comparison"]["thresholds"]["passed"])
        # Invalid scenes schema rejected
        bad_scenes = self.root / "bad_scenes.json"
        bad_scenes.write_text(json.dumps(dict(schema_version="wrong", scenes=[])), encoding="ascii")
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", bad_scenes, code=2)
        # Verify --snes-baseline and --max-psnr-drop regression gating
        snes_base = self.root / "snes_baseline.json"
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--report", snes_base)
        bl_ok = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                            "--snes-baseline", snes_base, "--max-psnr-drop", "0.1", "--max-channel-psnr-drop", "0.1", "--max-channel-psnr-spread-increase", "0.1", "--max-channel-mae-spread-increase", "0.1", "--max-p01-psnr-drop", "0.1", "--max-p05-psnr-drop", "0.1", "--max-p10-psnr-drop", "0.1", "--max-p25-psnr-drop", "0.1", "--max-p50-psnr-drop", "0.1", "--max-worst-psnr-drop", "0.1", "--max-mae-increase", "0.1", "--max-p90-mae-increase", "0.1", "--max-p95-mae-increase", "0.1", "--max-p95-luma-diff-increase", "0.1", "--max-rmse-increase", "0.1",
                            "--max-exact-frac-drop", "0.01", "--max-q3-frac-drop", "0.01", "--max-channel-bias", "1.5", "--max-channel-mae", "1.5", "--max-channel-mae-spread", "1.5", "--max-mean-rmse", "2.0", "--max-p90-mae", "2.0", "--max-p99-mae", "2.0", "--max-p50-luma-diff", "1.0", "--max-p95-luma-diff", "1.0", "--max-frame-luma-diff", "1.0", "--max-luma-std-diff", "1.0", "--min-peak-levels", "1", "--min-nonblack-frames", "1", "--min-worst-q3-frac", "0.95", "--min-channel-psnr", "40.0", "--max-channel-psnr-spread", "60.0", "--min-p01-psnr", "45.0", "--min-p05-psnr", "45.0", "--min-p10-psnr", "45.0", "--min-p25-psnr", "45.0", "--min-p50-psnr", "45.0")
        self.assertTrue(bl_ok["baseline"]["passed"])
        self.assertTrue(bl_ok["thresholds"]["passed"])
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["luma_std_diff"], 0.0, places=5)
        self.assertEqual(bl_ok["segments"]["scene-dim"]["peak_levels_delta"], 0)
        self.assertEqual(bl_ok["segments"]["scene-dim"]["port_nonblack_frames"], 1)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["max_channel_mae"], 1.0, places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["channel_mae_spread"], 1.0, places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["max_channel_bias_abs"], 1.0, places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p50_frame_luma_diff"], 1.0 / 3.0, places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p95_frame_luma_diff"], 1.0 / 3.0, places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["max_frame_luma_diff"], 1.0 / 3.0, places=5)
        self.assertEqual(bl_ok["segments"]["scene-dim"]["worst_luma_port_frame"], 1)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["worst_frame_q3_frac"], 1.0, places=5)
        self.assertEqual(len(bl_ok["segments"]["scene-dim"]["channel_psnr_rgb"]), 3)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["channel_psnr_rgb"][1], 99.0, places=5)
        self.assertLess(bl_ok["segments"]["scene-dim"]["channel_psnr_rgb"][0], 50.0)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["min_channel_psnr_db"], bl_ok["segments"]["scene-dim"]["channel_psnr_rgb"][0], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["channel_psnr_spread_db"], 99.0 - bl_ok["segments"]["scene-dim"]["channel_psnr_rgb"][0], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p01_frame_psnr_db"], bl_ok["segments"]["scene-dim"]["p05_frame_psnr_db"], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p05_frame_psnr_db"], bl_ok["segments"]["scene-dim"]["p10_frame_psnr_db"], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p10_frame_psnr_db"], bl_ok["segments"]["scene-dim"]["p25_frame_psnr_db"], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p25_frame_psnr_db"], bl_ok["segments"]["scene-dim"]["p50_frame_psnr_db"], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p50_frame_psnr_db"], bl_ok["segments"]["scene-dim"]["p75_frame_psnr_db"], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p75_frame_psnr_db"], bl_ok["segments"]["scene-dim"]["p90_frame_psnr_db"], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p25_frame_mae"], bl_ok["segments"]["scene-dim"]["p50_frame_mae"], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p75_frame_mae"], bl_ok["segments"]["scene-dim"]["p90_frame_mae"], places=5)
        self.assertAlmostEqual(bl_ok["segments"]["scene-dim"]["p90_frame_mae"], bl_ok["segments"]["scene-dim"]["p95_frame_mae"], places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["psnr_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["min_channel_psnr_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["channel_psnr_spread_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["channel_mae_spread_delta"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p01_psnr_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p05_psnr_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p10_psnr_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p25_psnr_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p50_psnr_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p75_psnr_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p90_psnr_delta_db"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["exact_frac_delta"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p25_mae_delta"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p75_mae_delta"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p90_mae_delta"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p95_mae_delta"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p50_luma_diff_delta"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["p95_luma_diff_delta"], 0.0, places=5)
        self.assertAlmostEqual(bl_ok["baseline"]["segments"]["scene-dim"]["mean_rmse_delta"], 0.0, places=5)
        rmse_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                                "--snes-range", "dim:1:2:1", "--max-mean-rmse", "0.1", "--max-channel-mae", "0.5", "--max-channel-mae-spread", "0.5", "--max-p50-luma-diff", "0.1", "--max-p95-luma-diff", "0.1", "--max-frame-luma-diff", "0.1", "--max-p25-mae", "0.1", "--max-p75-mae", "0.1", "--max-p90-mae", "0.1", "--max-p99-mae", "0.1", "--min-peak-levels", "5", "--min-nonblack-frames", "2", "--min-channel-psnr", "60.0", "--max-channel-psnr-spread", "10.0", "--min-p01-psnr", "60.0", "--min-p05-psnr", "60.0", "--min-p10-psnr", "60.0", "--min-p25-psnr", "60.0", "--min-p50-psnr", "60.0", "--min-p75-psnr", "60.0", "--min-p90-psnr", "60.0", code=1)
        self.assertFalse(rmse_fail["thresholds"]["passed"])
        self.assertEqual(len(rmse_fail["thresholds"]["failures"]), 21)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p90-psnr-drop", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p25-mae-increase", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-peak-ratio-drift", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-audio-p50-rms-diff-increase", "10.0", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p75-psnr-drop", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p75-mae-increase", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p50-luma-diff-increase", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-active-rms-ratio-drift", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-audio-mean-rms-diff-increase", "10.0", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p25-psnr-drop", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p90-mae-increase", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p95-luma-diff-increase", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-rms-max-ratio-drift", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-audio-p95-rms-diff-increase", "10.0", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p10-psnr-drop", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-channel-mae-spread-increase", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-rms-p95-ratio-drift", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p01-psnr-drop", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-channel-psnr-spread-increase", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-rms-p50-ratio-drift", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p05-psnr-drop", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p50-psnr-drop", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-channel-psnr-drop", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-exact-frac-drop", "0.05", code=2)
        wq3_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                               "--snes-range", "both:0:0:2", "--min-worst-q3-frac", "0.5", code=1)
        self.assertFalse(wq3_fail["thresholds"]["passed"])
        self.assertIn("worst_frame_q3_frac", wq3_fail["thresholds"]["failures"][0])
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-p95-mae-increase", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-rmse-increase", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-rms-ratio-drift", "0.1", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-worst-psnr-drop", "1.0", code=2)
        q3_drop_base = self.root / "snes_q3_base.json"
        q3_doc = json.loads(snes_base.read_bytes())
        q3_doc["segments"]["scene-dim"]["pixel_fraction_after_3bit_quantization"] = 1.0
        q3_drop_base.write_text(json.dumps(q3_doc), encoding="ascii")
        q3_fail_bl = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-range", "scene-dim:0:0:1",
                                 "--snes-baseline", q3_drop_base, "--max-q3-frac-drop", "0.05", code=1)
        self.assertFalse(q3_fail_bl["baseline"]["passed"])
        self.assertIn("q3_frac dropped", q3_fail_bl["baseline"]["failures"][0])
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-q3-frac-drop", "0.05", code=2)
        # Tight --max-channel-bias fails cleanly when Red channel differs by 1.0
        cb_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb",
                              "--snes-range", "dim:1:2:1", "--max-channel-bias", "0.5", code=1)
        self.assertFalse(cb_fail["thresholds"]["passed"])
        # Synthetic higher-PSNR / lower-MAE baseline forces both PSNR drop and MAE increase failures (exit 1)
        high_base = self.root / "snes_high_base.json"
        high_doc = json.loads(snes_base.read_bytes())
        high_doc["segments"]["scene-dim"]["psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["min_channel_psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["channel_psnr_spread_db"] = 0.0
        high_doc["segments"]["scene-dim"]["channel_mae_spread"] = 0.0
        high_doc["segments"]["scene-dim"]["p01_frame_psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["p05_frame_psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["p10_frame_psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["p25_frame_psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["p50_frame_psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["p75_frame_psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["p90_frame_psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["worst_frame_psnr_db"] = 99.0
        high_doc["segments"]["scene-dim"]["mean_abs_channel_error_0_to_255"] = 0.0
        high_doc["segments"]["scene-dim"]["p25_frame_mae"] = 0.0
        high_doc["segments"]["scene-dim"]["p75_frame_mae"] = 0.0
        high_doc["segments"]["scene-dim"]["p90_frame_mae"] = 0.0
        high_doc["segments"]["scene-dim"]["p95_frame_mae"] = 0.0
        high_doc["segments"]["scene-dim"]["p50_frame_luma_diff"] = 0.0
        high_doc["segments"]["scene-dim"]["p95_frame_luma_diff"] = 0.0
        high_doc["segments"]["scene-dim"]["mean_rmse"] = 0.0
        high_doc["segments"]["scene-dim"]["pixel_fraction_exact"] = 1.0
        high_base.write_text(json.dumps(high_doc), encoding="ascii")
        bl_fail = self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                              "--snes-baseline", high_base, "--max-psnr-drop", "1.0", "--max-channel-psnr-drop", "1.0", "--max-channel-psnr-spread-increase", "1.0", "--max-channel-mae-spread-increase", "0.1", "--max-p01-psnr-drop", "1.0", "--max-p05-psnr-drop", "1.0", "--max-p10-psnr-drop", "1.0", "--max-p25-psnr-drop", "1.0", "--max-p50-psnr-drop", "1.0", "--max-p75-psnr-drop", "1.0", "--max-p90-psnr-drop", "1.0", "--max-worst-psnr-drop", "1.0", "--max-mae-increase", "0.1", "--max-p25-mae-increase", "0.1", "--max-p75-mae-increase", "0.1", "--max-p90-mae-increase", "0.1", "--max-p95-mae-increase", "0.1", "--max-p50-luma-diff-increase", "0.1", "--max-p95-luma-diff-increase", "0.1", "--max-rmse-increase", "0.1", "--max-exact-frac-drop", "0.1", code=1)
        self.assertFalse(bl_fail["baseline"]["passed"])
        self.assertEqual(len(bl_fail["baseline"]["failures"]), 21)
        # --max-psnr-drop / --max-mae-increase / --max-audio-corr-drop without --snes-baseline rejected
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-psnr-drop", "1.0", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-mae-increase", "0.5", code=2)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--max-audio-corr-drop", "0.01", code=2)
        # Verify --snes-summary-md Markdown parity export & overwrite refusal, plus --min-rms-ratio/--max-rms-ratio
        snes_md = self.root / "snes_summary.md"
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--snes-summary-md", snes_md)
        snes_md_txt = snes_md.read_text(encoding="utf-8")
        self.assertIn("# BootHush SNES Parity Report", snes_md_txt)
        self.assertIn("p50 PSNR", snes_md_txt)
        self.assertIn("p25 PSNR", snes_md_txt)
        self.assertIn("p01 PSNR", snes_md_txt)
        self.assertIn("Min Ch PSNR", snes_md_txt)
        self.assertIn("Ch Spread", snes_md_txt)
        self.assertIn("p90 MAE", snes_md_txt)
        self.assertIn("p95 Luma", snes_md_txt)
        self.assertIn("| `scene-dim` |", snes_md_txt)
        self.invoke("--compare-snes", ".", "--port-frames", "port.rgb", "--snes-scenes", scenes_file,
                    "--snes-summary-md", snes_md, code=2)
        rms_guest_md = self.root / "snes_guest_summary.md"
        rms_ok = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                             "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                             "--snes-audio", "--capture-seconds", "1",
                             "--min-rms-ratio", "0.0", "--max-rms-ratio", "10.0", "--min-rms-p10-ratio", "0.0", "--max-rms-p10-ratio", "10.0", "--min-rms-p25-ratio", "0.0", "--max-rms-p25-ratio", "10.0", "--min-rms-p50-ratio", "0.0", "--max-rms-p50-ratio", "10.0", "--min-rms-p95-ratio", "0.0", "--max-rms-p95-ratio", "10.0", "--min-rms-max-ratio", "0.0", "--max-rms-max-ratio", "10.0", "--min-peak-ratio", "0.0", "--max-peak-ratio", "10.0", "--min-audio-peak", "0", "--max-audio-peak", "32767", "--max-audio-mean-rms-diff", "32768.0", "--max-audio-p50-rms-diff", "32768.0", "--max-audio-max-rms-diff", "32768.0",
                             "--snes-summary-md", rms_guest_md)
        self.assertTrue(rms_ok["snes_comparison"]["thresholds"]["passed"])
        self.assertIn("rms_p10_ratio", rms_ok["snes_comparison"]["audio"])
        self.assertIn("rms_p25_ratio", rms_ok["snes_comparison"]["audio"])
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--snes-audio", "--capture-seconds", "1",
                    "--min-rms-p25-ratio", "2.0", "--max-rms-p25-ratio", "1.0", code=2)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--min-rms-p25-ratio", "0.1", code=2)
        p25r_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                                "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                                "--snes-audio", "--capture-seconds", "1", "--min-rms-p25-ratio", "9.5", code=1)
        self.assertFalse(p25r_fail["snes_comparison"]["thresholds"]["passed"])
        self.assertIn("min_rms_p25_ratio", p25r_fail["snes_comparison"]["thresholds"]["failures"][0])
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--snes-audio", "--capture-seconds", "1",
                    "--min-rms-p10-ratio", "2.0", "--max-rms-p10-ratio", "1.0", code=2)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--min-rms-p10-ratio", "0.1", code=2)
        p10r_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                                "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                                "--snes-audio", "--capture-seconds", "1", "--min-rms-p10-ratio", "9.5", code=1)
        self.assertFalse(p10r_fail["snes_comparison"]["thresholds"]["passed"])
        self.assertIn("min_rms_p10_ratio", p10r_fail["snes_comparison"]["thresholds"]["failures"][0])
        rms_guest_txt = rms_guest_md.read_text(encoding="utf-8")
        self.assertIn("p95_ratio", rms_guest_txt)
        self.assertIn("max_ratio", rms_guest_txt)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--snes-audio", "--capture-seconds", "1",
                    "--min-rms-max-ratio", "2.0", "--max-rms-max-ratio", "1.0", code=2)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--min-rms-max-ratio", "0.1", code=2)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--max-audio-max-rms-diff", "10.0", code=2)
        maxr_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                                "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                                "--snes-audio", "--capture-seconds", "1", "--min-rms-max-ratio", "9.5", code=1)
        self.assertFalse(maxr_fail["snes_comparison"]["thresholds"]["passed"])
        self.assertIn("min_rms_max_ratio", maxr_fail["snes_comparison"]["thresholds"]["failures"][0])
        self.assertIn("port_rms_p50", rms_ok["snes_comparison"]["audio"])
        self.assertIn("snes_rms_p50", rms_ok["snes_comparison"]["audio"])
        self.assertIn("rms_p50_ratio", rms_ok["snes_comparison"]["audio"])
        self.assertIn("rms_p95_ratio", rms_ok["snes_comparison"]["audio"])
        self.assertIn("rms_max_ratio", rms_ok["snes_comparison"]["audio"])
        self.assertIn("p50_frame_rms_diff", rms_ok["snes_comparison"]["audio"])
        self.assertIn("mean_frame_rms_diff", rms_ok["snes_comparison"]["audio"])
        self.assertIn("peak_ratio", rms_ok["snes_comparison"]["audio"])
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--snes-audio", "--capture-seconds", "1",
                    "--min-rms-p95-ratio", "2.0", "--max-rms-p95-ratio", "1.0", code=2)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--min-rms-p95-ratio", "0.1", code=2)
        p95r_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                                "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                                "--snes-audio", "--capture-seconds", "1", "--min-rms-p95-ratio", "9.5", code=1)
        self.assertFalse(p95r_fail["snes_comparison"]["thresholds"]["passed"])
        self.assertIn("min_rms_p95_ratio", p95r_fail["snes_comparison"]["thresholds"]["failures"][0])
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--snes-audio", "--capture-seconds", "1",
                    "--min-rms-p50-ratio", "2.0", "--max-rms-p50-ratio", "1.0", code=2)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--min-rms-p50-ratio", "0.1", code=2)
        p50r_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                                "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                                "--snes-audio", "--capture-seconds", "1", "--min-rms-p50-ratio", "9.5", code=1)
        self.assertFalse(p50r_fail["snes_comparison"]["thresholds"]["passed"])
        self.assertIn("min_rms_p50_ratio", p50r_fail["snes_comparison"]["thresholds"]["failures"][0])
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--snes-audio", "--capture-seconds", "1",
                    "--min-peak-ratio", "2.0", "--max-peak-ratio", "1.0", code=2)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--min-peak-ratio", "0.1", code=2)
        pr_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                              "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                              "--snes-audio", "--capture-seconds", "1", "--min-peak-ratio", "9.5", code=1)
        self.assertFalse(pr_fail["snes_comparison"]["thresholds"]["passed"])
        self.assertIn("min_peak_ratio", pr_fail["snes_comparison"]["thresholds"]["failures"][0])
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--snes-audio", "--capture-seconds", "1",
                    "--min-audio-peak", "5000", "--max-audio-peak", "1000", code=2)
        min_pk_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                                  "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                                  "--snes-audio", "--capture-seconds", "1", "--min-audio-peak", "32767", code=1)
        self.assertFalse(min_pk_fail["snes_comparison"]["thresholds"]["passed"])
        self.assertIn("min_audio_peak", min_pk_fail["snes_comparison"]["thresholds"]["failures"][0])
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--max-audio-mean-rms-diff", "10.0", code=2)
        # Verify --max-audio-peak fails cleanly when audio peak exceeds limit (or rejected without --snes-audio)
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--max-audio-peak", "100", code=2)
        if rms_ok["snes_comparison"]["audio"]["port_peak_sample"] > 0:
            pk_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                                  "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                                  "--snes-audio", "--capture-seconds", "1", "--max-audio-peak", "0", code=1)
            self.assertFalse(pk_fail["snes_comparison"]["thresholds"]["passed"])
            self.assertIn("max_audio_peak", pk_fail["snes_comparison"]["thresholds"]["failures"][0])
        rms_md_txt = rms_guest_md.read_text(encoding="utf-8")
        self.assertIn("- **Audio**:", rms_md_txt)
        self.assertIn("p50_ratio", rms_md_txt)
        self.assertIn("active_frac", rms_md_txt)
        self.assertIn("peak_ratio", rms_md_txt)
        rms_base = self.root / "snes_rms_base.json"
        rms_doc = dict(rms_ok["snes_comparison"])
        rms_doc["audio"] = dict(rms_doc["audio"], rms_ratio=2.5, rms_p95_ratio=2.5, rms_max_ratio=2.5, active_rms_ratio_median=2.5, peak_ratio=2.5, mean_frame_rms_diff=0.0, p50_frame_rms_diff=0.0, p95_frame_rms_diff=0.0)
        rms_base.write_text(json.dumps(rms_doc), encoding="ascii")
        rms_drift_fail = self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                                     "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                                     "--snes-audio", "--capture-seconds", "1",
                                     "--snes-baseline", rms_base, "--max-rms-ratio-drift", "0.1", "--max-rms-p95-ratio-drift", "0.1", "--max-rms-max-ratio-drift", "0.1", "--max-active-rms-ratio-drift", "0.1", "--max-peak-ratio-drift", "0.1", "--max-audio-mean-rms-diff-increase", "0.0", "--max-audio-p50-rms-diff-increase", "0.0", "--max-audio-p95-rms-diff-increase", "0.0", code=1)
        self.assertFalse(rms_drift_fail["snes_comparison"]["baseline"]["passed"])
        self.assertGreaterEqual(len(rms_drift_fail["snes_comparison"]["baseline"]["failures"]), 5)
        self.assertIn("rms_ratio_delta", rms_drift_fail["snes_comparison"]["baseline"]["failures"][0])
        self.assertIn("rms_p95_ratio_delta", rms_drift_fail["snes_comparison"]["baseline"]["failures"][1])
        self.assertIn("rms_max_ratio_delta", rms_drift_fail["snes_comparison"]["baseline"]["failures"][2])
        self.assertIn("active_rms_ratio_median_delta", rms_drift_fail["snes_comparison"]["baseline"]["failures"][3])
        self.assertIn("peak_ratio_delta", rms_drift_fail["snes_comparison"]["baseline"]["failures"][4])
        # Invalid min > max RMS ratio rejected
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-scenes", scenes_file,
                    "--snes-audio", "--capture-seconds", "1",
                    "--min-rms-ratio", "2.0", "--max-rms-ratio", "1.0", code=2)
        # Refuse to overwrite existing --snes-csv
        self.invoke(*self.guest(40000), "--warp-idle", "--idle-labels", "labels.json",
                    "--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:2",
                    "--snes-csv", csv_path, code=2)

    def test_binary_reference_stream(self):
        video = (self.root / "frames.rgb").read_bytes()
        pcm = (self.root / "audio.pcm").read_bytes()
        packets = [video[i*len(RED):(i+1)*len(RED)] + pcm[i*2940:(i+1)*2940] for i in range(3)]
        guest = self.guest(52000) + IDLE
        ranges = ["--snes-range", "full:0:0:3", "--snes-range", "end:1:1:2"]

        def pipe(blob, *extra, fail=False):
            result = subprocess.run([self.exe, *guest, "--compare-snes", "-", *ranges, *extra],
                                    cwd=self.root, timeout=10, input=blob, capture_output=True)
            self.assertEqual(bool(result.returncode), fail, result.stdout[:250])
            report = json.loads(result.stdout)
            if fail:
                self.assertEqual(report["status"], "error")
                return
            self.assertEqual(report["status"], "guest_time_limit")
            return report["snes_comparison"]

        blob = b"".join(packets)
        disk = self.invoke(*guest, "--compare-snes", ".", *ranges, "--snes-audio", "--capture-seconds", "1")
        live = pipe(blob, "--snes-audio", "--capture-seconds", "1")
        for field in ("segments", "audio"):
            self.assertEqual(disk["snes_comparison"][field], live[field])
        self.assertEqual(live["segments"]["full"]["worst_port_frame"], 0)
        self.assertNotIn("first_different_port_frame", live["segments"]["end"])
        sampled = pipe(packets[0]+packets[2], "--snes-stride", "2", "--skip-audio")
        self.assertEqual(sampled["segments"]["full"]["frames_compared"], 2)
        self.assertEqual(sampled["segments"]["end"]["frames_compared"], 1)
        for invalid in (blob[:-1], blob+b"x", b""):
            pipe(invalid, fail=True)
        pipe(b"", "--snes-stride", "2", "--snes-audio", fail=True)
        pipe(b"", "--snes-range", "displaced:0:1:1", fail=True)

    def test_delayed_pipe_fragments(self):
        # Force empty-pipe waits both within and between packets. A sleeping
        # producer must not cause the reader to lose a partial sample.
        packet = RED + bytes(2940)
        fixture = self.root / "delayed.bin"
        fixture.write_bytes(packet)
        script = """import sys, time
from pathlib import Path
packet = Path(sys.argv[1]).read_bytes()
for _ in range(3):
    for chunk in (packet[:4097], packet[4097:]):
        time.sleep(.003)
        sys.stdout.buffer.write(chunk)
        sys.stdout.buffer.flush()
"""
        port = self.guest(52000)[2:] + ["--skip-audio"]
        for opt in ("--board", "--images", "--input"):
            i = port.index(opt) + 1
            port[i] = self.root / port[i]
        result = BootHush(self.exe).dual_playthrough(
            [sys.executable, "-B", "-c", script, fixture], port, timeout=10)
        segments = result["snes_comparison"]["segments"]
        self.assertEqual(len(segments), 1)
        stats = next(iter(segments.values()))
        self.assertEqual(stats["frames_compared"], 3)
        self.assertEqual(stats["pixel_fraction_exact"], 1)

    def test_parallel_suite(self):
        cases = [dict(name=f"stop-{us}", argv=self.guest(us)[2:] + IDLE + ["--skip-media"],
                      expect=dict(status="guest_time_limit", inspections=[dict(bytes=value+"08"),
                                                                         dict(bytes=value)]))
                 for us, value in [(40000, "02"), (70000, "04")]]
        cases.append(dict(name="bad-option", argv=["--bad-option"], exit_code=2,
                          expect=dict(status="error", error_code="invalid_arguments")))

        def verify(code):
            path = self.root / "suite.json"
            path.write_text(json.dumps(dict(schema_version="boothush.verify_suite.v1", cases=cases)),
                            encoding="ascii")
            return self.invoke("--verify-suite", path, "--jobs", "2", code=code)

        result = verify(0)
        self.assertEqual((result["status"], result["passed"], result["jobs"]), ("passed", 3, 2))
        self.assertEqual([item["name"] for item in result["cases"]], [case["name"] for case in cases])
        self.assertTrue(all(item["elapsed_ms"] >= 0 for item in result["cases"]))
        cases[0]["expect"]["inspections"][1]["bytes"] = "ff"
        failed = verify(1)
        self.assertEqual((failed["status"], failed["failed"]), ("failed", 1))
        self.assertTrue(failed["cases"][0]["errors"])
        cases[0]["argv"].extend(["--video-rgb", "unsafe.rgb"])
        verify(2)
        self.assertFalse((self.root / "unsafe.rgb").exists())

        # Verify tolerance matchers ($gte, $lte, $gt, $lt, $between, $ne, $contains,
        # $prefix, $suffix, $len, $in), --list, --filter, --report, --junit and --fail-fast.
        matcher_cases = [
            dict(name="match-ok", tags=["smoke", "fast"], argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status={"$type": "string", "$in": ["guest_time_limit", "completed"], "$not_in": ["error", "timeout"], "$not": "error", "$any": ["completed", {"$prefix": "guest_"}], "$all": [{"$prefix": "guest_"}, {"$suffix": "_limit"}], "$contains_all": ["guest", "time", "limit"], "$prefix": "guest_", "$suffix": "_limit", "$not_contains": "error"},
                             error={"$exists": False},
                             devices={"$type": "object"},
                             ticks_completed={"$type": "int", "$exists": True, "$gt": 0, "$lt": 500000, "$between": [1, 500000], "$approx": [250000, 250000]},
                             warp=dict(jumps={"$type": "number", "$gte": 1}, cycles={"$gt": 0}),
                             inspections={"$type": "array", "$len": 2, "$every": {"bytes": {"$type": "string", "$min_len": 2}}, "$some": {"bytes": {"$contains": "08", "$hex_mask": [1, 8, 8], "$hex_u16_be": [0, {"$gte": 520}], "$hex_u16_le": [0, 2050]}}})),
            dict(name="match-fail-range", tags=["regression"], argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="guest_time_limit", warp=dict(jumps={"$lte": 0}))),
            dict(name="match-after-fail", tags=["smoke"], argv=self.guest(70000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="guest_time_limit")),
        ]
        mpath = self.root / "matcher_suite.json"
        mpath.write_text(json.dumps(dict(schema_version="boothush.verify_suite.v1", cases=matcher_cases)),
                         encoding="ascii")
        # Verify --list with --filter, --exclude and --tag enumerates matched cases without executing them
        listed = self.invoke("--verify-suite", mpath, "--list", "--filter", "match-")
        self.assertEqual((listed["schema_version"], listed["count"], listed["cases"]),
                         ("boothush.verify_list.v1", 3, ["match-ok", "match-fail-range", "match-after-fail"]))
        self.assertEqual(listed["tags_count"], {"fast": 1, "regression": 1, "smoke": 2})
        tagged_list = self.invoke("--verify-suite", mpath, "--list", "--tag", "smoke")
        self.assertEqual((tagged_list["count"], tagged_list["tags"], tagged_list["cases"]),
                         (2, ["smoke"], ["match-ok", "match-after-fail"]))
        multi_tag = self.invoke("--verify-suite", mpath, "--tag", "smoke", "--tag", "fast")
        self.assertEqual((multi_tag["status"], multi_tag["passed"], multi_tag["tags"]), ("passed", 1, ["smoke", "fast"]))
        excl_tag = self.invoke("--verify-suite", mpath, "--list", "--tag", "smoke", "--exclude-tag", "fast")
        self.assertEqual((excl_tag["count"], excl_tag["exclude_tags"], excl_tag["cases"]),
                         (1, ["fast"], ["match-after-fail"]))
        ng_list = self.invoke("--verify-suite", mpath, "--list", "--name-glob", "match-*-*")
        self.assertEqual((ng_list["count"], ng_list["name_glob"], ng_list["cases"]),
                         (2, "match-*-*", ["match-fail-range", "match-after-fail"]))
        eg_list = self.invoke("--verify-suite", mpath, "--list", "--exclude-glob", "match-*-*")
        self.assertEqual((eg_list["count"], eg_list["exclude_glob"], eg_list["cases"]),
                         (1, "match-*-*", ["match-ok"]))
        excl = self.invoke("--verify-suite", mpath, "--list", "--filter", "match-", "--exclude", "fail")
        self.assertEqual((excl["count"], excl["exclude"], excl["cases"]), (1, "fail", ["match-ok"]))
        rep_out = self.root / "filtered_report.json"
        junit_out = self.root / "filtered.xml"
        filt = self.invoke("--verify-suite", mpath, "--filter", "match-", "--exclude", "fail", "--repeat", "2",
                           "--report", rep_out, "--junit", junit_out)
        self.assertEqual((filt["status"], filt["passed"], filt["failed"], filt["filter"], filt["exclude"], filt["repeat"]),
                         ("passed", 1, 0, "match-", "fail", 2))
        self.assertEqual((filt["cases"][0]["repeats"], filt["cases"][0]["deterministic"]), (2, True))
        self.assertEqual((filt["summary"]["executed"], filt["summary"]["slowest_case"]), (1, "match-ok"))
        self.assertEqual(filt["summary"]["by_tag"]["smoke"]["passed"], 1)
        self.assertEqual(filt["summary"]["by_tag"]["fast"]["passed"], 1)
        self.assertGreaterEqual(filt["summary"]["max_ms"], filt["summary"]["min_ms"])
        self.assertEqual(filt, json.loads(rep_out.read_bytes()))
        # --list cannot be combined with --repeat
        self.invoke("--verify-suite", mpath, "--list", "--repeat", "2", code=2)
        import xml.etree.ElementTree as ET
        tree = ET.fromstring(junit_out.read_text(encoding="utf-8"))
        self.assertEqual((tree.tag, tree.attrib["tests"], tree.attrib["failures"], tree.attrib["skipped"]),
                         ("testsuite", "1", "0", "0"))
        self.assertEqual((tree.find("testcase").attrib["name"], tree.find("testcase").attrib["classname"]),
                         ("match-ok", "smoke"))
        # Refusing to overwrite existing --report or --junit
        self.invoke("--verify-suite", mpath, "--filter", "match-ok", "--report", rep_out, code=2)
        self.invoke("--verify-suite", mpath, "--filter", "match-ok", "--junit", junit_out, code=2)
        # Filter matching zero cases fails with exit 2
        self.invoke("--verify-suite", mpath, "--filter", "no-such-case", code=2)
        # Fail-fast with 1 job runs match-ok, fails match-fail-range, skips match-after-fail, writes JUnit XML
        ff_xml = self.root / "failfast.xml"
        ff = self.invoke("--verify-suite", mpath, "--jobs", "1", "--fail-fast", "--junit", ff_xml, code=1)
        self.assertEqual((ff["status"], ff["passed"], ff["failed"], ff["skipped"]), ("failed", 1, 1, 1))
        self.assertEqual(ff["cases"][2]["status"], "skipped")
        self.assertTrue(ff["cases"][2]["skipped"])
        ff_tree = ET.fromstring(ff_xml.read_text(encoding="utf-8"))
        self.assertEqual((ff_tree.attrib["tests"], ff_tree.attrib["failures"], ff_tree.attrib["skipped"]),
                         ("3", "1", "1"))
        self.assertIsNotNone(ff_tree.findall("testcase")[1].find("failure"))
        self.assertIsNotNone(ff_tree.findall("testcase")[2].find("skipped"))
        # Verify --baseline diffing (regressions, fixed, added, removed, timing delta)
        base_rep = self.root / "baseline_rep.json"
        base_cases = [
            dict(name="keep-pass", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="guest_time_limit")),
            dict(name="will-regress", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="guest_time_limit")),
            dict(name="will-fix", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="completed")),
            dict(name="will-remove", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="guest_time_limit")),
        ]
        bpath = self.root / "base_suite.json"
        bpath.write_text(json.dumps(dict(schema_version="boothush.verify_suite.v1", cases=base_cases)),
                         encoding="ascii")
        self.invoke("--verify-suite", bpath, "--report", base_rep, code=1)
        cur_cases = [
            dict(name="keep-pass", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="guest_time_limit")),
            dict(name="will-regress", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="completed")),
            dict(name="will-fix", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="guest_time_limit")),
            dict(name="newly-added", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                 expect=dict(status="guest_time_limit")),
        ]
        cpath = self.root / "cur_suite.json"
        cpath.write_text(json.dumps(dict(schema_version="boothush.verify_suite.v1", cases=cur_cases)),
                         encoding="ascii")
        diff_res = self.invoke("--verify-suite", cpath, "--baseline", base_rep, "--fail-on-regressions", code=1)
        self.assertEqual(diff_res["baseline"]["regressions"], ["will-regress"])
        self.assertTrue(diff_res["baseline"]["fail_on_regressions"])
        self.assertFalse(diff_res["baseline"]["regressions_passed"])
        self.assertEqual(diff_res["baseline"]["fixed"], ["will-fix"])
        self.assertEqual(diff_res["baseline"]["added"], ["newly-added"])
        self.assertEqual(diff_res["baseline"]["removed"], ["will-remove"])
        self.assertIsInstance(diff_res["baseline"]["elapsed_delta_ms"], (int, float))
        self.assertGreater(diff_res["baseline"]["elapsed_ratio"], 0)
        self.invoke("--verify-suite", cpath, "--fail-on-regressions", code=2)
        self.invoke("--verify-suite", cpath, "--list", "--baseline", base_rep, "--fail-on-regressions", code=2)
        # Verify --max-slowdown triggers exit 1 when a baseline case regresses in runtime
        slow_base = self.root / "slow_base.json"
        slow_base.write_text(json.dumps(dict(
            schema_version="boothush.verify_report.v1", status="passed", elapsed_ms=30.0,
            cases=[dict(name="keep-pass", passed=True, elapsed_ms=25.0)])), encoding="ascii")
        slow_suite = self.root / "slow_suite.json"
        slow_suite.write_text(json.dumps(dict(
            schema_version="boothush.verify_suite.v1",
            cases=[dict(name="keep-pass", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                        expect=dict(status="guest_time_limit"))])), encoding="ascii")
        perf_ok = self.invoke("--verify-suite", slow_suite, "--baseline", slow_base, "--max-slowdown", "99.0", "--max-baseline-elapsed-ratio", "99.0", "--max-baseline-elapsed-delta-ms", "60000")
        self.assertTrue(perf_ok["baseline"]["perf_passed"])
        self.assertTrue(perf_ok["baseline"]["wall_perf_passed"])
        self.assertTrue(perf_ok["baseline"]["wall_delta_passed"])
        self.assertEqual(perf_ok["baseline"]["max_baseline_elapsed_delta_ms"], 60000)
        # --max-slowdown / --max-baseline-elapsed-ratio / --max-baseline-elapsed-delta-ms without --baseline rejected; tight wall ratio/delta fail exit 1
        self.invoke("--verify-suite", slow_suite, "--max-slowdown", "2.0", code=2)
        self.invoke("--verify-suite", slow_suite, "--max-baseline-elapsed-ratio", "2.0", code=2)
        self.invoke("--verify-suite", slow_suite, "--max-baseline-elapsed-delta-ms", "100", code=2)
        self.invoke("--verify-suite", slow_suite, "--list", "--baseline", slow_base, "--max-baseline-elapsed-ratio", "2.0", code=2)
        self.invoke("--verify-suite", slow_suite, "--list", "--baseline", slow_base, "--max-baseline-elapsed-delta-ms", "100", code=2)
        tiny_base = self.root / "tiny_base.json"
        tiny_base.write_text(json.dumps(dict(
            schema_version="boothush.verify_report.v1", status="passed", elapsed_ms=0.01,
            cases=[dict(name="keep-pass", passed=True, elapsed_ms=0.01)])), encoding="ascii")
        wall_fail = self.invoke("--verify-suite", slow_suite, "--baseline", tiny_base, "--max-baseline-elapsed-ratio", "1.0", "--max-baseline-elapsed-delta-ms", "0", code=1)
        self.assertFalse(wall_fail["baseline"]["wall_perf_passed"])
        self.assertFalse(wall_fail["baseline"]["wall_delta_passed"])
        # --list cannot be combined with --baseline; invalid baseline fails with exit 2
        self.invoke("--verify-suite", cpath, "--list", "--baseline", base_rep, code=2)
        self.invoke("--verify-suite", cpath, "--baseline", mpath, code=2)

        # Verify --max-failures 2 runs until 2 failures then skips remaining cases
        mf_cases = [
            dict(name="mf-f1", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"], expect=dict(status="completed")),
            dict(name="mf-ok", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"], expect=dict(status="guest_time_limit")),
            dict(name="mf-f2", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"], expect=dict(status="completed")),
            dict(name="mf-skip", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"], expect=dict(status="guest_time_limit")),
        ]
        mfpath = self.root / "mf_suite.json"
        mfpath.write_text(json.dumps(dict(schema_version="boothush.verify_suite.v1", cases=mf_cases)), encoding="ascii")
        mf = self.invoke("--verify-suite", mfpath, "--jobs", "1", "--max-failures", "2", "--max-skipped", "0", code=1)
        self.assertEqual((mf["status"], mf["passed"], mf["failed"], mf["skipped"], mf["max_skipped"]), ("failed", 1, 2, 1, 0))
        self.assertTrue(mf["cases"][3]["skipped"])
        self.invoke("--verify-suite", mfpath, "--list", "--max-skipped", "0", code=2)
        lim_list = self.invoke("--verify-suite", mfpath, "--list", "--sort-cases", "name", "--limit", "2")
        self.assertEqual((lim_list["limit"], lim_list["count"], lim_list["cases"]), (2, 2, ["mf-f1", "mf-f2"]))
        off_list = self.invoke("--verify-suite", mfpath, "--list", "--sort-cases", "name", "--offset", "1", "--limit", "2")
        self.assertEqual((off_list["offset"], off_list["limit"], off_list["count"], off_list["cases"]), (1, 2, 2, ["mf-f2", "mf-ok"]))
        self.invoke("--verify-suite", mfpath, "--list", "--offset", "99", code=2)
        lim_run = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--offset", "1", "--limit", "1", "--min-executed", "1", "--retries", "1", "--max-flaky", "0")
        self.assertEqual((lim_run["status"], lim_run["passed"], lim_run["offset"], lim_run["limit"], lim_run["min_executed"], lim_run["max_flaky"]), ("passed", 1, 1, 1, 1, 0))
        me_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--limit", "1", "--min-executed", "2", code=1)
        self.assertEqual((me_fail["status"], me_fail["passed"], me_fail["min_executed"]), ("failed", 1, 2))
        self.invoke("--verify-suite", mfpath, "--list", "--min-executed", "1", code=2)
        self.invoke("--verify-suite", mfpath, "--sort-cases", "baseline-slowest", code=2)
        lpt_base = self.root / "lpt_base.json"
        lpt_base.write_text(json.dumps(dict(
            schema_version="boothush.verify_report.v1", status="passed", elapsed_ms=100.0,
            cases=[
                dict(name="mf-ok", passed=True, elapsed_ms=10.0),
                dict(name="mf-skip", passed=True, elapsed_ms=90.0),
            ])), encoding="ascii")
        lpt_run = self.invoke("--verify-suite", mfpath, "--exclude", "mf-f", "--baseline", lpt_base, "--sort-cases", "baseline-slowest", "--max-baseline-slowdowns", "0")
        self.assertEqual([c["name"] for c in lpt_run["cases"]], ["mf-skip", "mf-ok"])
        self.assertEqual(lpt_run["sort_cases"], "baseline-slowest")
        self.assertEqual(lpt_run["baseline"]["max_baseline_slowdowns"], 0)
        self.assertTrue(lpt_run["baseline"]["slowdowns_count_passed"])
        spt_run = self.invoke("--verify-suite", mfpath, "--exclude", "mf-f", "--baseline", lpt_base, "--sort-cases", "baseline-fastest")
        self.assertEqual([c["name"] for c in spt_run["cases"]], ["mf-ok", "mf-skip"])
        self.assertEqual(spt_run["sort_cases"], "baseline-fastest")
        self.invoke("--verify-suite", mfpath, "--sort-cases", "baseline-fastest", code=2)
        self.invoke("--verify-suite", mfpath, "--max-baseline-slowdowns", "0", code=2)
        self.invoke("--verify-suite", mfpath, "--list", "--max-baseline-slowdowns", "0", code=2)
        self.invoke("--verify-suite", mfpath, "--max-flaky", "1", code=2)
        self.invoke("--verify-suite", mfpath, "--retries", "1", "--fail-on-flaky", "--max-flaky", "1", code=2)
        self.invoke("--verify-suite", mfpath, "--list", "--max-flaky", "1", code=2)
        self.invoke("--verify-suite", mfpath, "--fail-fast", "--max-failures", "2", code=2)
        self.invoke("--verify-suite", mfpath, "--list", "--max-failures", "2", code=2)
        # Verify --shard K/N deterministic partitioning across shards (1/2 + 2/2 == all cases)
        sh1 = self.invoke("--verify-suite", mfpath, "--list", "--shard", "1/2")
        sh2 = self.invoke("--verify-suite", mfpath, "--list", "--shard", "2/2")
        self.assertEqual((sh1["shard"], sh1["cases"]), ([1, 2], ["mf-f1", "mf-f2"]))
        self.assertEqual((sh2["shard"], sh2["cases"]), ([2, 2], ["mf-ok", "mf-skip"]))
        sh_run = self.invoke("--verify-suite", mfpath, "--shard", "2/2")
        self.assertEqual((sh_run["status"], sh_run["passed"], sh_run["shard"]), ("passed", 2, [2, 2]))
        self.invoke("--verify-suite", mfpath, "--list", "--shard", "3/2", code=2)
        # Verify --max-elapsed-ms wall-clock budget, --slowest N ranking, and --summary-md Markdown export
        md_out = self.root / "suite_summary.md"
        csv_out = self.root / "suite_timings.csv"
        bud_ok = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--min-passed", "2", "--min-pass-rate", "1.0", "--max-elapsed-ms", "60000",
                             "--max-total-case-ms", "60000", "--max-case-p95-ms", "30000", "--max-mean-case-ms", "30000", "--max-case-median-ms", "30000", "--max-case-stddev-ms", "30000", "--max-case-iqr-ms", "30000", "--min-speedup", "0.1",
                             "--case-max-ms", "30000", "--slowest", "2", "--summary-md", md_out, "--csv", csv_out)
        self.assertEqual((bud_ok["status"], bud_ok["min_passed"], bud_ok["pass_rate_passed"], bud_ok["summary"]["pass_rate"]), ("passed", 2, True, 1.0))
        self.assertGreaterEqual(bud_ok["summary"]["stddev_ms"], 0.0)
        self.assertGreaterEqual(bud_ok["summary"]["iqr_ms"], 0.0)
        self.assertAlmostEqual(bud_ok["summary"]["iqr_ms"], bud_ok["summary"]["p75_ms"] - bud_ok["summary"]["p25_ms"], places=5)
        self.assertTrue(bud_ok["budget"]["case_stddev_passed"])
        self.assertTrue(bud_ok["budget"]["case_iqr_passed"])
        self.assertIn("stddev `", md_out.read_text(encoding="utf-8"))
        self.assertIn("iqr `", md_out.read_text(encoding="utf-8"))
        self.assertIn("Case Stddev Budget", md_out.read_text(encoding="utf-8"))
        self.assertIn("Case IQR Budget", md_out.read_text(encoding="utf-8"))
        self.invoke("--verify-suite", mfpath, "--list", "--max-case-stddev-ms", "5000", code=2)
        self.invoke("--verify-suite", mfpath, "--list", "--max-case-iqr-ms", "5000", code=2)
        if bud_ok["summary"]["stddev_ms"] > 0.0:
            sd_b_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--max-case-stddev-ms", "0.0", code=1)
            self.assertEqual(sd_b_fail["status"], "failed")
            self.assertFalse(sd_b_fail["budget"]["case_stddev_passed"])
        if bud_ok["summary"]["iqr_ms"] > 0.0:
            iqr_b_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--max-case-iqr-ms", "0.0", code=1)
            self.assertEqual(iqr_b_fail["status"], "failed")
            self.assertFalse(iqr_b_fail["budget"]["case_iqr_passed"])
        mpr_fail = self.invoke("--verify-suite", mfpath, "--limit", "2", "--min-pass-rate", "0.75", code=1)
        self.assertEqual((mpr_fail["status"], mpr_fail["pass_rate_passed"]), ("failed", False))
        self.assertAlmostEqual(mpr_fail["summary"]["pass_rate"], 0.5, places=5)
        self.invoke("--verify-suite", mfpath, "--list", "--min-pass-rate", "0.5", code=2)
        mp_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--min-passed", "3", code=1)
        self.assertEqual((mp_fail["status"], mp_fail["passed"], mp_fail["min_passed"]), ("failed", 2, 3))
        self.invoke("--verify-suite", mfpath, "--list", "--min-passed", "1", code=2)
        self.assertEqual(bud_ok["case_max_ms"], 30000)
        self.assertTrue(bud_ok["budget"]["passed"])
        self.assertEqual(bud_ok["budget"]["max_elapsed_ms"], 60000)
        self.assertEqual(bud_ok["budget"]["max_total_case_ms"], 60000)
        self.assertEqual(bud_ok["budget"]["max_case_p95_ms"], 30000)
        self.assertEqual(bud_ok["budget"]["max_mean_case_ms"], 30000)
        self.assertEqual(bud_ok["budget"]["max_case_median_ms"], 30000)
        self.assertAlmostEqual(bud_ok["budget"]["min_speedup"], 0.1, places=5)
        sp_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--min-speedup", "64.0", code=1)
        self.assertEqual(sp_fail["status"], "failed")
        self.assertFalse(sp_fail["budget"]["passed"])
        self.invoke("--verify-suite", mfpath, "--list", "--min-speedup", "1.0", code=2)
        med_b_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--max-case-median-ms", "1", code=1)
        self.assertEqual(med_b_fail["status"], "failed")
        self.assertFalse(med_b_fail["budget"]["passed"])
        self.invoke("--verify-suite", mfpath, "--list", "--max-case-median-ms", "5000", code=2)
        mean_b_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--max-mean-case-ms", "1", code=1)
        self.assertEqual(mean_b_fail["status"], "failed")
        self.assertFalse(mean_b_fail["budget"]["passed"])
        self.invoke("--verify-suite", mfpath, "--list", "--max-mean-case-ms", "5000", code=2)
        p95_b_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--max-case-p95-ms", "1", code=1)
        self.assertEqual(p95_b_fail["status"], "failed")
        self.assertFalse(p95_b_fail["budget"]["passed"])
        self.invoke("--verify-suite", mfpath, "--list", "--max-case-p95-ms", "5000", code=2)
        self.assertGreaterEqual(bud_ok["summary"]["p95_ms"], bud_ok["summary"]["mean_ms"] - 1e-6)
        self.assertGreaterEqual(bud_ok["summary"]["mean_ms"], bud_ok["summary"]["min_ms"] - 1e-6)
        self.assertLessEqual(bud_ok["summary"]["p95_ms"], bud_ok["summary"]["max_ms"] + 1e-6)
        cpu_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--max-total-case-ms", "1", code=1)
        self.assertEqual(cpu_fail["status"], "failed")
        self.assertFalse(cpu_fail["budget"]["passed"])
        self.assertEqual(cpu_fail["budget"]["max_total_case_ms"], 1)
        self.invoke("--verify-suite", mfpath, "--list", "--max-total-case-ms", "5000", code=2)
        csv_lines = csv_out.read_text(encoding="utf-8").strip().splitlines()
        self.assertEqual(len(csv_lines), 3)
        self.assertEqual(csv_lines[0], "name,status,passed,skipped,exit_code,elapsed_ms,tags")
        self.assertTrue(csv_lines[1].startswith("mf-ok,guest_time_limit,1,0,0,"))
        self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--csv", csv_out, code=2)
        self.invoke("--verify-suite", mfpath, "--list", "--csv", self.root / "bad.csv", code=2)
        # Per-case SLA gate (--case-max-ms 1) fails individual slow cases cleanly
        cmax_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--case-max-ms", "1", code=1)
        self.assertEqual(cmax_fail["status"], "failed")
        self.assertIn("case_max_ms", cmax_fail["cases"][0]["errors"][0])
        self.invoke("--verify-suite", mfpath, "--list", "--case-max-ms", "5000", code=2)
        sc = bud_ok["summary"]["slowest_cases"]
        self.assertEqual(len(sc), 2)
        self.assertGreaterEqual(sc[0]["elapsed_ms"], sc[1]["elapsed_ms"])
        md_text = md_out.read_text(encoding="utf-8")
        self.assertIn("# BootHush Verification Summary", md_text)
        self.assertIn("**Pass Rate**: 100.00%", md_text)
        self.assertIn("p95 `", md_text)
        self.assertIn("Case p95 Budget", md_text)
        self.assertIn("Case Mean Budget", md_text)
        self.assertIn("Case Median Budget", md_text)
        self.assertIn("Parallel Speedup Budget", md_text)
        self.assertIn("## Slowest Cases", md_text)
        self.assertIn("| 1 | `", md_text)
        self.assertIn("| `mf-ok` | PASS |", md_text)
        # Verify --junit-suite-name customizes JUnit <testsuite name="..."> and rejects misuse
        j_custom = self.root / "custom_junit.xml"
        self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--junit", j_custom, "--junit-suite-name", "my-custom-suite")
        self.assertIn('name="my-custom-suite"', j_custom.read_text(encoding="utf-8"))
        self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--junit-suite-name", "orphan", code=2)
        self.invoke("--verify-suite", mfpath, "--list", "--junit-suite-name", "orphan", code=2)
        # Refusing to overwrite existing --summary-md and rejecting with --list
        self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--summary-md", md_out, code=2)
        self.invoke("--verify-suite", mfpath, "--list", "--summary-md", self.root / "bad.md", code=2)
        self.invoke("--verify-suite", mfpath, "--list", "--slowest", "2", code=2)
        bud_fail = self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--max-elapsed-ms", "1", code=1)
        self.assertEqual(bud_fail["status"], "failed")
        self.assertFalse(bud_fail["budget"]["passed"])
        self.invoke("--verify-suite", mfpath, "--list", "--max-elapsed-ms", "5000", code=2)
        # Verify --only-failed reruns only previously failed cases (and cleanly returns 0 cases on a green report)
        of_list = self.invoke("--verify-suite", cpath, "--list", "--only-failed", base_rep)
        self.assertEqual((of_list["count"], of_list["cases"]), (1, ["will-fix"]))
        of_rerun = self.invoke("--verify-suite", cpath, "--only-failed", base_rep)
        self.assertEqual((of_rerun["status"], of_rerun["passed"], of_rerun["failed"]), ("passed", 1, 0))
        self.assertEqual([c["name"] for c in of_rerun["cases"]], ["will-fix"])
        green_rep = self.root / "green_rep.json"
        self.invoke("--verify-suite", mfpath, "--shard", "2/2", "--report", green_rep)
        of_empty = self.invoke("--verify-suite", mfpath, "--only-failed", green_rep)
        self.assertEqual((of_empty["status"], of_empty["passed"], of_empty["failed"], of_empty["cases"]),
                         ("passed", 0, 0, []))
        # Invalid --only-failed report rejected; wrong $type fails cleanly
        self.invoke("--verify-suite", mfpath, "--only-failed", mpath, code=2)
        type_bad = self.root / "type_bad.json"
        type_bad.write_text(json.dumps(dict(
            schema_version="boothush.verify_suite.v1",
            cases=[dict(name="bad-type", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                        expect=dict(status="guest_time_limit", ticks_completed={"$type": "string"}))])), encoding="ascii")
        tb_res = self.invoke("--verify-suite", type_bad, code=1)
        self.assertIn("expected JSON type string", tb_res["cases"][0]["errors"][0])
        not_bad = self.root / "not_bad.json"
        not_bad.write_text(json.dumps(dict(
            schema_version="boothush.verify_suite.v1",
            cases=[dict(name="bad-not", argv=self.guest(40000)[2:] + IDLE + ["--skip-media"],
                        expect=dict(status={"$not": "guest_time_limit"}))])), encoding="ascii")
        nb_res = self.invoke("--verify-suite", not_bad, code=1)
        self.assertIn("expected value not to match", nb_res["cases"][0]["errors"][0])

        # Verify $hex_u32_be, $hex_u32_le and $hex_ascii RAM matchers (pass & clean mismatch)
        hex32_suite = self.root / "hex32_suite.json"
        hex32_argv = self.guest(40000)[2:] + IDLE + [
            "--skip-media", "--overlay", "genesis.work_ram_64k:0x40:50444f4b",
            "--inspect-bank", "genesis.work_ram_64k:0x40:4",
        ]
        hex32_suite.write_text(json.dumps(dict(
            schema_version="boothush.verify_suite.v1",
            cases=[dict(name="hex32-ok", tags=["alpha", "common"], argv=hex32_argv, expect=dict(
                status={"$glob": "guest_*_l?mit"},
                warp={"$has_keys": ["jumps", "cycles"]},
                inspections={"$count": [dict(bytes={
                    "$hex_eq": "5044 4F4B",
                    "$hex_u8": [0, 0x50],
                    "$hex_bits_set": [0, 0x50],
                    "$hex_bits_clear": [0, 0xAF],
                    "$hex_u32_be": [0, 0x50444F4B],
                    "$hex_u32_le": [0, 0x4B4F4450],
                    "$hex_ascii": [0, 4, "PDOK"],
                }), 1]},
            )), dict(name="hex32-nested", tags=["beta", "common"], argv=hex32_argv, expect=dict(
                status="guest_time_limit",
                inspections={"$some": dict(bytes={
                    "$hex_u8": [3, {"$gte": 0x40, "$lte": 0x50}],
                    "$hex_u32_be": [0, {"$gte": 0x50000000, "$lt": 0x51000000}],
                    "$hex_ascii": [0, 4, {"$prefix": "PD", "$suffix": "OK", "$glob": "P?O*"}],
                })},
            ))])), encoding="ascii")
        h32_ok = self.invoke("--verify-suite", hex32_suite, "--shuffle", "42", "--retries", "2", "--fail-on-flaky",
                             "--tag-any", "alpha", "--tag-any", "beta")
        self.assertEqual((h32_ok["status"], h32_ok["passed"], h32_ok["shuffle_seed"], h32_ok["retries"], h32_ok["tags_any"]),
                         ("passed", 2, 42, 2, ["alpha", "beta"]))
        tag_any_list = self.invoke("--verify-suite", hex32_suite, "--list", "--tag-any", "alpha", "--tag-any", "gamma")
        self.assertEqual((tag_any_list["count"], tag_any_list["cases"], tag_any_list["tags_any"]),
                         (1, ["hex32-ok"], ["alpha", "gamma"]))
        self.assertTrue(h32_ok["fail_on_flaky"])
        self.assertEqual(h32_ok["summary"]["flaky_cases"], 0)
        self.assertEqual(h32_ok["cases"][0]["attempts"], 1)
        # Verify --retries 2 attempts 3 times on persistent failure and rejects conflicts with --repeat / --list / missing --retries
        self.invoke("--verify-suite", hex32_suite, "--fail-on-flaky", code=2)
        self.invoke("--verify-suite", hex32_suite, "--retries", "1", "--fail-on-flaky", "--list", code=2)
        self.invoke("--verify-suite", hex32_suite, "--retries", "1", "--repeat", "2", code=2)
        self.invoke("--verify-suite", hex32_suite, "--retries", "1", "--list", code=2)
        # Verify deterministic --shuffle SEED and --sort-cases name|reverse on --list
        shuf_a = self.invoke("--verify-suite", mfpath, "--list", "--shuffle", "7")
        shuf_b = self.invoke("--verify-suite", mfpath, "--list", "--shuffle", "7")
        self.assertEqual(shuf_a["cases"], shuf_b["cases"])
        self.assertEqual(shuf_a["shuffle_seed"], 7)
        self.assertEqual(sorted(shuf_a["cases"]), sorted(["mf-f1", "mf-ok", "mf-f2", "mf-skip"]))
        sort_asc = self.invoke("--verify-suite", mfpath, "--list", "--sort-cases", "name")
        sort_rev = self.invoke("--verify-suite", mfpath, "--list", "--sort-cases", "reverse")
        self.assertEqual((sort_asc["sort_cases"], sort_asc["cases"]), ("name", ["mf-f1", "mf-f2", "mf-ok", "mf-skip"]))
        self.assertEqual((sort_rev["sort_cases"], sort_rev["cases"]), ("reverse", ["mf-skip", "mf-ok", "mf-f2", "mf-f1"]))
        self.invoke("--verify-suite", mfpath, "--list", "--sort-cases", "name", "--shuffle", "1", code=2)
        self.invoke("--verify-suite", mfpath, "--list", "--sort-cases", "bogus", code=2)
        hex32_bad = self.root / "hex32_bad.json"
        hex32_bad.write_text(json.dumps(dict(
            schema_version="boothush.verify_suite.v1",
            cases=[
                dict(name="glob-fail", argv=hex32_argv, expect=dict(status={"$glob": "completed*"})),
                dict(name="keys-fail", argv=hex32_argv, expect=dict(status="guest_time_limit", warp={"$has_keys": ["missing_key"]})),
                dict(name="ascii-fail", argv=hex32_argv, expect=dict(status="guest_time_limit", inspections={"$some": dict(bytes={"$hex_ascii": [0, 4, "NOPE"]})})),
                dict(name="hexeq-fail", argv=hex32_argv, expect=dict(status="guest_time_limit", inspections={"$some": dict(bytes={"$hex_eq": "dead beef"})})),
                dict(name="bits-set-fail", argv=hex32_argv, expect=dict(status="guest_time_limit", inspections={"$some": dict(offset=0x40, bytes={"$hex_bits_set": [0, 0xFF]})})),
                dict(name="bits-clear-fail", argv=hex32_argv, expect=dict(status="guest_time_limit", inspections={"$some": dict(offset=0x40, bytes={"$hex_bits_clear": [0, 0x10]})})),
                dict(name="count-fail", argv=hex32_argv, expect=dict(status="guest_time_limit", inspections={"$count": [dict(bytes={"$hex_eq": "50444f4b"}), 2]})),
            ])), encoding="ascii")
        h32_fail = self.invoke("--verify-suite", hex32_bad, "--retries", "1", code=1)
        self.assertEqual(h32_fail["cases"][0]["attempts"], 2)
        self.assertIn("$glob", h32_fail["cases"][0]["errors"][0])
        self.assertIn("missing required key 'missing_key'", h32_fail["cases"][1]["errors"][0])
        self.assertIn("$hex_ascii", h32_fail["cases"][2]["errors"][0])
        self.assertIn("dead beef", h32_fail["cases"][3]["errors"][0])
        self.assertIn("$hex_bits_set", h32_fail["cases"][4]["errors"][0])
        self.assertIn("$hex_bits_clear", h32_fail["cases"][5]["errors"][0])
        self.assertIn("$count", h32_fail["cases"][6]["errors"][0])

        # Verify $hex_i16_be / $hex_i16_le / $hex_i32_be / $hex_i32_le signed RAM matchers (-2 / -1)
        signed_argv = self.guest(40000)[2:] + IDLE + [
            "--skip-media", "--overlay", "genesis.work_ram_64k:0x40:fffeffff",
            "--inspect-bank", "genesis.work_ram_64k:0x40:4",
        ]
        signed_suite = self.root / "signed_suite.json"
        signed_suite.write_text(json.dumps(dict(
            schema_version="boothush.verify_suite.v1",
            cases=[dict(name="signed-ok", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                status={"$casefold_eq": "GUEST_TIME_LIMIT", "$casefold_contains": "TIME_LIM", "$casefold_prefix": "GUEST_", "$casefold_suffix": "_LIMIT", "$casefold_in": ["OK", "GUEST_TIME_LIMIT"], "$casefold_not_in": ["ERROR", "TIMEOUT"], "$not_prefix": "error_", "$not_suffix": "_error", "$not_glob": "error_*", "$is_empty": False, "$starts_with_any": ["ok", "guest_"], "$ends_with_any": ["_done", "_limit"], "$contains_any": ["nope", "time"]},
                exit_code={"$divisible_by": 2},
                warp={"$not_has_keys": ["fault", "missing_field"], "$is_empty": False, "$keys_len": {"$gte": 2}},
                snes_comparison=dict(segments=dict(red=dict(
                    channel_psnr_rgb={"$mean": {"$gte": 98.0}, "$median": {"$gte": 98.0}, "$p10": {"$gte": 98.0}, "$p25": {"$gte": 98.0}, "$p75": {"$gte": 98.0}, "$p90": {"$gte": 98.0}, "$p95": {"$gte": 98.0}, "$sum": {"$gte": 290.0}, "$min": {"$gte": 98.0}, "$max": {"$lte": 99.5}, "$span": {"$lte": 1.0}, "$stddev": {"$lte": 1.0}, "$variance": {"$lte": 1.0}},
                ))),
                inspections={
                    "$unique": True,
                    "$is_empty": False,
                    "$len_between": [2, 4],
                    "$none": dict(offset=0x9999),
                    "$some": dict(offset=0x40, bytes={
                        "$hex_len": 4,
                        "$hex_ne": "00 00 00 00",
                        "$hex_any": ["00 00 00 00", "FF FE FF FF"],
                        "$hex_not_any": ["00 00 00 00", "DE AD BE EF"],
                        "$hex_contains_any": ["DE AD", "FE FF"],
                        "$hex_prefix": "FF FE",
                        "$hex_not_prefix": "DE AD",
                        "$hex_suffix": "FF FF",
                        "$hex_not_suffix": "BE EF",
                        "$hex_slice": [1, 2, {"$hex_eq": "FE FF"}],
                        "$hex_popcount": [0, 4, 31],
                        "$hex_sum_u8": [0, 4, 1019],
                        "$hex_xor_u8": [0, 4, 1],
                        "$hex_not_contains_any": ["DE AD", "BE EF"],
                        "$hex_count": ["FF", 3],
                        "$hex_contains": "FE FF",
                        "$hex_not_contains": "DE AD",
                        "$hex_i16_be": [0, -2],
                        "$hex_i16_le": [2, -1],
                        "$hex_i32_be": [0, -65537],
                        "$hex_i32_le": [0, -257],
                    }),
                },
                applied_overlays={"$sorted": "asc"},
            ))])), encoding="ascii")
        sg_ok = self.invoke("--verify-suite", signed_suite)
        self.assertEqual((sg_ok["status"], sg_ok["passed"]), ("passed", 1))
        signed_bad = self.root / "signed_bad.json"
        signed_bad.write_text(json.dumps(dict(
            schema_version="boothush.verify_suite.v1",
            cases=[
                dict(name="signed-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_i16_be": [0, 2]})},
                )),
                dict(name="hex-contains-unaligned", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_contains": "efff"})},
                )),
                dict(name="casefold-fail", argv=signed_argv, expect=dict(
                    status={"$casefold_eq": "COMPLETED"},
                )),
                dict(name="div-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    ticks_limit={"$divisible_by": 3},
                )),
                dict(name="unique-fail", argv=self.guest(40000)[2:] + IDLE + [
                    "--skip-media", "--inspect-bank", "genesis.work_ram_64k:0:2"], expect=dict(
                    status="guest_time_limit",
                    inspections={"$unique": True},
                )),
                dict(name="hex-not-contains-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_not_contains": "feff"})},
                )),
                dict(name="len-between-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$len_between": [5, 10]},
                )),
                dict(name="hex-len-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_len": 8})},
                )),
                dict(name="none-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$none": dict(offset=0x40)},
                )),
                dict(name="not-has-keys-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    warp={"$not_has_keys": ["jumps"]},
                )),
                dict(name="hex-prefix-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_prefix": "fe ff"})},
                )),
                dict(name="hex-suffix-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_suffix": "ff fe"})},
                )),
                dict(name="is-empty-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$is_empty": True},
                )),
                dict(name="hex-slice-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_slice": [1, 2, "dead"]})},
                )),
                dict(name="keys-len-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    warp={"$keys_len": 99},
                )),
                dict(name="mean-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$mean": {"$lt": 50.0}}))),
                )),
                dict(name="min-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$min": {"$lt": 50.0}}))),
                )),
                dict(name="max-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$max": {"$gt": 100.0}}))),
                )),
                dict(name="hex-count-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_count": ["FF", 1]})},
                )),
                dict(name="starts-any-fail", argv=signed_argv, expect=dict(
                    status={"$starts_with_any": ["ok_", "done_"]},
                )),
                dict(name="ends-any-fail", argv=signed_argv, expect=dict(
                    status={"$ends_with_any": ["_ok", "_done"]},
                )),
                dict(name="contains-any-fail", argv=signed_argv, expect=dict(
                    status={"$contains_any": ["nope", "missing"]},
                )),
                dict(name="hex-popcount-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_popcount": [0, 4, 16]})},
                )),
                dict(name="span-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$span": {"$gt": 10.0}}))),
                )),
                dict(name="casefold-contains-fail", argv=signed_argv, expect=dict(
                    status={"$casefold_contains": "COMPLETED"},
                )),
                dict(name="hex-ne-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_ne": "ff fe ff ff"})},
                )),
                dict(name="hex-sum-u8-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_sum_u8": [0, 4, 100]})},
                )),
                dict(name="median-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$median": {"$lt": 50.0}}))),
                )),
                dict(name="not-glob-fail", argv=signed_argv, expect=dict(
                    status={"$not_glob": "guest_*"},
                )),
                dict(name="hex-xor-u8-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_xor_u8": [0, 4, 0]})},
                )),
                dict(name="hex-not-contains-any-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_not_contains_any": ["DE AD", "FE FF"]})},
                )),
                dict(name="stddev-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$stddev": {"$gt": 5.0}}))),
                )),
                dict(name="casefold-in-fail", argv=signed_argv, expect=dict(
                    status={"$casefold_in": ["OK", "COMPLETED"]},
                )),
                dict(name="hex-any-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_any": ["DE AD BE EF", "00 00 00 00"]})},
                )),
                dict(name="hex-contains-any-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_contains_any": ["DE AD", "BE EF"]})},
                )),
                dict(name="variance-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$variance": {"$gt": 5.0}}))),
                )),
                dict(name="casefold-not-in-fail", argv=signed_argv, expect=dict(
                    status={"$casefold_not_in": ["ERROR", "GUEST_TIME_LIMIT"]},
                )),
                dict(name="hex-not-prefix-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_not_prefix": "FF FE"})},
                )),
                dict(name="hex-not-suffix-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_not_suffix": "FF FF"})},
                )),
                dict(name="p95-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$p95": {"$lt": 50.0}}))),
                )),
                dict(name="not-prefix-fail", argv=signed_argv, expect=dict(
                    status={"$not_prefix": "guest_"},
                )),
                dict(name="not-suffix-fail", argv=signed_argv, expect=dict(
                    status={"$not_suffix": "_limit"},
                )),
                dict(name="hex-not-any-fail", argv=signed_argv, expect=dict(
                    status="guest_time_limit",
                    inspections={"$some": dict(offset=0x40, bytes={"$hex_not_any": ["00 00 00 00", "FF FE FF FF"]})},
                )),
                dict(name="p10-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$p10": {"$lt": 50.0}}))),
                )),
                dict(name="p90-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$p90": {"$lt": 50.0}}))),
                )),
                dict(name="p25-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$p25": {"$lt": 50.0}}))),
                )),
                dict(name="p75-fail", argv=signed_argv + ["--video-fps", "60", "--compare-snes", ".", "--snes-range", "red:0:1:1"], expect=dict(
                    status="guest_time_limit",
                    snes_comparison=dict(segments=dict(red=dict(channel_psnr_rgb={"$p75": {"$lt": 50.0}}))),
                )),
                dict(name="casefold-prefix-fail", argv=signed_argv, expect=dict(
                    status={"$casefold_prefix": "ERROR_"},
                )),
                dict(name="casefold-suffix-fail", argv=signed_argv, expect=dict(
                    status={"$casefold_suffix": "_ERROR"},
                )),
            ])), encoding="ascii")
        sg_fail = self.invoke("--verify-suite", signed_bad, code=1)
        self.assertIn("$hex_i16_be", sg_fail["cases"][0]["errors"][0])
        self.assertIn("$hex_contains", sg_fail["cases"][1]["errors"][0])
        self.assertIn("$casefold_eq", sg_fail["cases"][2]["errors"][0])
        self.assertIn("divisible by 3", sg_fail["cases"][3]["errors"][0])
        self.assertIn("violates $unique", sg_fail["cases"][4]["errors"][0])
        self.assertIn("$hex_not_contains", sg_fail["cases"][5]["errors"][0])
        self.assertIn("expected length in [5, 10]", sg_fail["cases"][6]["errors"][0])
        self.assertIn("$hex_len", sg_fail["cases"][7]["errors"][0])
        self.assertIn("$none", sg_fail["cases"][8]["errors"][0])
        self.assertIn("forbidden key 'jumps'", sg_fail["cases"][9]["errors"][0])
        self.assertIn("$hex_prefix", sg_fail["cases"][10]["errors"][0])
        self.assertIn("$hex_suffix", sg_fail["cases"][11]["errors"][0])
        self.assertIn("$is_empty=true", sg_fail["cases"][12]["errors"][0])
        self.assertIn("$hex_slice", sg_fail["cases"][13]["errors"][0])
        self.assertIn("$keys_len", sg_fail["cases"][14]["errors"][0])
        self.assertIn("$mean", sg_fail["cases"][15]["errors"][0])
        self.assertIn("$min", sg_fail["cases"][16]["errors"][0])
        self.assertIn("$max", sg_fail["cases"][17]["errors"][0])
        self.assertIn("$hex_count", sg_fail["cases"][18]["errors"][0])
        self.assertIn("$starts_with_any", sg_fail["cases"][19]["errors"][0])
        self.assertIn("$ends_with_any", sg_fail["cases"][20]["errors"][0])
        self.assertIn("containing any of", sg_fail["cases"][21]["errors"][0])
        self.assertIn("$hex_popcount", sg_fail["cases"][22]["errors"][0])
        self.assertIn("$span", sg_fail["cases"][23]["errors"][0])
        self.assertIn("$casefold_contains", sg_fail["cases"][24]["errors"][0])
        self.assertIn("$hex_ne", sg_fail["cases"][25]["errors"][0])
        self.assertIn("$hex_sum_u8", sg_fail["cases"][26]["errors"][0])
        self.assertIn("$median", sg_fail["cases"][27]["errors"][0])
        self.assertIn("$not_glob", sg_fail["cases"][28]["errors"][0])
        self.assertIn("$hex_xor_u8", sg_fail["cases"][29]["errors"][0])
        self.assertIn("$hex_not_contains_any", sg_fail["cases"][30]["errors"][0])
        self.assertIn("$stddev", sg_fail["cases"][31]["errors"][0])
        self.assertIn("$casefold_in", sg_fail["cases"][32]["errors"][0])
        self.assertIn("$hex_any", sg_fail["cases"][33]["errors"][0])
        self.assertIn("$hex_contains_any", sg_fail["cases"][34]["errors"][0])
        self.assertIn("$variance", sg_fail["cases"][35]["errors"][0])
        self.assertIn("$casefold_not_in", sg_fail["cases"][36]["errors"][0])
        self.assertIn("$hex_not_prefix", sg_fail["cases"][37]["errors"][0])
        self.assertIn("$hex_not_suffix", sg_fail["cases"][38]["errors"][0])
        self.assertIn("$p95", sg_fail["cases"][39]["errors"][0])
        self.assertIn("$not_prefix", sg_fail["cases"][40]["errors"][0])
        self.assertIn("$not_suffix", sg_fail["cases"][41]["errors"][0])
        self.assertIn("$hex_not_any", sg_fail["cases"][42]["errors"][0])
        self.assertIn("$p10", sg_fail["cases"][43]["errors"][0])
        self.assertIn("$p90", sg_fail["cases"][44]["errors"][0])
        self.assertIn("$p25", sg_fail["cases"][45]["errors"][0])
        self.assertIn("$p75", sg_fail["cases"][46]["errors"][0])
        self.assertIn("$casefold_prefix", sg_fail["cases"][47]["errors"][0])
        self.assertIn("$casefold_suffix", sg_fail["cases"][48]["errors"][0])

        # Forbid --snes-diff-dir, --snes-csv and --snes-audio-csv inside headless suite workers
        matcher_cases[0]["argv"].extend(["--snes-diff-dir", "bad-diff"])
        mpath.write_text(json.dumps(dict(schema_version="boothush.verify_suite.v1", cases=matcher_cases)),
                         encoding="ascii")
        self.invoke("--verify-suite", mpath, code=2)
        matcher_cases[0]["argv"][-2:] = ["--snes-csv", "bad.csv"]
        mpath.write_text(json.dumps(dict(schema_version="boothush.verify_suite.v1", cases=matcher_cases)),
                         encoding="ascii")
        self.invoke("--verify-suite", mpath, code=2)
        matcher_cases[0]["argv"][-2:] = ["--snes-audio-csv", "bad_audio.csv"]
        mpath.write_text(json.dumps(dict(schema_version="boothush.verify_suite.v1", cases=matcher_cases)),
                         encoding="ascii")
        self.invoke("--verify-suite", mpath, code=2)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=2)
