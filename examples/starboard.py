"""Build Starship for the Starboard console and test the cartridge headlessly.

Run python -B examples/starboard.py PATH_TO_BOOTHUSH NEW_OUTPUT_DIRECTORY.
The game uses the original 6502 ship from player.py. No firmware is required.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

import player

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BoardError, BootHush


def build(bh, output):
    """Pack a fresh cartridge, then compare neutral and Right on that file."""
    output.mkdir(parents=True, exist_ok=False)
    cartridge = output / "ship.bhc"
    buttons = output / "buttons.json"
    buttons.write_bytes(json.dumps({"events": [
        {"time_ns": 0, "device_id": "board.player_io", "pin": "buttons", "value": 8}
    ]}, indent=2).encode("utf-8"))

    # Stage the editable board and all of its inputs together. This directory
    # disappears before either run, so a loose guest image cannot mask a bad ZIP.
    with tempfile.TemporaryDirectory(dir=output) as work:
        source = Path(work)
        base = source / "base.lock.json"
        shutil.copyfile(ROOT / "boards" / "idea0002-full-v17.lock.json", base)
        machine, images = source / "machine.bhm", source / "images.json"
        bh.write_machine(machine, base, [player.CPU, player.RAM],
                         board_id="player-example", boot_cpu=player.CPU,
                         console={"id": "org.example.starboard", "name": "Starboard"},
                         player=dict(cpu=player.CPU, memory=player.RAM,
                                     offset=player.FRAME, port=player.PORT))
        binary = source / "ship.bin"
        binary.write_bytes(player.image())
        bh.write_images(images, machine, [
            dict(path=binary, target_id=player.RAM, cpu_id=player.CPU, entry_pc=player.ENTRY)
        ])
        info = bh.pack_cartridge(
            cartridge, machine, images, game_id="org.boothush.example.ship",
            title="Starship", version="0.1.0", build=1,
            extras={"tests/buttons.json": buttons})

    limits = dict(ticks=1_000_000, until_us=650_000, timeout_ms=10_000,
                  inspect=[(player.RAM, player.X, 1)])
    neutral = bh.run_cartridge(cartridge, **limits)
    right = bh.run_cartridge(cartridge, replay=buttons, evidence=output / "run",
                             video_fps=10, **limits)
    observations = dict(
        status=right["status"],
        controls_reads=right["input_accounting"]["controls_reads"],
        published_frames=right["video"]["published_frames"],
        neutral_x=int(neutral["inspections"][0]["bytes"], 16),
        right_x=int(right["inspections"][0]["bytes"], 16))
    expected = dict(status="guest_time_limit", controls_reads=14, published_frames=7,
                    neutral_x=8, right_x=15)
    frame = output / "run" / "frame.ppm"
    if neutral["status"] != expected["status"] or observations != expected or not frame.is_file():
        raise RuntimeError(f"Starship replay failed: neutral={neutral['status']}, right={observations}")
    return dict(cartridge=str(cartridge), sha256=info["sha256"], lock_sha256=info["lock_sha256"],
                console=info["manifest"]["console"], frame=str(frame), **observations)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("boothush", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        report = build(BootHush(args.boothush), args.output)
    except (BoardError, OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as exc:
        parser.error(str(exc))
    print(json.dumps(report, indent=2))
