"""Build a synthetic guest and exercise the public C ABI without opening a window."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from test_idea0002_st018 import fixture_wad, llvm_tools
from build_tideworks import BOARD10, build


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
        images = build(root / "game", wad, ensemble=True, gpu=True)
        machine = root / "test.bhm"
        machine.write_text(json.dumps(dict(schema_version="boothush.machine.v1",
                                           base=str(BOARD10.resolve()), hardware="all")), encoding="utf-8")
        subprocess.run([exe, machine, images], check=True, cwd=root, timeout=75)
    return 0


if __name__ == "__main__":
    sys.exit(main())
