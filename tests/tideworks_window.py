"""Run the v8, v9 and v10 Tideworks guests in the hidden Win32 BootHush CLI."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from test_idea0002_st018 import fixture_wad, llvm_tools
from build_tideworks import BOARD, BOARD9, BOARD10, START_3D, TICK_US, build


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

        def run(board, images, us, expected, *, campaign=False):
            words = 39 if campaign else 20 if board == BOARD else 27
            ticks = 100000000 if board == BOARD else 200000000
            timeout = 80 if campaign else 30
            proc = subprocess.run([
                exe, *(["--test-campaign", "--dashboard"] if campaign else []),
                "--machine", "custom", "--board", board, "--images", images,
                "--play-window", "--ticks", str(ticks), "--timeout-ms", str(timeout * 1000),
                "--until-us", str(us), "--inspect-bank", f"3do.dram_2m:0x10000:{words * 4}",
            ], capture_output=True, text=True, timeout=timeout + 5,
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
            if board == BOARD10 and expected == "window_closed":
                # Only odd publications advance the script.
                video = result["video"]
                gpu = result["devices"]["ps1.gpu"]
                if (video["source"] != "ps1.gpu" or video["published_frames"] != (547 if campaign else 229) or
                        gpu["display_disabled"] or not gpu["gp0_st018"] or not gpu["gp0_arm60"]):
                    raise AssertionError((video, gpu))
            return struct.unpack(f"<{words}i", bytes.fromhex(result["inspections"][0]["bytes"]))

        # W released with Up held, followed by kill-focus and ignored Right.
        stopped = run(BOARD, v8, 190000, "guest_time_limit")
        if stopped[:3] != (688, 1408, 0) or stopped[-1] != 0:
            raise AssertionError(stopped)
        won = run(BOARD, v8, 9000000, "window_closed")
        if won[:8] != (3472, 2944, 64, 100, 1, 1, 1, 1) or won[11] != 109 or won[-1]:
            raise AssertionError(won)

        def check_jump_route(board, images):
            # Inspect halfway between polls. Up remains down when Space is released.
            # Focus loss clears held and pending inputs. A fresh Space posted
            # without focus must be ignored, even while airborne.
            for poll, x, keys, z, vz in ((1, 688, 513, 41, 41),
                                         (2, 736, 1, 75, 34),
                                         (3, 736, 0, 102, 27)):
                deadline = START_3D + poll * TICK_US + TICK_US // 2
                state = run(board, images, deadline, "guest_time_limit")
                if (state[:3] != (x, 1408, 0) or state[11] != poll or
                        state[19:] != (keys, z, vz, 0, 1, 0, 0, z)):
                    raise AssertionError((board, poll, state))

            # Restart clears the probe jump. A single Space press on the stairs
            # must clear the high rise and permit the same 109-tick victory.
            climbed = run(board, images, 9000000, "window_closed")
            if (climbed[:8] != won[:8] or climbed[11] != 109 or climbed[19] or
                    climbed[20:] != (128, 0, 1, 1, 2, 0, 205)):
                raise AssertionError((board, climbed))

        check_jump_route(BOARD9, build(folder / "guest-3d", folder / "test.wad", ensemble=True, three_d=True))
        check_jump_route(BOARD10, build(folder / "guest-gpu", folder / "test.wad", ensemble=True, gpu=True))
        images = build(folder / "campaign", folder / "test.wad", campaign=True)
        both = run(BOARD10, images, 20000000, "window_closed", campaign=True)
        if (both[:8] != (2944, 3440, 64, 100, 1, 1, 1, 1) or both[11] != 156 or
                both[27:29] != (1, 3) or both[37] != 109 or both[19]):
            raise AssertionError(both)
        print("Hidden Win32 messages verified focus loss, Space release and both campaign exits.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
