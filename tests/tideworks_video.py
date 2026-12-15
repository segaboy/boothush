"""Exercise the v10 game, including the intermediate views between simulation ticks."""
from bisect import bisect_left, bisect_right
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

from test_idea0002_st018 import fixture_wad, llvm_tools
from build_tideworks import BOARD10, build
from score_instruments import DEVICE_IDS


END_US = 8_145_000
HEADER = b"P6\n320 240\n255\n"


def equal(name, actual, expected):
    if actual != expected:
        raise AssertionError((name, actual, expected))


def check_file(path, digest):
    data = path.read_bytes()
    equal(path.name, sha256(data).hexdigest(), digest)
    return data


def check_audio(folder, audio, duration_us=END_US):
    equal("audio devices", set(audio["stems"]), set(DEVICE_IDS))
    equal("instrument count", len(audio["stems"]), 36)
    for device, stem in audio["stems"].items():
        equal(device, (stem["nonzero_samples"] > 0, stem["clipped"], stem["dropped_samples"]),
              (True, 0, 0))
        name = device.replace(".", "_").replace("-", "_")
        check_file(folder / f"stem_{name}.wav", stem["wav_sha256"])
    mix = audio["mix"]
    equal("mix", (audio["truncated"], mix["overrange_samples"], mix["nonzero_samples"] > 0),
          (False, 0, True))
    check_file(folder / "mix.wav", mix["wav_sha256"])
    with wave.open(str(folder / "mix.wav")) as wav:
        equal("format", (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()), (44100, 1, 2))
        if abs(wav.getnframes() * 1_000_000 - duration_us * 44100) > 1_000_000:
            raise AssertionError(("mix duration", wav.getnframes()))


