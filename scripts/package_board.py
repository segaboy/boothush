"""Add redistributable custom-board examples and notices to a fresh SDK staging area."""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]

# Keep guest images and local evidence out of the artifact. Use the same
# relative layout as the checkout so the examples can find the SDK and locks.
FILES = (
    "boards/idea0002-full-v18.lock.json", "boards/idea0002-full-v17.lock.json", "boards/all-chips.bhm",
    "boards/idea0002-full-v19.lock.json", "boards/all-chips-v19.bhm",
    "boards/idea0002-full-v20.lock.json", "boards/all-chips-v20.bhm", "docs/media-drive.md",
    "boards/idea0002-full-v21.lock.json", "boards/all-chips-v21.bhm", "docs/aica.md",
    "boards/idea0002-full-v22.lock.json", "boards/all-chips-v22.bhm", "docs/mdec.md",
    "boards/raster-v18/idea0002-full-v18.lock.json", "boards/raster-v18/all-chips-v18.bhm",
    "docs/raster.md", "docs/raster-classic.md", "docs/raster-blit.md",
    "docs/raster-colors.md", "docs/raster-planar.md", "docs/auxiliary.md",
    "boards/atari-dreamcast.bhm", "boards/mips-16bit.bhm", "boards/nes-genesis.bhm",
    "docs/boothush.machine.v1.schema.json", "docs/machines.md", "docs/board-api.md",
    "docs/machine-player.md", "docs/machine-sdk.md", "docs/cartridges.md",
    "docs/cartridge-proposal.md", "docs/game-development.md", "docs/desktop.md", "docs/ports.md",
    "docs/project-layout.md", "docs/project.schema.json", "docs/idle-profile.md",
    "sdk/boothush.py", "sdk/cartridge.py", "sdk/_bhc_archive.py", "sdk/port.py", "sdk/project.py",
    "desktop/app.py", "desktop/workspace.py", "desktop/player.py", "desktop/sound.py",
    "desktop/project_git.py", "desktop/git_panel.py", "desktop/github_projects.py",
    "desktop/source_update.py", "desktop/update.py", "desktop/update_archive.py",
    "desktop/update_apply.py",
    "examples/port_demo.py", "examples/project_paths.py",
    "examples/machine_guests.py", "examples/player.py", "examples/starboard.py",
    "ports/quake-idea0002/guest_asm.py",
    "third_party/moira/LICENSE", "third_party/moira/UPSTREAM.md",
    "third_party/mame-i286/LICENSE", "third_party/mame-i286/README.md",
    "third_party/panel-fonts/LICENSE-Selawik", "third_party/panel-fonts/LICENSE-Cascadia-Mono",
    "third_party/panel-fonts/README.md",
)


def verify(stage, cli, cartridge_output=None):
    # Run the shipped scripts from outside the repository. Missing imports
    # and references back to the source tree must fail before upload.
    with tempfile.TemporaryDirectory(prefix="BootHush package ") as work:
        def example(script, *args):
            return subprocess.run(
                [sys.executable, "-B", "-E", stage / "examples" / script, stage / cli, *args],
                cwd=work, check=True, stdout=subprocess.PIPE, timeout=45, encoding="utf-8",
            ).stdout

        for board in ("atari-dreamcast", "nes-genesis", "mips-16bit"):
            report = json.loads(example("machine_guests.py", board, board, "--run"))["run"]
            if report["status"] != "tick_limit":
                raise RuntimeError(f"{board} stopped at {report['status']}")
            print(f"Verified {board} in package")
        output = example("player.py", "ship")
        if not (Path(work) / "ship" / "run" / "frame.ppm").is_file():
            raise RuntimeError("Player guest did not publish a frame")
        print(output.strip())
        output = example("starboard.py", "cartridge")
        files = list((Path(work) / "cartridge").rglob("*.bhc"))
        if len(files) != 1 or not files[0].stat().st_size:
            raise RuntimeError("Expected one tested cartridge from the staged SDK")
        with (stage / "examples" / "Starship.bhc").open("xb") as game:
            game.write(files[0].read_bytes())
        check = subprocess.run(
            [sys.executable, "-I", "-B", stage / "desktop" / "app.py", "--self-test"],
            cwd=work, check=True, stdout=subprocess.PIPE, timeout=45, encoding="utf-8")
        if json.loads(check.stdout)["sha256"] != json.loads(output)["sha256"]:
            raise RuntimeError("Desktop played a different cartridge")
        # Create the synthetic media outside Git. Include the unassembled demo
        # on both platforms. Leave its private output in temporary storage.
        example("port_demo.py", "port-demo")
        demo = Path(work) / "port-demo"
        assembled = subprocess.run(
            [sys.executable, "-E", "-B", stage / "sdk" / "port.py", "build",
             demo / "Starship.bhp", demo / "Starfield.bin", "assembled.bhc",
             "--boothush", stage / cli], cwd=work, check=True, stdout=subprocess.PIPE,
            timeout=45, encoding="utf-8")
        if json.loads(assembled.stdout)["manifest"].get("private_media") is not True:
            raise RuntimeError("The demonstration port did not produce a private cartridge")
        shutil.copytree(demo, stage / "examples" / "port-demo")
        if cartridge_output is not None:
            with cartridge_output.open("xb") as dest:
                dest.write(files[0].read_bytes())
        print(output.strip())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", type=Path, help="build-specific package directory with bin and lib")
    parser.add_argument("--cartridge-output", type=Path,
                        help="retain the tested cartridge outside the SDK for cross-host comparison")
    args = parser.parse_args()
    stage = args.stage.resolve(strict=True)
    if args.cartridge_output is not None and stage in args.cartridge_output.resolve().parents:
        parser.error("--cartridge-output must be outside the staged SDK")
    if stage == ROOT or not (stage / "bin").is_dir() or not (stage / "lib").is_dir():
        parser.error("expected the staging directory of a built package")
    for relative in FILES:
        dest = stage / relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        with dest.open("xb") as f:
            f.write((ROOT / relative).read_bytes())
    cli = "bin/boothush.exe" if os.name == "nt" else "bin/boothush"
    if not (stage / cli).is_file():
        parser.error("missing " + cli)
    with (stage / "README.md").open("x", encoding="utf-8") as f:
        f.write("# BootHush developer build\n\nRun from the extracted directory with Python 3.10+.\n\n"
                f"```\npython -B examples/machine_guests.py {cli} mips-16bit relay --run\n"
                f"python -B examples/player.py {cli} player\n"
                f"python -B examples/starboard.py {cli} cartridge\n```\n\n"
                "On Linux use `python3`. Choose fresh output folders on each run. "
                "Launch `python -I -B desktop/app.py` with Tk installed. "
                "See [desktop](docs/desktop.md), [ports](docs/ports.md), [cartridges](docs/cartridges.md) "
                "and [starting a game](docs/game-development.md). "
                "See [machine definitions](docs/machines.md), [the SDK](docs/machine-sdk.md), "
                "[the C interface](docs/board-api.md) and [player input](docs/machine-player.md). "
                "For full source and build instructions see [BootHush](https://github.com/segaboy/boothush).\n")
    verify(stage, cli, args.cartridge_output)


if __name__ == "__main__":
    main()
