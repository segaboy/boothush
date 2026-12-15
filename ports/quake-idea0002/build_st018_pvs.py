"""Cross-compile the freestanding Quake PVS worker as an A32 guest for IDEA-0002."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent


def llvm_tools():
    """Locate the installed LLVM tools, including LLVM-MinGW's bundled Python."""
    override = os.environ.get("BOOTHUSH_ARM_LLVM_BIN")
    if override:
        locations = [override]
    else:
        locations = [Path(sys.executable).resolve().parent.parent.parent / "bin", None]
    for location in locations:
        clang = shutil.which("clang", path=str(location) if location else None)
        lld = shutil.which("ld.lld", path=str(location) if location else None)
        if clang and lld:
            return clang, lld
    raise FileNotFoundError("Set BOOTHUSH_ARM_LLVM_BIN to a directory containing clang and ld.lld")


def build_st018_pvs() -> bytes:
    """Return a raw linked guest image. BootHush loads at address zero, SP=0x3ff0."""
    clang, lld = llvm_tools()
    with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as td:
        def run(*args):
            proc = subprocess.run(args, cwd=td, capture_output=True, text=True, timeout=30,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            if proc.returncode != 0:
                raise RuntimeError(f"{args[0]} exited {proc.returncode}: {proc.stderr[:4096]}")

        run(clang, "--target=arm-none-eabi", "-march=armv4", "-marm", "-Oz",
            "-ffreestanding", "-fno-builtin", "-fomit-frame-pointer", "-fno-unwind-tables",
            "-std=c11", "-Wall", "-Wextra", "-Werror", "-c",
            HERE / "st018_pvs.c", HERE / "pvs_worker.c")
        run(lld, "-m", "armelf", "-T", HERE / "st018_pvs.ld", "--oformat=binary",
            "-o", "st018_pvs.bin", "st018_pvs.o", "pvs_worker.o")
        return (Path(td) / "st018_pvs.bin").read_bytes()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    output = parser.parse_args().output
    image = build_st018_pvs()
    output.parent.mkdir(exist_ok=True, parents=True)
    with output.open("xb") as out:
        out.write(image)
    print(f"{hashlib.sha256(image).hexdigest()}  {output}")
