"""Boot the v10 campaign and isolate the three Relay workers in guest RAM."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from test_idea0002_st018 import fixture_wad, llvm_tools
from build_tideworks import BOARD10, START_3D, TICK_US, build, schedule, write_json
from relay_map import RELAY_ROUTE
from tideworks_video import check_audio, check_file, equal


WORKERS = (
    ("sms.cpu_z80a", "sms.ram_8k", "sms"),
    ("atari5200.cpu_6502c", "atari5200.ram_16k", "5200"),
    ("gameboy.cpu_lr35902", "gameboy.wram_8k", "gb"),
)
MASTERS = {
    "3do.cpu_arm60", "dreamcast.aica_arm7", "genesis.cpu_m68000", "genesis.cpu_z80a",
    "neogeo.cpu_z80a", "ngpc.cpu_z80a", "saturn.cpu_m68ec000", "snes.addon_st018",
    "snes.cpu_spc700",
} | {cpu for cpu, _, _ in WORKERS}


def check_replies(result, state, bridge, local, exchanges):
    # Compare all three views: worker scratch RAM, conductor latches, ARM state.
    tag = 0xc0 if exchanges % 2 else 0x40
    for i, (cpu, _, port) in enumerate(WORKERS):
        counters = result["devices"]["board.bridge_m68k_to_" + port]
        equal(cpu, (counters["host_writes"], counters["dev_writes"]), (exchanges, exchanges))
        request, value = local[i]
        equal(cpu, (request, request & 0xc0), (bridge[i], tag))
        equal(cpu, (bridge[i+8], bridge[i+4]), (request, tag | value))
        equal(cpu, value, state[28+i])
        if value > (3, 59, 45)[i]:
            raise AssertionError((cpu, "out of range", value))


def check_capture(folder, result, us):
    """The same boot must change both the video and the audible score."""
    check_audio(folder, result["audio"], us)
    equal("long audio", result["audio"]["stem_limit_samples"], 30 * 44100)
    trace = check_file(folder / "trace.jsonl", result["artifacts"]["trace_sha256"])
    rows = [json.loads(line) for line in trace.splitlines()]
    presses = [r["time_ns"] for r in rows if r["op"] == "controls_read" and r["value"] == 64]
    equal("gate, exit, transition, gate, exit", len(presses), 5)
    lead = [(r["time_ns"], r["value"] & 127) for r in rows if r["op"] == "spc_port_write"
            and r["address"] == 0x300003 and r["value"] != 128]
    equal("Grieg", [pitch for _, pitch in lead[:4]], [59, 61, 62, 64])
    equal("Beethoven", [pitch for ns, pitch in lead if presses[2] < ns < presses[3]], [66, 66, 67])
    equal("gate reprise", [pitch for ns, pitch in lead if ns > presses[3]][:15],
          [78, 78, 79, 81, 81, 79, 78, 76, 74, 74, 76, 78, 76, 74, 74])
    video = result["video"]
    equal("capture", (video["source"], video["captured_frames"], video["dropped_frames"]),
          ("ps1.gpu", (us - 1) // 100000, 0))
    for sample in video["samples"]:
        check_file(folder / "frames" / sample["file"], sample["sha256"])
    # The score card stays on screen while the GPU reloads.
    def image(ns):
        return next(s for s in video["samples"] if s["requested_ns"] >= ns)
    clear = image(presses[1] + 100000000)
    load = image(presses[2] + 50000000)
    spawn = image(presses[2] + 250000000)
    equal("level change", (clear["sha256"] == load["sha256"], load["sha256"] != spawn["sha256"]),
          (True, True))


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
        images = build(root / "game", wad, campaign=True)
        relay = images.parent / "relay.json"
        campaign = images.parent / "campaign.json"

        def run(name, polls, route=relay, patch=None, missing=None, reset=False, invalid=False):
            manifest = images
            if missing is not None:
                cpu = WORKERS[missing][0]
                doc = json.loads(images.read_bytes())
                doc["images"] = [item for item in doc["images"] if item.get("cpu_id") != cpu]
                manifest = images.with_name(name + ".json")
                write_json(manifest, doc)
            # The transition consumes three tick intervals with no polls or draws.
            us = START_3D + (polls + 1 + (3 if route == campaign else 0)) * TICK_US - 1000
            cmd = [exe, "--machine", "custom", "--board", BOARD10, "--images", manifest,
                   "--input", route, "--ticks", "300000000",
                   "--timeout-ms", "120000", "--until-us", str(us)]
            if route != campaign:
                cmd.extend(["--check-stream", "--overlay", "3do.dram_2m:0x1013c:01000000"])
            else:
                cmd.extend(["--evidence", root / "capture", "--long-audio", "--video-fps", "10"])
            if patch:
                cmd.extend(["--overlay", patch])
            for region in ("3do.dram_2m:0x10000:156", "3do.dram_2m:0x10100:4",
                           "3do.dram_2m:0x10140:76", "genesis.work_ram_64k:0x610:11"):
                cmd.extend(["--inspect-bank", region])
            for _, bank, _ in WORKERS:
                cmd.extend(["--inspect-bank", bank + ":0x80:2"])
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=130,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            if proc.returncode:
                raise RuntimeError((name, (proc.stdout + proc.stderr)[:900]))
            result = json.loads(proc.stdout)
            equal(name, (result["status"], result.get("fault"), result["trace"]["dropped"]),
                  ("guest_time_limit", None, 0))
            data, error, job, bridge, *local = [bytes.fromhex(x["bytes"]) for x in result["inspections"]]
            state = struct.unpack("<39i", data)
            job = struct.unpack("<19I", job)
            if missing is not None:
                equal(name, (int.from_bytes(error, "little"), job[:2], state[36], bridge[4+missing]),
                      (31 + missing, (0, 0), 0, 0))
                return
            if invalid:
                equal(name, (int.from_bytes(error, "little"), job[:2], state[36], bridge[6]),
                      (34, (0, 0), 0, 0xee))
                return
            equal(name, error, bytes(4))
            equal(name, {cpu for cpu, m in result["masters"].items() if m["instructions"]}, MASTERS)
            frames = 2 * (polls + 1)
            equal(name, (job[:2], job[11], result["video"]["published_frames"]),
                  ((frames, frames), 0, frames))
            if not 0 < job[10] <= job[18] <= 33334:
                raise AssertionError((name, "render budget", job))
            counts = result["input_accounting"]
            events = len(json.loads(route.read_bytes())["events"])
            equal(name, (counts["scheduled"], counts["delivered"], counts["pending"],
                         counts["controls_reads"]), (events, events, 0, polls))
            if route == campaign:
                check_capture(root / "capture", result, us)
            else:
                audio = result["play"]
                equal(name, (audio["mixed_samples"] > 0, audio.get("audio_error"), audio["output_failures"]),
                      (True, None, 0))
            equal(name, (state[27], state[36]), (1, state[11]+1))
            check_replies(result, state, bridge, local, polls+1 if reset else state[36])
            return state

        for index, (_, _, part) in enumerate(WORKERS):
            run("missing-" + part, 1, missing=index)
        # Return charge 46 on reset. The tag is valid, but the ARM must reject
        # the out-of-range value before it can enter the simulation.
        run("invalid charge", 1, patch="gameboy.wram_8k:0x1e:2e", invalid=True)

        # Open the gate, let the sentry charge for three ticks, then restart.
        restart = root / "restart.json"
        write_json(restart, schedule(RELAY_ROUTE[:2] + [(0, 3), (256, 1)], START_3D))
        fresh = run("restart", 21, restart, reset=True)
        equal("restart", fresh[:12], (640, 896, 0, 100, 0, 0, 0, 0, 2944, 896, 4, 0))
        equal("reset workers", fresh[27:], (1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0))

        # One immediate operand changes in each run. No player data is patched.
        wait = root / "wait.json"
        write_json(wait, schedule(RELAY_ROUTE[:2], START_3D))
        for patch, expected in ((None, (80, 1, 1)), ("gameboy.wram_8k:0x10:03", (100, 0, 0))):
            # Compare against 3 instead of tracking command 2.
            s = run("sentry", 63, wait, patch)
            equal("exposed", (s[:3], s[4:8], s[10:12]), ((1408, 896, 0), (1, 1, 0, 0), (4, 63)))
            equal("health, charge, shots", (s[3], s[30], s[33]), expected)

        grate = root / "grate.json"
        write_json(grate, schedule(RELAY_ROUTE[:6] + [(1, 5)], START_3D))
        for patch, expected in ((None, (80, 51, 1)), ("atari5200.ram_16k:0x218:24", (100, 3, 0))):
            # Wrap after 36 ticks instead of 60, before the live interval.
            s = run("grate", 111, grate, patch)
            equal("on grate", (s[:3], s[11], s[28], s[31], s[33]), ((2416, 2192, 64), 111, 1, 1, 0))
            equal("health, phase, hits", (s[3], s[29], s[32]), expected)

        # Mask both pad bits. The same route reaches the exit but stays locked.
        locked = run("dead pads", 160, patch="sms.ram_8k:0x12:00")
        equal("locked", (locked[7], locked[11], locked[17], locked[28]), (0, 160, 16, 0))
        direct = run("relay", 160)
        equal("exit position", locked[:7], direct[:7])
        equal("direct win", direct[:12], (2944, 3440, 64, 100, 1, 1, 1, 1, 2944, 896, 0, 156))
        equal("jump", direct[20:27], (128, 0, 1, 1, 2, 0, 205))
        equal("workers", direct[27:], (1, 3, 36, 0, 0, 0, 0, 4, 0, 157, 0, 0))
        both = run("campaign", 280, campaign)
        equal("campaign win", both[:35], direct[:35])
        equal("first level and transfers", both[36:], (157, 109, 0))
        if not 0 < both[35] <= 3 * TICK_US:
            raise AssertionError(("level load time", both[35]))
        print(f"12 masters, Relay and campaign wins, 562 campaign frames, load {both[35]} us.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
