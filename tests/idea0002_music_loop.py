"""Opt-in, complete 35-CPU Sluice score loop. All guest execution is in BootHush."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_st018 import ROOT, fixture_wad
from build_sluice_v6 import build_v6
from undertow import DURATION_US, PULSES, compose

sys.path.insert(0, str(ROOT / "scripts"))
from check_idea0002_mix import check_mix

BOARD = ROOT / "boards/idea0002-full-v7.lock.json"
INSPECT = ("500:20", "18:4", "488:4", "30:4", "428:8", "1c:4")
DEADLINE = 14_250_000


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


class SluiceLoop(unittest.TestCase):
    def verify(self, images, folder):
        run = json.loads((folder / "run_manifest.json").read_bytes())
        self.assertEqual(run["status"], "guest_time_limit")
        self.assertEqual(run["requested_stop_us"], DEADLINE)
        self.assertEqual(len(run["masters"]), 35)
        self.assertTrue(all(cpu["instructions"] > 0 for cpu in run["masters"].values()))
        self.assertEqual(run["input_sha256"], sha(images.parent / "input_area_b.json"))
        self.assertEqual(run["input_accounting"]["delivered"], 1)
        self.assertEqual(run["input_accounting"]["pending"], 0)
        state, *acks = [bytes.fromhex(item["bytes"]) for item in run["inspections"]]
        self.assertEqual([int.from_bytes(b, "big") for b in acks], [1, 0x93, 0x52, 0x8a0000008b, 0xa5])
        _, due, played, restart, last = struct.unpack(">5I", state)
        packet_times = {p for beat, _, _, hold, _ in compose() for p in (beat, beat + hold) if p < PULSES}
        self.assertGreater(played, len(packet_times))
        self.assertEqual(restart, 1)
        self.assertLess(last, DEADLINE)
        self.assertGreaterEqual(due, DEADLINE)
        trace = run["trace"]
        self.assertEqual(trace["mode"], "coalesce_polls_v1")
        self.assertEqual(trace["dropped"], 0)
        self.assertEqual(sha(folder / "trace.jsonl"), run["artifacts"]["trace_sha256"])
        rows = [json.loads(s) for s in (folder / "trace.jsonl").read_text().splitlines()]
        self.assertEqual(trace["retained"], len(rows))
        self.assertEqual(trace["observed"], sum(1 + r.get("repetitions", 0) for r in rows))
        self.assertEqual(trace["coalesced"], trace["observed"] - len(rows))
        for op, count in [("read_io", run["input_accounting"]["riot_io_reads"]),
                          ("spc_port_read", run["masters"]["snes.cpu_spc700"]["host_port_reads"])]:
            self.assertEqual(sum(1 + r.get("repetitions", 0) for r in rows if r["op"] == op), count)
        spc = run["masters"]["snes.cpu_spc700"]
        self.assertEqual(spc["host_port_writes"], spc["spc_port_writes"])
        music = [r for r in rows if r["op"] == "spc_port_write" and r["address"] == 0x300003]
        self.assertEqual([r["value"] for r in music[:3]], [202, 128, 202])
        self.assertEqual(music[-1]["value"], 202)
        self.assertAlmostEqual(music[-1]["time_ns"] - music[2]["time_ns"], DURATION_US * 1000, delta=1000000)
        self.assertEqual(spc["sdsp_kon_events"], 1 + sum(r["value"] != 128 for r in music))
        video = run["video"]
        self.assertEqual(video["dropped_frames"], 0)
        self.assertEqual(video["captured_frames"], 170)
        self.assertEqual(len(video["samples"]), 170)
        self.assertGreater(len({s["sha256"] for s in video["samples"]}), 1)
        for index, frame in enumerate(video["samples"]):
            self.assertEqual(frame["file"], f"frame_{index:04}.ppm")
            self.assertEqual(frame["requested_ns"], ((index + 1) * 1000000000 + 11) // 12)
            self.assertTrue(frame["requested_ns"] <= frame["observed_ns"] < DEADLINE * 1000)
            self.assertEqual(sha(folder / "frames" / frame["file"]), frame["sha256"])
        for name in ("frame", "sh4_3d_layer", "vdp_layer", "tia_layer"):
            file = "frame" if name == "frame" else "frame_" + name
            self.assertEqual(sha(folder / (file + ".ppm")), video[name + "_ppm_sha256"])
        audio = run["audio"]
        self.assertTrue(all(s["nonzero_samples"] and not s["clipped"] for s in audio["stems"].values()))
        self.assertEqual(audio["mix"]["clipped"], 0)
        self.assertEqual(audio["mix"]["overrange_samples"], 0)
        self.assertEqual(check_mix(images, folder)["samples"], DEADLINE * 44100 // 1000000)
        return run

    def capture(self, images, dest):
        cmd = [args.boothush, "--machine", "custom", "--board", BOARD, "--images", images,
               "--input", images.parent / "input_area_b.json", "--ticks", "1500000000",
               "--until-us", str(DEADLINE), "--timeout-ms", "660000"]
        for region in INSPECT:
            cmd.extend(["--inspect-bank", "genesis.work_ram_64k:0x" + region])
        cmd.extend(["--video-fps", "12", "--evidence", dest, "--coalesce-polls"])
        output = subprocess.run(cmd, capture_output=True, timeout=690,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(output.returncode, 0, (output.stderr + output.stdout)[:800])
        self.assertEqual(json.loads(output.stdout), self.verify(images, dest))

    def test_complete_scene(self):
        if args.evidence:
            for directory in args.evidence:
                self.verify(args.images, directory)
            self.assertEqual(sha(args.evidence[0] / "run_manifest.json"), sha(args.evidence[1] / "run_manifest.json"))
            return
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture_wad(root / "fixture.wad")
            images = build_v6(root / "scene", wad_path=root / "fixture.wad", version=7)
            self.capture(images, root / "capture")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--boothush", type=Path)
    parser.add_argument("--images", type=Path)
    parser.add_argument("--evidence", type=Path, nargs=2, metavar=("RUN", "REPLAY"))
    args = parser.parse_args()
    if bool(args.images) != bool(args.evidence) or bool(args.images) == bool(args.boothush):
        parser.error("use --boothush EXE or --images IMAGES --evidence RUN REPLAY")
    unittest.main(argv=[sys.argv[0]], verbosity=2)
