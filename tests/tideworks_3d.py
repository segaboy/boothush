"""Boot the v9 Tideworks guest headlessly and probe BSP loading and rendering."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from test_idea0002_st018 import fixture_wad, llvm_tools
from build_tideworks import BOARD9, build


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
        folder = Path(td)
        fixture_wad(folder / "test.wad")
        images = build(folder / "guest", folder / "test.wad", music=False, three_d=True)
        bsp = (images.parent / "tideworks.bsp").read_bytes()
        lumps = list(struct.iter_unpack("<II", bsp[4:124]))

        # The east wall immediately left of the gate is visible at spawn.
        # Identify it from the disk records, independently of the ARM loader.
        tex, size = lumps[6]
        swatch = next(i for i in range(size // 40) if struct.unpack_from(
            "<8fi", bsp, tex + 40*i) == (0, .25, 0, 0, 0, 0, -.25, 0, 1))
        face, size = lumps[7]
        wall = next(i for i in range(size // 20) if struct.unpack_from(
            "<HHIHH", bsp, face + 20*i) == (5, 1, i*4, 4, swatch))

        def run(name, overlay=None, error=0, manifest=images, us=215000):
            cmd = [exe, "--machine", "custom", "--board", BOARD9, "--images", manifest,
                   "--ticks", "20000000", "--timeout-ms", "15000", "--until-us", str(us),
                   "--inspect-bank", "3do.dram_2m:0x10100:4",
                   "--inspect-bank", "3do.dram_2m:0x60000:4",
                   "--inspect-bank", "3do.dram_2m:0x64004:16",
                   "--inspect-bank", f"3do.dram_2m:0x{0x60004 + 32*wall:x}:32",
                   "--inspect-bank", "3do.dram_2m:0x10000:108"]
            if overlay:
                addr, data = overlay
                cmd.extend(["--overlay", f"3do.dram_2m:0x{addr:x}:{data.hex()}"])
            if not error:
                cmd.extend(["--evidence", folder / name])
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=20,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            if proc.returncode:
                raise RuntimeError((name, (proc.stdout + proc.stderr)[:800]))
            result = json.loads(proc.stdout)
            if result["status"] != "guest_time_limit" or result["trace"]["dropped"]:
                raise AssertionError((name, result["status"], result["trace"]["dropped"]))
            status, count, ranges, surface, player = [
                bytes.fromhex(item["bytes"]) for item in result["inspections"]]
            loaded = error in (0, 30)
            got = struct.unpack("<II", status + count)
            if got != (error, 154 if loaded else 0):
                raise AssertionError((name, "guest error and published face count", got))
            if loaded and struct.unpack("<4I", ranges) != (0, 65, 114, 154):
                raise AssertionError((name, "leaf boundaries", ranges.hex()))
            if not error:
                video = result["video"]
                if video["published_frames"] != 1:
                    raise AssertionError((name, "expected the first complete frame", video))
                return struct.unpack("<8i", surface), player, video["frame_ppm_sha256"]

        def patch(lump, offset, data):
            return 0x40000 + lumps[lump][0] + offset, data

        # Change only this texture mapping in emulated memory. Expect identical
        # player state and bounds, a different guest material and new pixels.
        normal, player, frame = run("normal")
        changed, same_player, other = run("repaint", patch(6, 40*swatch + 32, b"\x02"))
        if normal != (0, 1536, 1, 1024, 1280, 0, 384, 1) or changed != normal[:-1] + (2,):
            raise AssertionError(("decoded wall", normal, changed))
        if same_player != player or frame == other:
            raise AssertionError(("material intervention", frame, other))

        # Invalid lists must never be published to the worker. In the final
        # case only the grid changes, leaving a floor above a solid cell.
        cases = (
            ("face length", (0x40000 + 8 + 7*8, struct.pack("<I", 3079))),
            ("fractional vertex", patch(3, 0, struct.pack("<f", 256.5))),
            ("unknown texture", patch(6, 32, b"\x08")),
            ("reserved edge", patch(12, 0, b"\x01")),
            ("leaf face index", patch(11, 0, b"\x01")),
            ("triangle", patch(7, 8, b"\x03")),
            ("invalid surfedge", patch(13, 0, bytes(4))),
            ("off-plane vertex", patch(3, 0, bytes(4))),
            ("floor coverage", (0x38000 + 17, b"1")),
        )
        for code, (name, overlay) in enumerate(cases, 20):
            run(name, overlay, error=code)

        # Keep all paths relative to the same guest directory, removing only
        # the worker from a separate manifest. The ARM must time out visibly.
        doc = json.loads(images.read_bytes())
        doc["images"] = [i for i in doc["images"] if i.get("cpu_id") != "snes.addon_st018"]
        alone = images.with_name("no-worker.json")
        alone.write_text(json.dumps(doc), encoding="ascii")
        run("missing ST018", error=30, manifest=alone, us=500000)
        print("Tideworks v9 loaded 154 faces, rendered a texture change, rejected nine "
              "malformed maps and detected the missing ST018 worker.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
