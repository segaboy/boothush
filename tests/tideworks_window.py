"""Run both Tideworks guests in the hidden Win32 test variant of BootHush."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from test_idea0002_st018 import fixture_wad, llvm_tools
from build_tideworks import BOARD, BOARD9, START_3D, TICK_US, build


def main():
    try:
        llvm_tools()
    except FileNotFoundError as exc:
        if os.environ.get("BOOTHUSH_ARM_LLVM_BIN"):
            raise
        print(exc)
        return 77
    exe = Path(sys.argv[1]).resolve(strict=True)
    if exe.name != "boothush_board_window_test.exe":
        raise ValueError("requires the hidden board test CLI")
    with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as td:
        folder = Path(td)
        fixture_wad(folder / "test.wad")
        v8 = build(folder / "guest", folder / "test.wad", ensemble=True)

        def run(board, images, us, expected):
            words = 27 if board == BOARD9 else 20
            ticks = 200000000 if board == BOARD9 else 100000000
            proc = subprocess.run([
                exe, "--machine", "custom", "--board", board, "--images", images,
                "--play-window", "--ticks", str(ticks), "--timeout-ms", "30000",
                "--until-us", str(us), "--inspect-bank", f"3do.dram_2m:0x10000:{words * 4}",
            ], capture_output=True, text=True, timeout=35,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            if proc.returncode:
                raise RuntimeError((proc.stdout + proc.stderr)[:500])
            result = json.loads(proc.stdout)
            play = result["play"]
            if (result["status"] != expected or play["input"] != "hidden_test_messages" or
                    play["submitted_samples"] or play["rejected_samples"] or
                    play["mixed_samples"] <= 0 or play["suppressed_samples"] != play["mixed_samples"] or
                    result["input_accounting"]["scheduled"] or result["trace"]["dropped"]):
                raise AssertionError((result["status"], play, result["input_accounting"]))
            return struct.unpack(f"<{words}i", bytes.fromhex(result["inspections"][0]["bytes"]))

        # W released with Up held, followed by kill-focus and ignored Right.
        stopped = run(BOARD, v8, 190000, "guest_time_limit")
        if stopped[:3] != (688, 1408, 0) or stopped[-1] != 0:
            raise AssertionError(stopped)
        won = run(BOARD, v8, 9000000, "window_closed")
        if won[:8] != (3472, 2944, 64, 100, 1, 1, 1, 1) or won[11] != 109 or won[-1]:
            raise AssertionError(won)
        v9 = build(folder / "guest-3d", folder / "test.wad", ensemble=True, three_d=True)
        # Inspect halfway between polls. Up remains down when J is released.
        # Focus loss then clears both held and pending inputs. A fresh J
        # posted without focus must be ignored, even while airborne.
        for poll, x, keys, z, vz in ((1, 688, 513, 41, 41),
                                     (2, 736, 1, 75, 34),
                                     (3, 736, 0, 102, 27)):
            deadline = START_3D + poll * TICK_US + TICK_US // 2
            state = run(BOARD9, v9, deadline, "guest_time_limit")
            if (state[:3] != (x, 1408, 0) or state[11] != poll or
                    state[19:] != (keys, z, vz, 0, 1, 0, 0, z)):
                raise AssertionError((poll, state))

        # Restart clears the probe jump. A single J press on the stairs
        # must clear the high rise and permit the same 109-tick victory.
        climbed = run(BOARD9, v9, 9000000, "window_closed")
        if (climbed[:8] != won[:8] or climbed[11] != 109 or climbed[19] or
                climbed[20:] != (128, 0, 1, 1, 2, 0, 205)):
            raise AssertionError(climbed)
        print("Hidden Win32 messages verified J release, focus loss and both Tideworks victories.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
