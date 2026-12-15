"""Run the real v8 guest in the hidden Win32 test variant of BootHush."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from test_idea0002_st018 import fixture_wad, llvm_tools
from build_tideworks import BOARD, build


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
        images = build(folder / "guest", folder / "test.wad", ensemble=True)

        def run(us, expected):
            proc = subprocess.run([
                exe, "--machine", "custom", "--board", BOARD, "--images", images,
                "--play-window", "--ticks", "100000000", "--timeout-ms", "30000",
                "--until-us", str(us), "--inspect-bank", "3do.dram_2m:0x10000:80",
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
            return struct.unpack("<20i", bytes.fromhex(result["inspections"][0]["bytes"]))

        # W released with Up held, followed by kill-focus and ignored Right.
        stopped = run(190000, "guest_time_limit")
        if stopped[:3] != (688, 1408, 0) or stopped[-1] != 0:
            raise AssertionError(stopped)
        won = run(9000000, "window_closed")
        if won[:8] != (3472, 2944, 64, 100, 1, 1, 1, 1) or won[11] != 109 or won[-1]:
            raise AssertionError(won)
        print("Hidden BootHush key messages reached the guest, won the level and closed via Escape.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