def check_video(folder, result):
    video = result["video"]
    frames = video["samples"]
    equal("video", (video["source"], video["width"], video["height"], video["capture_fps"],
                    video["captured_frames"], video["dropped_frames"], len(frames)),
          ("ps1.gpu", 320, 240, 30, 244, 0, 244))
    trace = check_file(folder / "trace.jsonl", result["artifacts"]["trace_sha256"])
    rows = [json.loads(line) for line in trace.splitlines()]
    equal("retained trace", len(rows), result["trace"]["retained"])
    controls = [r for r in rows if r["device"] == "board.play_controls"]
    for op in ("pin_set", "controls_read"):
        equal(op, [r["value"] for r in controls if r["op"] == op], [1, 64, 129, 32, 1, 513, 1, 64, 0])
    presentations = [r for r in controls if r["op"] == "present"]
    equal("published sequence", [r["value"] for r in presentations], list(range(1, 241)))
    times = [r["time_ns"] for r in presentations]
    for i, observed in enumerate(times):
        # The two rendering intervals partition a 66,667 us simulation tick.
        due = 150_000 + (i//2)*66_667 + (i%2)*33_333
        if not due <= observed//1000 <= due + 33_333 + i%2:
            raise AssertionError(("publication deadline (us)", i+1, observed//1000, due))
    batches = [r["value"] for r in rows if r["op"] == "gp0_words_since_present"]
    gpu = result["devices"]["ps1.gpu"]
    equal("command batches", (len(batches), min(batches) > 0, sum(batches)), (240, True, gpu["gp0_words"]))
    equal("GPU words", gpu["gp0_arm60"] + gpu["gp0_st018"], gpu["gp0_words"])
    equal("GPU reads", gpu["display_reads"], 240 * 320 * 240)
    equal("completed GPU stream", (gpu["pending"], gpu["unpublished_gp0_words"]), (False, 0))
    for key in ("gp0_arm60", "gp0_st018", "triangles", "rectangles", "uploads"):
        if not gpu[key]:
            raise AssertionError(("GPU inactive", key))

    # Capture starts at 1/30 second, before the first publication. Relate
    # each sample to the most recent latch, allowing either order on a tie.
    for n, frame in enumerate(frames, 1):
        requested = (n*1_000_000_000 + 29) // 30
        equal("sample time", frame["requested_ns"], requested)
        observed = frame["observed_ns"]
        publication = frame["publication"]
        if observed < requested or not bisect_left(times, observed) <= publication <= bisect_right(times, observed):
            raise AssertionError(("sample and latch", n, frame))
        data = check_file(folder / "frames" / frame["file"], frame["sha256"])
        if not data.startswith(HEADER) or len(data) != len(HEADER) + 320*240*3:
            raise AssertionError(("PPM", n))
    # A duplicated 15 Hz feed cannot pass this check. The stationary start
    # and win screen legitimately repeat and are checked separately.
    distinct = len({f["sha256"] for f in frames})
    if distinct < 170:
        raise AssertionError(("distinct views", distinct))
    check_file(folder / "frame.ppm", video["frame_ppm_sha256"])
    equal("stable win screen", frames[-1]["sha256"], video["frame_ppm_sha256"])
    return distinct


def main():
    try:
        llvm_tools()
    except FileNotFoundError as exc:
        if os.environ.get("BOOTHUSH_ARM_LLVM_BIN"):
            raise
        print(exc)
        return 77
    exe = Path(sys.argv[1]).resolve(strict=True)
    with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as td:
        root = Path(td)
        wad = root / "fixture.wad"
        fixture_wad(wad)
        images = build(root / "game", wad, ensemble=True, gpu=True)
        route = images.parent / "route.json"

        def run(name, us, expected, manifest=images, overlay=None):
            cmd = [exe, "--machine", "custom", "--board", BOARD10, "--images", manifest,
                   "--ticks", "180000000", "--timeout-ms", "75000", "--input", route,
                   "--until-us", str(us), "--inspect-bank", "3do.dram_2m:0x10000:108",
                   "--inspect-bank", "3do.dram_2m:0x10100:4",
                   "--inspect-bank", "3do.dram_2m:0x10140:76", "--evidence", root / name]
            if us == END_US:
                cmd.extend(["--video-fps", "30"])
            if overlay:
                cmd.extend(["--overlay", overlay])
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=85,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            if proc.returncode:
                raise RuntimeError((name, (proc.stdout + proc.stderr)[:800]))
            result = json.loads(proc.stdout)
            equal(name, (result["status"], result["trace"]["dropped"]), ("guest_time_limit", 0))
            player, error, mailbox = [bytes.fromhex(r["bytes"]) for r in result["inspections"]]
            state = struct.unpack("<27i", player)
            job = struct.unpack("<19I", mailbox)
            if manifest != images:
                equal(name, (int.from_bytes(error, "little"), job[:2]), (30, (1, 0)))
                equal("absent worker", result["devices"]["ps1.gpu"]["gp0_st018"], 0)
                return
            equal(name, error, bytes(4))
            equal(name, (job[0], job[1], result["video"]["published_frames"], job[11]),
                  (expected, expected, expected, 0))
            equal(name, result["input_accounting"]["controls_reads"], (expected-1)//2)
            if us != END_US:
                pixels = check_file(root / name / "frame.ppm", result["video"]["frame_ppm_sha256"])
                return state, job, pixels[len(HEADER):]
            counts = result["input_accounting"]
            equal("route", (counts["scheduled"], counts["delivered"], counts["pending"]), (9, 9, 0))
            equal("win", state[:8], (3472, 2944, 64, 100, 1, 1, 1, 1))
            equal("enemy HP and ticks", state[10:12], (0, 109))
            equal("jump and landings", state[20:], (128, 0, 1, 1, 2, 0, 205))
            equal("final camera", job[12:16], (3472, 2944, 128, 64))
            equal("key and medkit", job[3:7], (1152, 1408, 2176, 1920))
            if not (0 < job[2] <= 7 and 0 < job[7] <= 256 and 0 < job[8] <= job[7]*6 and job[9]
                    and 0 < job[10] <= job[18] <= 33334):
                raise AssertionError(("render job", job))
            distinct = check_video(root / name, result)
            check_audio(root / name, result["audio"])
            print(f"{name} verified {distinct} distinct samples, peak frame {job[18]} us")
            return result

        # One poll advances simulation by 48 units. The camera shows the
        # midpoint first, then catches up without consuming an extra input.
        start, _, before = run("start", 215000, 2)
        mid, job, during = run("mid", 248000, 3)
        end, done, after = run("end", 281000, 4)
        equal("camera interpolation", (start[0], mid[0], job[12], end[0], done[12]),
              (640, 688, 664, 688, 688))
        equal("simulation held", mid, end)
        world = slice(40*960, 180*960)
        equal("three distinct world views", len({before[world], during[world], after[world]}), 3)
        # v9 doubles a 160x120 buffer. Check a world-only area, clear of
        # the HUD and sprites, for detail within horizontal and vertical pairs.
        def pixel(x, y):
            off = (y*320+x)*3
            return before[off:off+3]
        for dx, dy in ((1, 0), (0, 1)):
            if not any(pixel(x, y) != pixel(x+dx, y+dy)
                       for y in range(60, 178, 2) for x in range(8, 100, 2)):
                raise AssertionError(("missing native detail", dx, dy))
        flat, _, recolored = run("palette", 215000, 2, overlay="3do.dram_2m:0x20000:" + "00"*1024)
        equal("palette preserves play state", flat, start)
        equal("palette preserves instruments", before[208*960:] == recolored[208*960:], True)
        equal("palette changes world", before[world] != recolored[world], True)
        doc = json.loads(images.read_bytes())
        doc["images"] = [i for i in doc["images"] if i.get("cpu_id") != "snes.addon_st018"]
        alone = images.with_name("no-worker.json")
        alone.write_text(json.dumps(doc), encoding="ascii")
        run("missing", 500000, 0, manifest=alone)
        first = run("first", END_US, 240)
        repeat = run("repeat", END_US, 240)
        for key in ("masters", "ticks_completed", "input_accounting", "inspections",
                    "trace", "artifacts", "video", "audio"):
            if first[key] != repeat[key]:
                raise AssertionError(f"Different {key} on replay")
        equal("GPU replay", first["devices"]["ps1.gpu"], repeat["devices"]["ps1.gpu"])
        print("Tideworks v10 won twice with matching 240 publications, 244 samples and 36 stems.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
