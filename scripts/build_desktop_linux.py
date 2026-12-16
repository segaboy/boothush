"""Package a verified Linux SDK and the portable BootHush desktop launcher."""
import argparse
import gzip
import io
from pathlib import Path
import sys
import tarfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from package_board import FILES
from update_identity import update_identity

LAUNCHER = b"""#!/bin/sh
set -eu
launcher=$(readlink -f -- "$0")
home=$(dirname -- "$launcher")
if ! python3 -I -B -c 'import sys; sys.exit(sys.version_info < (3, 10))'; then
    echo 'BootHush requires Python 3.10 or newer.' >&2
    exit 1
fi
if [ "${1:-}" != --self-test ] && ! python3 -I -B -c 'import tkinter' 2>/dev/null; then
    echo 'BootHush requires Tk for Python 3 (python3-tk on Ubuntu).' >&2
    exit 1
fi
exec python3 -I -B "$home/App/desktop/app.py" "$@"
"""

# Only include the verified SDK inputs and the original, synthetic demos.
SDK = (*FILES, "bin/boothush", "lib/libboothush_board.so", "include/boothush/board.h",
       "README.md", "examples/Starship.bhc", "examples/port-demo/Starship.bhp",
       "examples/port-demo/Starfield.bin", "examples/port-demo/README.txt",
       "examples/port-demo/Starship/board/base.lock.json",
       "examples/port-demo/Starship/board/machine.bhm",
       "examples/port-demo/Starship/game/ship.bin", "examples/port-demo/Starship/port.json")


def add(archive, name, data=None, mode=0o644):
    entry = tarfile.TarInfo("BootHush/" + name)
    if data is None:
        entry.type, entry.mode = tarfile.DIRTYPE, 0o755
        archive.addfile(entry)
    else:
        entry.mode, entry.size = mode, len(data)
        archive.addfile(entry, io.BytesIO(data))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    for name in SDK:
        source = args.sdk / name
        if not source.is_file() or source.is_symlink():
            parser.error(f"expected a regular file from the staged Linux SDK: {source}")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with (
        args.output.open("xb") as output,
        gzip.GzipFile(filename="", fileobj=output, mode="wb", mtime=0) as compressed,
        tarfile.open(fileobj=compressed, mode="w") as archive,
    ):
        for directory in ("", "Projects", "Builds", "App"):
            add(archive, directory)
        add(archive, "BootHush", LAUNCHER, 0o755)
        add(archive, "App/BootHush.portable", b"boothush.portable.v1\n")
        add(archive, "App/update.json", update_identity("linux-x86_64"))
        for name in sorted(SDK):
            add(archive, "App/" + name, (args.sdk / name).read_bytes(),
                0o755 if name == "bin/boothush" else 0o644)


if __name__ == "__main__":
    main()
