#!/usr/bin/env python3
"""Render a logical PCB inventory from a board lock and its generated ledger.

Registration is the ledger's backend status. It says nothing about guest
participation, physical chip packaging, silicon accuracy or game coverage.
"""
import argparse
import hashlib
import json
from math import ceil
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
LOCK_PATH = ROOT / "boards" / "idea0002-full-v6.lock.json"
BASE_LOCK = ROOT / "boards" / "idea0002-full-v4.lock.json"
FFMPEG = ROOT / "out" / "windows" / "ffmpeg" / "ffmpeg.exe"

FONT_5X7 = {
    " ": [0, 0, 0, 0, 0, 0, 0],
    "0": [0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E],
    "1": [0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E],
    "2": [0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F],
    "3": [0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E],
    "4": [0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02],
    "5": [0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E],
    "6": [0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E],
    "7": [0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08],
    "8": [0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E],
    "9": [0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C],
    "A": [0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
    "B": [0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E],
    "C": [0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E],
    "D": [0x1C, 0x12, 0x11, 0x11, 0x11, 0x12, 0x1C],
    "E": [0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F],
    "F": [0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10],
    "G": [0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F],
    "H": [0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11],
    "I": [0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E],
    "J": [0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C],
    "K": [0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11],
    "L": [0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F],
    "M": [0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11],
    "N": [0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11],
    "O": [0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E],
    "P": [0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10],
    "Q": [0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D],
    "R": [0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11],
    "S": [0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E],
    "T": [0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04],
    "U": [0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E],
    "V": [0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04],
    "W": [0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11],
    "X": [0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11],
    "Y": [0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04],
    "Z": [0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F],
    "-": [0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00],
    "_": [0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F],
    ".": [0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C],
    ":": [0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00],
    "/": [0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10],
    "(": [0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02],
    ")": [0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08],
    "+": [0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00],
    "|": [0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04],
    "%": [0x19, 0x1A, 0x02, 0x04, 0x08, 0x0B, 0x13],
    ">": [0x10, 0x08, 0x04, 0x02, 0x04, 0x08, 0x10],
}


class Canvas:
    def __init__(self, w, h, bg):
        self.w, self.h = w, h
        self.buf = bytearray(bytes(bg) * (w * h))

    def fill(self, x0, y0, x1, y1, col):
        x0, x1 = max(0, x0), min(self.w, x1)
        y0, y1 = max(0, y0), min(self.h, y1)
        if x0 >= x1 or y0 >= y1:
            return
        row = bytes(col) * (x1 - x0)
        stride = self.w * 3
        for y in range(y0, y1):
            off = y * stride + x0 * 3
            self.buf[off:off + len(row)] = row

    def rect(self, x0, y0, x1, y1, col, t=2):
        self.fill(x0, y0, x1, y0 + t, col)
        self.fill(x0, y1 - t, x1, y1, col)
        self.fill(x0, y0, x0 + t, y1, col)
        self.fill(x1 - t, y0, x1, y1, col)

    def circle(self, cx, cy, r, col):
        r2 = r * r
        for y in range(max(0, cy - r), min(self.h, cy + r + 1)):
            dy2 = (y - cy) * (y - cy)
            for x in range(max(0, cx - r), min(self.w, cx + r + 1)):
                if (x - cx) * (x - cx) + dy2 <= r2:
                    off = (y * self.w + x) * 3
                    self.buf[off:off + 3] = bytes(col)

    def text(self, x, y, s, col, scale=2):
        cx = x
        for ch in s.upper():
            glyph = FONT_5X7.get(ch, FONT_5X7[" "])
            for ry, bits in enumerate(glyph):
                for rx in range(5):
                    if bits & (1 << (4 - rx)):
                        self.fill(cx + rx * scale, y + ry * scale, cx + (rx + 1) * scale, y + (ry + 1) * scale, col)
            cx += 6 * scale


def read_lock(path):
    lock = json.loads(path.read_text(encoding="utf-8"))
    payload = {key: val for key, val in lock.items() if key != "lock_sha256"}
    canonical = json.dumps(payload, sort_keys=True, ensure_ascii=False, separators=(",", ":"))
    if hashlib.sha256(canonical.encode()).hexdigest() != lock["lock_sha256"]:
        raise ValueError(f"lock hash mismatch: {path}")
    return lock


def indexed(rows):
    result = {}
    for row in rows:
        iid = row["instance_id"]
        if not iid or iid in result:
            raise ValueError(f"empty or duplicate instance ID: {iid!r}")
        result[iid] = row
    return result


def inventory(lock_path, ledger_path):
    lock = read_lock(lock_path)
    if ledger_path is None:
        ledger_path = lock_path.with_suffix("").with_suffix(".ledger.json")
    ledger = json.loads(ledger_path.read_text(encoding="utf-8"))
    if ledger["board_id"] != lock["board_id"] or ledger["board_lock_sha256"] != lock["lock_sha256"]:
        raise ValueError("generated ledger does not match board lock")
    enabled = {iid: item for iid, item in indexed(lock["instances"]).items() if not item.get("disabled")}
    rows = indexed(ledger["rows"])
    if rows.keys() != enabled.keys() or ledger["total_expected_instances"] != len(enabled):
        raise ValueError("ledger must contain exactly one row per enabled instance")

    # Older generated ledgers call registration "implemented".
    states = {"implemented": True, "registered": True, "unimplemented": False, "missing": False}
    registered = set()
    for iid, row in rows.items():
        item = enabled[iid]
        if (row["profile_hash"] != lock["lock_sha256"] or row["role"] != item["role"]
                or row["backend_kind"] != item.get("backend_kind", "unimplemented")):
            raise ValueError(f"ledger row does not match lock: {iid}")
        if row["evidence_status"] not in states:
            raise ValueError(f"unknown ledger status for {iid}: {row['evidence_status']}")
        if states[row["evidence_status"]]:
            registered.add(iid)

    # Diff donor instances against the pre-expansion lock. This includes
    # companion RAM without relying on a naming convention such as ".addon_".
    base = indexed(read_lock(BASE_LOCK)["instances"])
    names = {d["donor_id"]: d["name"] for d in lock["donors"]}
    by_donor = {}
    board, addons = [], []
    for iid, item in enabled.items():
        donor = item.get("donor_id")
        if not donor:
            board.append(item)
        elif donor not in names:
            raise ValueError(f"unknown donor for {iid}: {donor}")
        elif iid not in base:
            addons.append(item)
        else:
            by_donor.setdefault(donor, []).append(item)
    # Group similarly populated panels so short columns waste less space.
    order = sorted(by_donor, key=lambda d: (-len(by_donor[d]), d))
    groups = [(names[d], by_donor[d]) for d in order]
    return lock, enabled, registered, groups, board, addons


GOLD = (216, 181, 94)
BRIGHT = (249, 216, 128)
SILK = (233, 241, 232)
MUTED = (166, 196, 185)
REGISTERED = (106, 223, 205)
MISSING = (255, 166, 90)
BLACK = (8, 18, 19)
COLUMNS, PITCH, GAP, MARGIN = 6, 416, 12, 38
WIDTH = 2 * MARGIN + COLUMNS * PITCH - GAP
ROW, PANEL_TOP = 48, 44


def layout(groups, board, addons):
    """Pack board services into spare columns and size each band to fit every row."""
    bands = []
    for start in range(0, len(groups), COLUMNS):
        bands.append([(name, items, 1) for name, items in groups[start:start + COLUMNS]])
    if board:
        if not bands or len(bands[-1]) == COLUMNS:
            bands.append([])
        bands[-1].append(("Board services and bridges", board, COLUMNS - len(bands[-1])))
    if addons:
        bands.append([("Cartridge and expansion bay / donor additions since v4", addons, COLUMNS)])

    y = 118
    result = []
    for band in bands:
        height = PANEL_TOP + ROW * max(ceil(len(items) / span) for _, items, span in band)
        col = 0
        for name, items, span in band:
            result.append((col, y, height, span, name, items))
            col += span
        y += height + GAP
    return result, y + 70


def label(canvas, x, center, width, text, color, max_scale=2):
    # Never crop an identifier or silently render unsupported glyphs as spaces.
    scale = min(max_scale, width // (6 * len(text)))
    if scale < 1 or set(text.upper()) - FONT_5X7.keys():
        raise ValueError(f"label cannot be rendered in full: {text!r}")
    canvas.text(x, center - (7 * scale) // 2, text, color, scale)


def draw_chip(c, x, y, item, registered, expansion):
    right = x + PITCH - GAP - 20
    state = REGISTERED if registered else MISSING
    for px in range(x + 10, right - 8, 12):
        c.fill(px, y - 3, px + 5, y + 41, GOLD if expansion else MUTED)
    c.fill(x, y, right, y + 38, (27, 34, 40))
    c.rect(x, y, right, y + 38, GOLD if expansion else (80, 108, 104), 1)
    c.text(x + 6, y + 6, "+" if registered else "-", state)
    label(c, x + 22, y + 13, right - x - 24, item["instance_id"], SILK)
    detail = f"{item['role']} / {item['model']}"
    label(c, x + 22, y + 28, right - x - 24, detail, MUTED, 1)


def write_png(out_png, canvas):
    # Pipe RGB data directly so a pre-existing sibling PPM is never touched.
    ffmpeg = str(FFMPEG) if FFMPEG.is_file() else shutil.which("ffmpeg")
    if not ffmpeg:
        raise ValueError("FFmpeg required in out/windows/ffmpeg or PATH")
    if out_png.exists():
        raise FileExistsError(f"refusing to overwrite {out_png}")
    cmd = [ffmpeg, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24",
           "-video_size", f"{canvas.w}x{canvas.h}", "-i", "pipe:0",
           "-frames:v", "1", "-f", "image2pipe", "-vcodec", "png", "pipe:1"]
    result = subprocess.run(cmd, input=canvas.buf, stdout=subprocess.PIPE, check=True,
                            timeout=30, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    out_png.parent.mkdir(parents=True, exist_ok=True)
    with out_png.open("xb") as f:
        f.write(result.stdout)


def render_blueprint(out_png: Path, lock_path=LOCK_PATH, ledger_path=None):
    lock, enabled, registered, groups, board, addons = inventory(lock_path, ledger_path)
    panels, height = layout(groups, board, addons)
    if height > 8192:
        raise ValueError("inventory exceeds maximum blueprint height of 8192 pixels")
    c = Canvas(WIDTH, height, BLACK)
    c.fill(16, 14, WIDTH - 16, height - 14, (9, 48, 37))
    c.rect(16, 14, WIDTH - 16, height - 14, GOLD, 3)
    for x in (50, WIDTH - 50):
        for y in (48, height - 48):
            c.circle(x, y, 15, GOLD)
            c.circle(x, y, 8, BLACK)
    label(c, 90, 51, 1450, f"BootHush / {lock['board_id']} / logical inventory", SILK, 4)
    c.text(90, 84, f"{len(enabled)} enabled instances   /   {len(groups)} donor panels   /   "
           f"{len(board)} board services   /   {len(addons)} donor additions", MUTED)
    c.text(1590, 40, f"+ Registered {len(registered)}", REGISTERED, 3)
    c.text(2040, 40, f"- Missing {len(enabled) - len(registered)}", MISSING, 3)
    c.text(1590, 84, "Generated ledger only / runtime participation unverified", MUTED)

    drawn = set()
    for col, y, panel_h, span, title, items in panels:
        expansion = items is addons
        x = MARGIN + col * PITCH
        w = span * PITCH - GAP
        c.fill(x, y, x + w, y + panel_h, (35, 30, 19) if expansion else (7, 30, 26))
        c.fill(x, y, x + w, y + 31, (76, 57, 24) if expansion else (15, 68, 55))
        c.rect(x, y, x + w, y + panel_h, GOLD if expansion else (53, 120, 99))
        label(c, x + 10, y + 16, w - 72, title, BRIGHT if expansion else SILK)
        c.text(x + w - 50, y + 9, str(len(items)), BRIGHT)
        for i, item in enumerate(items):
            row, column = divmod(i, span)
            iid = item["instance_id"]
            if iid in drawn:
                raise ValueError(f"duplicate blueprint slot: {iid}")
            draw_chip(c, x + 10 + column * PITCH, y + PANEL_TOP + row * ROW,
                      item, iid in registered, expansion)
            drawn.add(iid)
    if drawn != enabled.keys():
        raise ValueError("blueprint is missing one or more enabled instances")
    c.text(90, height - 54, f"Lock SHA256 / {lock['lock_sha256']}", GOLD)
    for x in range(1190, WIDTH - 110, 15):
        c.fill(x, height - 38, x + 9, height - 4, GOLD)
    write_png(out_png, c)
    return {"board_id": lock["board_id"], "lock_sha256": lock["lock_sha256"],
            "enabled": len(drawn), "registered": len(registered), "missing": len(drawn - registered),
            "donor_additions": len(addons), "board_services": len(board),
            "width": WIDTH, "height": height, "output": str(out_png)}


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--lock", type=Path, default=LOCK_PATH)
    ap.add_argument("--ledger", type=Path, help="defaults to matching .ledger.json beside the lock")
    ap.add_argument("--out", type=Path, help="new PNG file, defaults to out/ for the selected board")
    args = ap.parse_args()
    name = args.lock.with_suffix("").stem.replace("idea0002-full-", "idea0002_mainboard_")
    try:
        result = render_blueprint(args.out or ROOT / "out" / f"{name}_blueprint.png", args.lock, args.ledger)
    except (KeyError, ValueError, OSError, subprocess.SubprocessError) as exc:
        ap.error(str(exc))
    print(json.dumps(result, sort_keys=True))
