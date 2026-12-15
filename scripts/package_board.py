"""Add redistributable custom-board examples and notices to a fresh SDK staging area."""
import argparse
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Keep guest images and local evidence out of the artifact. Use the same
# relative layout as the checkout so the examples can find the SDK and locks.
FILES = (
    "boards/idea0002-full-v17.lock.json", "boards/all-chips.bhm",
    "boards/atari-dreamcast.bhm", "boards/mips-16bit.bhm", "boards/nes-genesis.bhm",
    "docs/boothush.machine.v1.schema.json", "docs/machines.md", "docs/board-api.md",
    "docs/machine-player.md", "docs/machine-sdk.md", "sdk/boothush.py",
    "examples/machine_guests.py", "examples/player.py", "ports/quake-idea0002/guest_asm.py",
    "third_party/moira/LICENSE", "third_party/moira/UPSTREAM.md",
    "third_party/mame-i286/LICENSE", "third_party/mame-i286/README.md",
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", type=Path, help="build-specific package directory with bin and lib")
    stage = parser.parse_args().stage.resolve(strict=True)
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
                f"python -B examples/player.py {cli} player\n```\n\n"
                "On Linux use `python3`. Choose fresh output folders on each run. "
                "See [machine definitions](docs/machines.md), [the SDK](docs/machine-sdk.md), "
                "[the C interface](docs/board-api.md) and [player input](docs/machine-player.md). "
                "For full source and build instructions see [BootHush](https://github.com/segaboy/boothush).\n")


if __name__ == "__main__":
    main()
