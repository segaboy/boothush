"""Exercise v9 jumps and replay the entire Tideworks route in headless BootHush."""
from array import array
import cmath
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
from build_tideworks import BOARD9, ROUTE_3D, START_3D, TICK_US, build, schedule
from score_instruments import DEVICE_IDS


def equal(label, actual, expected):
    if actual != expected:
        raise AssertionError((label, actual, expected))


def check_melody(path, attacks):
    # Compare the recorded mix with the theme, independently of the
    # packet builder. The strongest note may be an octave below the SPC.
    # Ignore the click at the start of each attack. Only analyze the
    # first 120 ms, within even the short staccato notes.
    with wave.open(str(path)) as wav:
        equal("audio format", (wav.getframerate(), wav.getnchannels(), wav.getsampwidth()),
              (44100, 1, 2))
        samples = array("h", wav.readframes(wav.getnframes()))
    if sys.byteorder != "little":
        samples.byteswap()
    tones = {n: cmath.exp(2j * cmath.pi * 440 * 2**((n - 69)/12) / 44100)
             for n in range(45, 85)}
    for attack, expected in zip(attacks, (59, 61, 62, 64, 66, 62, 66, 65, 61, 65, 64, 60, 64),
                                strict=True):
        start = round(44100 * (attack["time_ns"] / 1e9 + .012))
        window = samples[start:start+5292]

        def strength(note):
            step = tones[note]
            phase, total = 1, 0
            for sample in window:
                phase *= step
                total += sample * phase
            return abs(total)

        measured = max(tones, key=strength)
        equal(("mixed melody", attack["time_ns"]), measured % 12, expected % 12)


