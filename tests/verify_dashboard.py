"""Verify an offscreen board dashboard against an actual BootHush capture.

Run with EVIDENCE_DIR DASHBOARD.bmp [PANEL_DIR] from the same guest run.
Reads only the final display and sidecar captures, without a window.
"""
import argparse
import json
from pathlib import Path
import struct


def pixels(path, width):
    with path.open("rb") as f:
        magic, length, offset, size, w, h, planes, bits, compression = struct.unpack(
            "<2sI4xIIiiHHI", f.read(34))
        if ((magic, length, offset, size, w, h, planes, bits, compression) !=
                (b"BM", 54 + width * 960 * 4, 54, 40, width, -960, 1, 32, 0)
                or path.stat().st_size != length):
            raise ValueError(f"expected a complete top-down {width}x960 dashboard BMP at {path}")
        f.seek(offset)
        return f.read()


def verify(evidence, dashboard, panels):
    image = pixels(dashboard, 1920)
    ppm = (evidence / "frame.ppm").read_bytes()
    header = b"P6\n320 240\n255\n"
    if not ppm.startswith(header) or len(ppm) != len(header) + 320 * 240 * 3:
        raise ValueError("expected a native 320x240 guest frame")
    # Each 4x4 tile must match one RGB pixel of the actual guest display.
    # The 4th BMP byte is unused, not alpha.
    for y in range(240):
        start = len(header) + y * 320 * 3
        row = ppm[start:start + 320 * 3]
        for j in range(4):
            x = (4*y+j) * 1920 * 4
            scan = image[x:x + 1280 * 4]
            for channel in range(3):
                if scan[2-channel::4] != bytes(v for v in row[channel::3] for _ in range(4)):
                    raise ValueError(f"guest screen mismatch on line {4*y+j}, channel {channel}")
    print("All 1,228,800 display pixels match the 4:3 guest frame.")
    if panels:
        video = json.loads((evidence / "run_manifest.json").read_bytes())["video"]
        if (video["dropped_frames"] or video["captured_frames"] != len(video["samples"])
                or len(list(panels.glob("*.bmp"))) != video["captured_frames"]):
            raise ValueError("expected one panel for every video sample")
        previous, last = None, None
        for index, sample in enumerate(video["samples"], 1):
            data = pixels(panels / f"{index:06d}.bmp", 640)
            publication = sample.get("publication")
            if publication is not None and publication == previous and data != last:
                raise ValueError(f"panel changed during held publication {publication}")
            previous, last = publication, data
        print(f"Checked {video['captured_frames']} synchronized panel images.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("dashboard", type=Path)
    parser.add_argument("panels", type=Path, nargs="?")
    args = parser.parse_args()
    verify(args.evidence, args.dashboard, args.panels)
