"""Verify an offscreen board dashboard against an actual BootHush capture.

Run with EVIDENCE_DIR DASHBOARD.bmp [PANEL_DIR] from the same guest run.
Reads only the final display and sidecar captures, without a window.
"""
import argparse
import json
from pathlib import Path
import struct
import subprocess


def pixels(path, width, height=960):
    with path.open("rb") as f:
        magic, length, offset, size, w, h, planes, bits, compression = struct.unpack(
            "<2sI4xIIiiHHI", f.read(34))
        if ((magic, length, offset, size, w, h, planes, bits, compression) !=
                (b"BM", 54 + width * height * 4, 54, 40, width, -height, 1, 32, 0)
                or path.stat().st_size != length):
            raise ValueError(f"expected a complete top-down {width}x{height} dashboard BMP at {path}")
        f.seek(offset)
        return f.read()


def verify(evidence, dashboard, panels, boothush=None):
    height = 1080 if dashboard.stat().st_size == 54 + 1920*1080*4 else 960
    game = height*4//3
    image = pixels(dashboard, 1920, height)
    ppm = (evidence / "frame.ppm").read_bytes()
    w, h = (640, 480) if ppm.startswith(b"P6\n640 480\n") else (320, 240)
    header = f"P6\n{w} {h}\n255\n".encode("ascii")
    if not ppm.startswith(header) or len(ppm) != len(header) + w * h * 3:
        raise ValueError("expected a native 320x240 or 640x480 guest frame")
    manifest = json.loads((evidence / "run_manifest.json").read_bytes())
    settings = manifest.get("presentation", {})
    mode = settings.get("scanlines", "off")
    expected = None
    if settings and (mode != "off" or settings.get("source_width") == 256):
        if not boothush:
            raise ValueError("Use --boothush EXE to verify the presentation filter")
        expected = subprocess.check_output([boothush, "--board-present", evidence,
            "--height", str(height), "--scanlines", mode, "--still"])
        if len(expected) != game * height * 4:
            raise ValueError("Unexpected presentation size")
    # COLORONCOLOR samples the nearest pixel center with ties rounded up.
    # The fourth BMP byte is unused. The panel starts after the 4:3 viewport.
    indices = [(2*x+1)*w//(2*game) for x in range(game)]
    for y in range(height):
        source = (2*y+1)*h//(2*height)
        start = len(header) + source*w*3
        row = ppm[start:start + w*3]
        scan = image[y*1920*4:(y*1920+game)*4]
        for channel in range(3):
            reference = (expected[y*game*4+2-channel:(y+1)*game*4:4] if expected is not None
                         else bytes(row[3*x+channel] for x in indices))
            if scan[2-channel::4] != reference:
                raise ValueError(f"guest screen mismatch on line {y}, channel {channel}")
    print(f"All {game*height:,} display pixels match the 4:3 guest frame.")
    if panels:
        video = manifest["video"]
        if (video["dropped_frames"] or video["captured_frames"] != len(video["samples"])
                or len(list(panels.glob("*.bmp"))) != video["captured_frames"]):
            raise ValueError("expected one panel for every video sample")
        previous, last = None, None
        for index, sample in enumerate(video["samples"], 1):
            data = pixels(panels / f"{index:06d}.bmp", 1920-game, height)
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
    parser.add_argument("--boothush", type=Path)
    args = parser.parse_args()
    verify(args.evidence, args.dashboard, args.panels, args.boothush)