def check_capture(folder, result):
    def check_file(path, digest):
        data = (folder / path).read_bytes()
        equal(path, sha256(data).hexdigest(), digest)
        return data

    trace = check_file("trace.jsonl", result["artifacts"]["trace_sha256"])
    rows = [json.loads(line) for line in trace.splitlines()]
    equal("retained records", len(rows), result["trace"]["retained"])
    # The trace records changed control words. The input counters cover
    # all 119 polls, including held keys and the idle time after the win.
    controls = [r for r in rows if r["device"] == "board.play_controls"]
    values = [1, 64, 129, 32, 1, 513, 1, 64, 0]
    for op, master in (("pin_set", "harness_input"), ("controls_read", "3do.cpu_arm60")):
        equal(op, [r["value"] for r in controls if r["op"] == op and r["master"] == master],
              values)
    equal("published sequence", [r["value"] for r in controls if r["op"] == "present"],
          list(range(1, 121)))

    # Listen on the actual music mailbox. The abbreviated route reaches
    # the gate in the first phrase. Its entrance restates the motif an
    # octave up. Bit 7 is the accent on an attack, 0x80 is release.
    lead = [r for r in rows if r["op"] == "spc_port_write" and r["address"] == 0x300003
            and r["value"] != 128]
    equal("mountain king", [r["value"] & 127 for r in lead[:13]],
          [59, 61, 62, 64, 66, 62, 71, 73, 74, 76, 78, 74, 78])
    if not (1_283_000_000 <= lead[6]["time_ns"] < 1_290_000_000):
        raise AssertionError(("gate downbeat", lead[6]))
    for prev, curr in zip(lead[6:12], lead[7:13]):
        interval = curr["time_ns"] - prev["time_ns"]
        if abs(interval - 234_375_000) > 2_000_000:
            raise AssertionError(("eighth note", interval))

    video = result["video"]
    frames = video["samples"]
    equal("video", (video["width"], video["height"], video["dropped_frames"],
                    video["captured_frames"], len(frames)), (320, 240, 0, 122, 122))
    if len({f["sha256"] for f in frames}) < 100:
        raise AssertionError("Too few distinct frames during the route")
    for frame in frames:
        check_file(Path("frames") / frame["file"], frame["sha256"])
    check_file("frame.ppm", video["frame_ppm_sha256"])
    equal("stable win screen", frames[-1]["sha256"], video["frame_ppm_sha256"])

    audio = result["audio"]
    equal("stem count", len(audio["stems"]), 36)
    equal("devices", set(audio["stems"]), set(DEVICE_IDS))
    for device, stem in audio["stems"].items():
        equal(device, (stem["nonzero_samples"] > 0, stem["clipped"], stem["dropped_samples"]),
              (True, 0, 0))
        name = device.replace(".", "_").replace("-", "_")
        check_file(f"stem_{name}.wav", stem["wav_sha256"])
    mix = audio["mix"]
    equal("mix", (mix["nonzero_samples"] > 0, mix["overrange_samples"], audio["truncated"]),
          (True, 0, False))
    check_file("mix.wav", mix["wav_sha256"])
    check_melody(folder / "mix.wav", lead[6:19])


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
        silent = build(root / "silent", wad, music=False, three_d=True)
        full = build(root / "ensemble", wad, ensemble=True, three_d=True)
        score = json.loads((full.parent / "score.json").read_bytes())
        equal("arrangement", (score["composer"], score["bpm"], score["duration_us"],
                              score["pulses"], score["gate_entry_pulse"]),
              ("Edvard Grieg", 128, 15_000_000, 512, 256))
        equal("instrumentation", {n[1] for n in score["notes"]}, set(DEVICE_IDS))

        def run(name, steps=None):
            # The first frame has no input poll. Stop after the selected
            # frame can publish, just before the next poll would begin.
            if steps is None:
                images = full
                path = full.parent / "route.json"
                polls, events, deadline = 119, 9, 8_145_000
            else:
                images = silent
                path = root / f"{name}.json"
                path.write_text(json.dumps(schedule(steps, START_3D)), encoding="ascii")
                polls, events = sum(n for _, n in steps), len(steps) + 1
                deadline = START_3D + (polls + 1) * TICK_US - 5000
            cmd = [exe, "--machine", "custom", "--board", BOARD9, "--images", images,
                   "--ticks", "180000000", "--timeout-ms", "60000", "--input", path,
                   "--until-us", str(deadline), "--inspect-bank", "3do.dram_2m:0x10000:108",
                   "--inspect-bank", "3do.dram_2m:0x10100:4",
                   "--inspect-bank", "3do.dram_2m:0x10140:48"]
            if steps is None:
                cmd.extend(["--evidence", root / name, "--video-fps", "15"])
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=70,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            if proc.returncode:
                raise RuntimeError((name, (proc.stdout + proc.stderr)[:800]))
            result = json.loads(proc.stdout)
            equal(name, result["status"], "guest_time_limit")
            equal(name, result["trace"]["dropped"], 0)
            counts = result["input_accounting"]
            equal(name, (counts["scheduled"], counts["delivered"], counts["pending"],
                         counts["controls_reads"]), (events, events, 0, polls))
            player, error, job = [bytes.fromhex(i["bytes"]) for i in result["inspections"]]
            equal(name, error, bytes(4))
            request, ack, vis, kx, ky, mx, my, seen, drawn, spans, peak, late = struct.unpack(
                "<12I", job)
            equal(name, (request, ack, result["video"]["published_frames"], late),
                  (polls + 1, polls + 1, polls + 1, 0))
            equal(name, (kx, ky, mx, my), (1152, 1408, 2176, 1920))
            if not (0 < vis <= 7 and 0 < drawn <= seen <= 154 and spans and 0 < peak <= TICK_US):
                raise AssertionError((name, "render mailbox", vis, seen, drawn, spans, peak))
            state = struct.unpack("<27i", player)
            if steps is not None:
                return state
            equal(name, state[:8], (3472, 2944, 64, 100, 1, 1, 1, 1))
            equal(name, state[10:12], (0, 109))
            equal(name, state[20:], (128, 0, 1, 1, 2, 0, 205))
            check_capture(root / name, result)
            return result

        # Feet, velocity, grounded, jumps, landings, blocked step, peak.
        held = run("held", [(512, 15)])
        equal("hold still", held[:2], (640, 1408))
        equal("held through landing", held[19:], (512, 0, 0, 1, 1, 1, 0, 141))
        again = run("again", [(512, 15), (0, 1), (512, 1)])
        equal("second jump", again[19:], (512, 41, 41, 0, 2, 1, 0, 141))
        blocked = run("blocked", ROUTE_3D[:4] + [(1, 32)])
        equal("below riser", blocked[:8], (3472, 2224, 64, 100, 1, 1, 1, 0))
        equal("walking up stairs", blocked[19:], (1, 64, 0, 1, 0, 0, 1, 64))
        first = run("first")
        replay = run("replay")
        for key in ("masters", "ticks_completed", "input_accounting", "inspections",
                    "trace", "artifacts", "video", "audio"):
            if first[key] != replay[key]:
                raise AssertionError(f"Different {key} on replay")
        print("Tideworks v9 jump, release, high step and win verified. Both runs matched "
              "across 120 publications, 122 captures, trace, 36 stems and mix.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
