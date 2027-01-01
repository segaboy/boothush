"""Probe the activity sidecar using a tiny original A32 guest and the locked v10 board."""
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

import verify_dashboard


LOCK = Path(__file__).resolve().parents[1] / "boards/idea0002-full-v10.lock.json"
ARM = "3do.cpu_arm60"
DRAM = "3do.dram_2m"


class BoardActivityTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        # Write the same byte at 1 MiB twice, publish each time, then clear
        # it and publish again. Both the waiting loop and display stay quiet.
        self.load([0xe3a00405, 0xe3a02601, 0xe3a0102a,  # MOV R0,#0x5000000 / R2,#0x100000 / R1,#42
                   0xe5c21000, 0xe5801008,              # STRB R1,[R2] / STR R1,[R0,#8]
                   0xe5c21000, 0xe5801008,
                   0xe3a01000, 0xe5c21000, 0xe5801008,
                   0xef000000, 0xeafffffd])             # SWI / B back to SWI

    def load(self, words):
        image = struct.pack(f"<{len(words)}I", *words)
        self.length = len(image)
        (self.root / "probe.arm").write_bytes(image)
        board = json.loads(LOCK.read_bytes())
        images = dict(schema_version="boothush.guest_images.v1", board_id=board["board_id"],
                      board_lock_sha256=board["lock_sha256"],
                      images=[dict(target_id=DRAM, cpu_id=ARM, entry_pc=0, path="probe.arm",
                                   sha256=sha256(image).hexdigest())])
        (self.root / "probe.json").write_text(json.dumps(images), encoding="ascii")

    def run_board(self, *extra, expected=0):
        args = [os.environ["BOOTHUSH_EXE"], "--machine", "custom", "--board", LOCK, "--images", "probe.json",
                "--timeout-ms", "8000", "--until-us", "90000", "--ticks", "3000000",
                "--overlay", DRAM + ":0x100000:0000", "--overlay", DRAM + ":0x100001:00",
                "--inspect-bank", DRAM + ":0x100000:2", *extra]
        result = subprocess.run(args, cwd=self.root, capture_output=True, timeout=15,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(result.returncode, expected, result.stdout[:500] + result.stderr[:500])
        return json.loads(result.stdout)

    def test_stores_probes_and_unchanged_evidence(self):
        labels = {ARM: dict(role="Sparse byte", monitor=DRAM + ":0x100000:1")}
        (self.root / "labels.json").write_text(json.dumps(labels), encoding="ascii")
        common = ["--video-fps", "15", "--extended-audio", "--evidence"]
        baseline = self.run_board(*common, "baseline")
        observed = self.run_board(*common, "observed", "--dashboard-labels", "labels.json",
                                  "--activity-json", "activity.json", "--dashboard-bmp", "screen.bmp",
                                  "--dashboard-frames", "panels")
        self.assertEqual(observed, baseline)
        for name in ("run_manifest.json", "trace.jsonl", "frames/frame_0000.ppm"):
            self.assertEqual((self.root / "baseline" / name).read_bytes(),
                             (self.root / "observed" / name).read_bytes())
        report = json.loads((self.root / "activity.json").read_bytes())
        cpu = report["cpus"][ARM]
        self.assertEqual((report["publications"], cpu["writes"], cpu["changed_publications"]), (3, 6, 2))
        bank = report["banks"][DRAM]
        self.assertEqual(bank["writes"], 3)
        self.assertEqual(bank["unique_written_bytes"], 1)
        self.assertEqual(bank["loaded_bytes"], self.length + 2)
        self.assertEqual(bank["populated_bytes"], self.length + 2)
        self.assertEqual(bank["write_end_exclusive"], 0x100001)
        self.assertEqual(bank["read_end_exclusive"], self.length)
        for path, width in [("screen.bmp", 1920), ("panels/000001.bmp", 640)]:
            data = (self.root / path).read_bytes()
            self.assertEqual(data[:2], b"BM")
            w, h = struct.unpack_from("<ii", data, 18)
            self.assertEqual((w, abs(h)), (width, 960))
        verify_dashboard.verify(self.root / "observed", self.root / "screen.bmp", self.root / "panels")

    def test_late_video(self):
        # A film that begins late has the last samples of a whole one, with the same times, pixels and panels.
        # The guest fills the picture with a brighter red every 5 ms.
        self.load([0xe3a00405, 0xe3a04407, 0xe3a02601, 0xe3a01000,  # MOV R0,#0x5000000 / R4,#0x7000000 / R2,#0x100000 / R1,#0
                   0xe3a05408, 0xe3855001, 0xe5845004,              # GP1: 320x240
                   0xe5840004, 0xe3a05403, 0xe5845004,              # GP1: origin (0,0), enable
                   0xe3a068f0, 0xe3866d05,                          # MOV R6,#0xF00000 / ORR R6,R6,#0x140
                   0xe2811008, 0xe20110ff, 0xe5c21000,              # ADD R1,R1,#8 / AND R1,R1,#255 / STRB R1,[R2]
                   0xe3815402, 0xe5845000,                          # GP0: fill with R1, from (0,0), 320x240
                   0xe3a05000, 0xe5845000, 0xe5846000,
                   0xe5801008,                                      # STR R1,[R0,#8] publishes it
                   0xe3a03901, 0xe2533001, 0x1afffffd,              # MOV R3,#0x4000 / SUBS R3,R3,#1 / BNE back to SUBS
                   0xeafffff2])                                     # B back to ADD
        labels = {ARM: dict(role="Moving byte", monitor=DRAM + ":0x100000:1")}
        (self.root / "labels.json").write_text(json.dumps(labels), encoding="ascii")
        runs = {}
        for name, late in dict(whole=(), late=("--video-from-us", "40000")).items():
            report = self.run_board("--video-fps", "50", "--extended-audio", "--evidence", name,
                                    "--dashboard-labels", "labels.json", "--dashboard-frames", name + "-panels",
                                    "--video-rgb", name + ".rgb", *late)
            runs[name] = report, json.loads((self.root / name / "run_manifest.json").read_bytes())
        (whole, before), (late, after) = runs["whole"], runs["late"]
        self.assertEqual(late["inspections"], whole["inspections"])
        before, after = before["video"], after["video"]
        self.assertEqual((after["from_us"], after["captured_frames"], after["dropped_frames"]), (40000, 2, 0))
        self.assertNotIn("from_us", before)
        self.assertEqual([sample["requested_ns"] for sample in before["samples"]],
                         [20000000, 40000000, 60000000, 80000000])
        self.assertEqual(len({sample["sha256"] for sample in before["samples"]}), 4)
        for number, (sample, same) in enumerate(zip(after["samples"], before["samples"][2:])):
            self.assertEqual({**sample, "file": same["file"]}, same)
            self.assertEqual((self.root / "late/frames" / sample["file"]).read_bytes(),
                             (self.root / "whole/frames" / same["file"]).read_bytes())
            self.assertEqual((self.root / f"late-panels/{number + 1:06d}.bmp").read_bytes(),
                             (self.root / f"whole-panels/{number + 3:06d}.bmp").read_bytes())
        self.assertFalse((self.root / "late-panels/000003.bmp").exists())
        films = [(self.root / name).read_bytes() for name in ("whole.rgb", "late.rgb")]
        self.assertEqual(films[1], films[0][len(films[0])//2:])
        for wrong in (["40000"], ["0", "--video-fps", "50"], ["90000", "--video-fps", "50"],
                      ["40000", "--video-from-us", "40000", "--video-fps", "50"]):
            report = self.run_board("--evidence", "wrong", "--video-from-us", *wrong, expected=2)
            self.assertEqual(report["error_code"], "invalid_arguments")
            self.assertFalse((self.root / "wrong").exists())

    def test_invalid_or_existing_output(self):
        self.assertEqual(self.run_board("--gamepad", expected=2)["error_code"], "invalid_arguments")
        bad = {ARM: dict(monitor=DRAM + ":0x1fffff:2")}
        (self.root / "bad.json").write_text(json.dumps(bad), encoding="ascii")
        report = self.run_board("--dashboard-labels", "bad.json", "--activity-json", "out.json", expected=2)
        self.assertEqual(report["error_code"], "invalid_dashboard_labels")
        self.assertFalse((self.root / "out.json").exists())
        self.assertEqual(self.run_board("--activity-json", "probe.arm", expected=2)["error_code"], "output_error")

    def test_panel_fields_and_geometry(self):
        names = {ARM: dict(request=DRAM + ":0x100001:1", reply=DRAM + ":0x100000:1"),
                 "$panel": dict(details=True, simulation=DRAM + ":0x100000:4",
                                phase=DRAM + ":0x100000:1", phase_names=["Stopped"])}
        (self.root / "labels.json").write_text(json.dumps(names), encoding="ascii")
        common = ["--video-fps", "15", "--extended-audio", "--evidence"]
        baseline = self.run_board(*common, "baseline")
        observed = self.run_board(*common, "observed", "--dashboard-labels", "labels.json",
                                  "--activity-json", "activity.json", "--dashboard-bmp", "wide.bmp",
                                  "--dashboard-frames", "strips")
        self.assertEqual(observed, baseline)
        report = json.loads((self.root / "activity.json").read_bytes())
        self.assertEqual(len(report["roster"]), 40)
        self.assertFalse(report["roster"]["n64.rsp"]["registered"])
        self.assertTrue(report["roster"][ARM]["registered"])
        self.assertEqual(report["simulation"], 0)
        self.assertEqual(report["phase"], 0)
        self.assertEqual(report["cpus"][ARM]["sampled_reply_changes"], 2)
        self.assertFalse(report["cpus"][ARM]["pending_at_publication"])
        self.assertEqual(report["banks"][DRAM]["written_bytes"], 3)
        self.assertGreater(report["last_interval_ns"], 0)
        self.assertEqual(report["gpus"]["ps1.gpu"]["gp0_submitted"], 0)
        for name, width in [("wide.bmp", 1920), ("strips/000001.bmp", 480)]:
            data = (self.root / name).read_bytes()
            self.assertEqual(struct.unpack_from("<ii", data, 18), (width, -1080))
            self.assertEqual(len(data), 54 + width * 1080 * 4)
        wide = (self.root / "wide.bmp").read_bytes()[54:]
        for y in range(1080):
            row = wide[y * 1920 * 4: (y + 1) * 1920 * 4]
            self.assertEqual(row[:1440*4], bytes(1440*4))
            self.assertTrue(any(row[1440*4:1440*4+3]))
        verify_dashboard.verify(self.root / "observed", self.root / "wide.bmp", self.root / "strips")

    def test_panel_letters(self):
        # The same run gives the same picture. A different name changes its own row only.
        def panel(name, chip):
            labels = {"$panel": dict(details=True), ARM: dict(system="3DO", name=chip, priority=1)}
            (self.root / f"{name}.json").write_text(json.dumps(labels), encoding="ascii")
            self.run_board("--dashboard-labels", f"{name}.json", "--dashboard-bmp", f"{name}.bmp")
            data = (self.root / f"{name}.bmp").read_bytes()[54:]
            return [data[(y*1920 + 1440)*4:(y + 1)*1920*4] for y in range(1080)]
        first, second, renamed = panel("first", "ARM60"), panel("second", "ARM60"), panel("renamed", "Racer")
        self.assertEqual(first, second)
        changed = [y for y in range(1080) if first[y] != renamed[y]]
        self.assertTrue(changed)
        self.assertLess(changed[-1] - changed[0], 23)
        # White letters of the title lie between columns 12 and 153 of the first 45 rows.
        bright = [x for y in range(4, 45) for x in range(480) if min(first[y][x*4:x*4+3]) > 200]
        title = [x for x in bright if x < 153]
        self.assertGreater(len(title), 200)
        self.assertGreaterEqual(min(title), 12)

    def test_panel_bad_fields(self):
        cases = [{"$panel": dict(details=1)},
                 {"$panel": dict(details=True, simulation=DRAM + ":0x1fffff:4")},
                 {"$panel": dict(details=True, phase=DRAM + ":0x0:2")},
                 {"$panel": dict(details=True, phase_names=["missing field"])},
                 {"$panel": dict(details=True), ARM: dict(request=DRAM + ":0x10:1")},
                 {"$panel": dict(details=True), ARM: dict(request=DRAM + ":0:1", reply=DRAM + ":1:2")}]
        for bad in cases:
            (self.root / "bad.json").write_text(json.dumps(bad), encoding="ascii")
            report = self.run_board("--dashboard-labels", "bad.json", "--activity-json", "bad_out.json", expected=2)
            self.assertEqual(report["error_code"], "invalid_dashboard_labels")


if __name__ == "__main__":
    unittest.main()
