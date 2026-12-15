#!/usr/bin/env python3
"""Build a genuine Quake I WAD2 file featuring the ClasSICK cast from ClasSICK-Assets.

Pure Python standard library (zero external imaging dependencies):
  - Decodes 8-bit RGB/RGBA/Gray/Indexed PNGs using zlib + PNG scanline unfiltering.
  - Area-average downsamples character crops to Quake qpic_t (24x24 HUD faces, UI pics)
    and miptex_t (64x64 + 32x32 + 16x16 + 8x8 mipmaps) dimensions.
  - Builds a unified 256-color Quake PALETTE lump (index 255 reserved for transparency)
    preserving ClasSICK character signature colors, with Floyd-Steinberg dithering.
  - Writes standard Quake WAD2 binary format (wadinfo_t + lumps + lumpinfo_t directory),
    a pinned provenance manifest JSON, and a visual PPM contact sheet decoded back from
    the generated WAD2.

Copyright (C) 2026 Dean Howell and contributing authors.
Source character assets retain GPL-3.0-or-later from ClasSICK-Assets; WAD2 format
compatibility targets id Software Quake I (GPL-2.0).
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
try:
    import zlib
except ImportError:
    zlib = None

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_ASSETS_REPO = Path(os.environ.get("BOOTHUSH_CLASSICK_ASSETS", ROOT.parent / "ClasSICK-Assets"))

# WAD2 lump type constants from WinQuake/wad.h
CMP_NONE = 0
TYP_PALETTE = 64
TYP_QPIC = 66
TYP_MIPTEX = 68

# Pinned ClasSICK-Assets sources (asset_id, relative_path, crop_box_frac (x0,y0,x1,y1))
CHARACTER_SPECS = [
    {
        "char_id": "CHAR-0001",
        "name": "CuRT Watts",
        "role": "Product Communications Manager",
        "asset_id": "AST-0010",
        "rel_path": "characters/crt-companion/portraits/author-v01/curt-watts-author-v01.png",
        "face_lump": "FACE1",
        "wall_lump": "W_CURT",
        "face_crop": (0.08, 0.05, 0.92, 0.89),
        "wall_crop": (0.04, 0.02, 0.96, 0.94),
    },
    {
        "char_id": "CHAR-0002",
        "name": "Dot Reed",
        "role": "Head of Research",
        "asset_id": "AST-0017",
        "rel_path": "characters/index-cabinet/portraits/author-v01/research-lead-author-v01.png",
        "face_lump": "FACE2",
        "wall_lump": "W_DOT",
        "face_crop": (0.06, 0.08, 0.88, 0.90),
        "wall_crop": (0.02, 0.02, 0.98, 0.98),
    },
    {
        "char_id": "CHAR-0003",
        "name": "Chip Shipley",
        "role": "Release Engineering Lead",
        "asset_id": "AST-0038",
        "rel_path": "characters/release-manager/concepts/computer-v01/release-manager-computer-v01.png",
        "face_lump": "FACE3",
        "wall_lump": "W_CHIP",
        "face_crop": (0.20, 0.16, 0.62, 0.68),
        "wall_crop": (0.14, 0.10, 0.74, 0.90),
    },
    {
        "char_id": "CHAR-0004",
        "name": "Wes Weaver",
        "role": "Webmaster",
        "asset_id": "AST-0043",
        "rel_path": "characters/webmaster/expressions/post-blunt-v01/webmaster-post-blunt-v01.png",
        "face_lump": "FACE4",
        "wall_lump": "W_WES",
        "face_crop": (0.20, 0.04, 0.56, 0.54),
        "wall_crop": (0.16, 0.02, 0.72, 0.88),
    },
    {
        "char_id": "CHAR-0005",
        "name": "Seymour Ports",
        "role": "Head of Legacy Platforms",
        "asset_id": "AST-0059",
        "rel_path": "characters/legacy-platforms/concepts/terminal-v01/seymour-ports-working-v05.png",
        "face_lump": "FACE5",
        "wall_lump": "W_SEYMOUR",
        "face_crop": (0.24, 0.10, 0.64, 0.62),
        "wall_crop": (0.14, 0.06, 0.82, 0.92),
    },
]

BRAND_SPECS = [
    {"asset_id": "AST-0001", "rel_path": "brand/logo/classick-logo.png", "lump": "CLASSICK_LOGO"},
    {"asset_id": "AST-0002", "rel_path": "ui/menu/classick-menu-monitor.png", "lump": "MENU_MONITOR"},
]


def paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def _crc32(data: bytes) -> int:
    if zlib is not None:
        return zlib.crc32(data) & 0xFFFFFFFF
    crc = 0xFFFFFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xEDB88320 if (crc & 1) else (crc >> 1)
    return crc ^ 0xFFFFFFFF


def _zlib_store(raw: bytes) -> bytes:
    """Valid RFC 1950 zlib stream using uncompressed DEFLATE blocks (works without C zlib)."""
    if zlib is not None:
        return zlib.compress(raw, 6)
    out = bytearray(b"\x78\x01")
    pos = 0
    n = len(raw)
    while pos < n or (n == 0 and pos == 0):
        chunk = raw[pos:pos + 65535]
        pos += len(chunk)
        final = 1 if pos >= n else 0
        clen = len(chunk)
        out.append(final)
        out.extend(struct.pack("<HH", clen, (~clen) & 0xFFFF))
        out.extend(chunk)
        if n == 0:
            break
    s1, s2 = 1, 0
    for b in raw:
        s1 = (s1 + b) % 65521
        s2 = (s2 + s1) % 65521
    out.extend(struct.pack(">I", (s2 << 16) | s1))
    return bytes(out)


def decode_png_rgba(path: Path) -> tuple[int, int, bytearray]:
    """PNG decoder: uses stdlib zlib when available, or BootHush's bundled FFmpeg fallback."""
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"not a PNG file: {path}")
    pos = 8
    width = height = bit_depth = color_type = 0
    plte = None
    trns = None
    idat = bytearray()
    while pos < len(data):
        length = struct.unpack_from(">I", data, pos)[0]
        ctype = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type, comp, filt, interlace = struct.unpack(">IIBBBBB", chunk)
            if comp != 0 or filt != 0 or interlace != 0:
                raise ValueError(f"unsupported PNG mode in {path}")
        elif ctype == b"PLTE":
            plte = chunk
        elif ctype == b"tRNS":
            trns = chunk
        elif ctype == b"IDAT":
            idat.extend(chunk)
        elif ctype == b"IEND":
            break

    if zlib is None:
        ffmpeg = ROOT / "out" / "windows" / "ffmpeg" / "ffmpeg.exe"
        if not ffmpeg.is_file():
            raise RuntimeError("Python zlib unavailable and bundled ffmpeg.exe not found")
        proc = subprocess.run(
            [str(ffmpeg), "-v", "error", "-i", str(path), "-f", "rawvideo", "-pix_fmt", "rgba", "-"],
            capture_output=True, timeout=15,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
        )
        if proc.returncode != 0 or len(proc.stdout) != width * height * 4:
            raise RuntimeError(f"ffmpeg PNG decode failed for {path}: {proc.stderr.decode('utf-8', 'replace')}")
        return width, height, bytearray(proc.stdout)

    raw = zlib.decompress(bytes(idat))
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[color_type]
    if bit_depth == 1:
        stride = (width * channels + 7) // 8
        bpp = 1
    elif bit_depth == 8:
        stride = width * channels
        bpp = channels
    else:
        raise ValueError(f"unsupported PNG bit_depth={bit_depth} in {path}")

    prev = bytearray(stride)
    out = bytearray(width * height * 4)
    src_off = 0
    for y in range(height):
        ftype = raw[src_off]
        src_off += 1
        row = bytearray(raw[src_off:src_off + stride])
        src_off += stride
        if ftype == 1:
            for i in range(bpp, stride):
                row[i] = (row[i] + row[i - bpp]) & 0xFF
        elif ftype == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ftype == 3:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif ftype == 4:
            for i in range(stride):
                a = row[i - bpp] if i >= bpp else 0
                b = prev[i]
                c = prev[i - bpp] if i >= bpp else 0
                row[i] = (row[i] + paeth(a, b, c)) & 0xFF
        elif ftype != 0:
            raise ValueError(f"invalid PNG filter {ftype} in {path}")
        prev = row

        dst_row = y * width * 4
        if bit_depth == 1 and color_type == 0:
            for x in range(width):
                bit = (row[x >> 3] >> (7 - (x & 7))) & 1
                v = 255 if bit else 0
                d = dst_row + x * 4
                out[d:d + 4] = bytes((v, v, v, 255))
        elif color_type == 2:
            for x in range(width):
                s = x * 3
                d = dst_row + x * 4
                out[d] = row[s]
                out[d + 1] = row[s + 1]
                out[d + 2] = row[s + 2]
                out[d + 3] = 255
        elif color_type == 6:
            out[dst_row:dst_row + width * 4] = row
        elif color_type == 0:
            for x in range(width):
                v = row[x]
                d = dst_row + x * 4
                out[d:d + 4] = bytes((v, v, v, 255))
        elif color_type == 4:
            for x in range(width):
                v, a = row[x * 2], row[x * 2 + 1]
                d = dst_row + x * 4
                out[d:d + 4] = bytes((v, v, v, a))
        elif color_type == 3 and plte is not None:
            for x in range(width):
                idx = row[x]
                d = dst_row + x * 4
                out[d] = plte[idx * 3]
                out[d + 1] = plte[idx * 3 + 1]
                out[d + 2] = plte[idx * 3 + 2]
                out[d + 3] = trns[idx] if (trns is not None and idx < len(trns)) else 255
    return width, height, out


def crop_and_resize_rgba(w: int, h: int, rgba: bytearray, crop_frac, dst_w: int, dst_h: int) -> bytearray:
    """Box-filter (area-averaged) crop and resize to preserve crisp character features."""
    x0 = int(round(crop_frac[0] * w))
    y0 = int(round(crop_frac[1] * h))
    x1 = max(x0 + 1, int(round(crop_frac[2] * w)))
    y1 = max(y0 + 1, int(round(crop_frac[3] * h)))
    cw = x1 - x0
    ch = y1 - y0
    out = bytearray(dst_w * dst_h * 4)
    for dy in range(dst_h):
        sy0 = y0 + (dy * ch) // dst_h
        sy1 = max(sy0 + 1, y0 + ((dy + 1) * ch) // dst_h)
        step_y = max(1, (sy1 - sy0) // 6)
        for dx in range(dst_w):
            sx0 = x0 + (dx * cw) // dst_w
            sx1 = max(sx0 + 1, x0 + ((dx + 1) * cw) // dst_w)
            step_x = max(1, (sx1 - sx0) // 6)
            sr = sg = sb = sa = cnt = 0
            for sy in range(sy0, min(sy1, h), step_y):
                row_off = sy * w * 4
                for sx in range(sx0, min(sx1, w), step_x):
                    o = row_off + sx * 4
                    sr += rgba[o]
                    sg += rgba[o + 1]
                    sb += rgba[o + 2]
                    sa += rgba[o + 3]
                    cnt += 1
            d = (dy * dst_w + dx) * 4
            out[d] = sr // cnt
            out[d + 1] = sg // cnt
            out[d + 2] = sb // cnt
            out[d + 3] = sa // cnt
    return out


def build_classick_palette() -> list[tuple[int, int, int]]:
    """Build a 256-color Quake PALETTE (index 255 = transparency) tuned for the 1984 ClasSICK cast.

    Layout:
      0..215  : 6x6x6 perceptually balanced RGB color cube (216 colors)
      216..231: 16-step warm grayscale / CRT bezel ramp
      232..254: 23 signature ClasSICK character & phosphor accents (CuRT teal, Dot rose/red,
                Chip amber, Wes slate-blue & mint phosphor, Seymour orange phosphor, bronze gate)
      255     : Quake transparent index (magenta key 255, 0, 255)
    """
    pal = []
    levels = (0, 51, 102, 153, 204, 255)
    for r in levels:
        for g in levels:
            for b in levels:
                pal.append((r, g, b))
    # 16 warm CRT-bezel / sepia neutral grays
    for i in range(16):
        t = i / 15.0
        pal.append((
            min(255, int(round(16 + t * 234))),
            min(255, int(round(14 + t * 224))),
            min(255, int(round(11 + t * 204))),
        ))
    # 23 signature ClasSICK hues
    accents = [
        (0, 181, 184),    # CuRT teal 'c'
        (24, 212, 212),   # CuRT bright teal highlight
        (46, 52, 74),     # CuRT navy collar
        (225, 203, 174),  # Warm 1984 CRT plastic beige
        (196, 169, 134),  # CRT casing midtone
        (140, 114, 84),   # CRT casing shadow
        (182, 119, 134),  # Dot Reed dusty-rose gloves
        (113, 63, 77),    # Dot Reed burgundy shoes
        (186, 46, 42),    # Dot Reed red glasses frame
        (168, 72, 34),    # Dot Reed auburn hair
        (240, 168, 48),   # Chip Shipley amber CRT face
        (216, 164, 44),   # Chip Shipley yellow gloves
        (68, 66, 62),     # Chip Shipley charcoal workstation
        (78, 110, 142),   # Wes Weaver slate-blue case
        (56, 82, 108),    # Wes Weaver slate shadow
        (142, 240, 168),  # Wes Weaver pale-mint pixel face
        (186, 86, 52),    # Wes Weaver terracotta hands / rust beanie
        (36, 56, 78),     # Wes Weaver navy sneakers
        (255, 152, 16),   # Seymour Ports bright orange CRT mustache
        (206, 112, 12),   # Seymour Ports deep amber phosphor
        (114, 62, 36),    # Seymour Ports cane & mahogany desk
        (44, 164, 72),    # Sluice gate active emerald green
        (28, 36, 44),     # Deep CRT glass shadow
    ]
    pal.extend(accents)
    pal.append((255, 0, 255))  # Index 255: Quake transparency marker
    assert len(pal) == 256
    return pal


def quantize_to_palette(w: int, h: int, rgba: bytearray, pal: list[tuple[int, int, int]],
                        use_transparency: bool = False, dither: bool = True) -> bytes:
    """Quantize RGBA image to 8-bit indexed palette with optional Floyd-Steinberg error diffusion."""
    # Pre-split palette channels (0..254 opaque)
    pr = [c[0] for c in pal[:255]]
    pg = [c[1] for c in pal[:255]]
    pb = [c[2] for c in pal[:255]]
    cache = {}

    def nearest(r: int, g: int, b: int) -> int:
        key = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)
        hit = cache.get(key)
        if hit is not None:
            return hit
        best_i = 0
        best_d = 1 << 30
        for i in range(255):
            dr = r - pr[i]
            dg = g - pg[i]
            db = b - pb[i]
            # Weighted perceptual Euclidean distance
            d = dr * dr * 3 + dg * dg * 4 + db * db * 2
            if d < best_d:
                best_d = d
                best_i = i
        cache[key] = best_i
        return best_i

    err_r = [0.0] * (w * h)
    err_g = [0.0] * (w * h)
    err_b = [0.0] * (w * h)
    out = bytearray(w * h)
    for y in range(h):
        for x in range(w):
            idx_px = y * w + x
            o = idx_px * 4
            if use_transparency and rgba[o + 3] < 128:
                out[idx_px] = 255
                continue
            r = max(0, min(255, int(round(rgba[o] + err_r[idx_px]))))
            g = max(0, min(255, int(round(rgba[o + 1] + err_g[idx_px]))))
            b = max(0, min(255, int(round(rgba[o + 2] + err_b[idx_px]))))
            ci = nearest(r, g, b)
            out[idx_px] = ci
            if dither:
                dr = (r - pr[ci]) * 0.75
                dg = (g - pg[ci]) * 0.75
                db = (b - pb[ci]) * 0.75
                if x + 1 < w:
                    n = idx_px + 1
                    err_r[n] += dr * (7.0 / 16.0); err_g[n] += dg * (7.0 / 16.0); err_b[n] += db * (7.0 / 16.0)
                if y + 1 < h:
                    if x > 0:
                        n = idx_px + w - 1
                        err_r[n] += dr * (3.0 / 16.0); err_g[n] += dg * (3.0 / 16.0); err_b[n] += db * (3.0 / 16.0)
                    n = idx_px + w
                    err_r[n] += dr * (5.0 / 16.0); err_g[n] += dg * (5.0 / 16.0); err_b[n] += db * (5.0 / 16.0)
                    if x + 1 < w:
                        n = idx_px + w + 1
                        err_r[n] += dr * (1.0 / 16.0); err_g[n] += dg * (1.0 / 16.0); err_b[n] += db * (1.0 / 16.0)
    return bytes(out)


def make_qpic_lump(w: int, h: int, pixels: bytes) -> bytes:
    assert len(pixels) == w * h
    return struct.pack("<II", w, h) + pixels


def make_miptex_lump(name: str, w: int, h: int, rgba_full: bytearray, pal: list[tuple[int, int, int]]) -> bytes:
    """Build a genuine Quake 1 miptex_t lump with all 4 mip levels (1x, 1/2x, 1/4x, 1/8x)."""
    assert w % 16 == 0 and h % 16 == 0
    raw_name = name.encode("ascii")[:15].ljust(16, b"\x00")
    mip0 = quantize_to_palette(w, h, rgba_full, pal, use_transparency=False, dither=True)
    rgba1 = crop_and_resize_rgba(w, h, rgba_full, (0, 0, 1, 1), w // 2, h // 2)
    mip1 = quantize_to_palette(w // 2, h // 2, rgba1, pal, use_transparency=False, dither=True)
    rgba2 = crop_and_resize_rgba(w, h, rgba_full, (0, 0, 1, 1), w // 4, h // 4)
    mip2 = quantize_to_palette(w // 4, h // 4, rgba2, pal, use_transparency=False, dither=False)
    rgba3 = crop_and_resize_rgba(w, h, rgba_full, (0, 0, 1, 1), w // 8, h // 8)
    mip3 = quantize_to_palette(w // 8, h // 8, rgba3, pal, use_transparency=False, dither=False)
    ofs0 = 40
    ofs1 = ofs0 + len(mip0)
    ofs2 = ofs1 + len(mip1)
    ofs3 = ofs2 + len(mip2)
    hdr = raw_name + struct.pack("<IIIIII", w, h, ofs0, ofs1, ofs2, ofs3)
    return hdr + mip0 + mip1 + mip2 + mip3


def make_sluice_wall_rgba(w=64, h=64) -> bytearray:
    """Original 1984 warm-wood & CRT-bezel architectural wall texture for The Sluice."""
    rgba = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            # Panel border + CRT vent slats + warm beige metal sheen
            border = (x < 3 or x >= w - 3 or y < 3 or y >= h - 3)
            rivet = ((x in (6, w - 7)) and (y in (6, h - 7)))
            slat = (12 <= x < w - 12 and 24 <= y < 40 and (y % 4 == 0))
            if rivet:
                r, g, b = 110, 88, 66
            elif border:
                r, g, b = 148, 122, 92
            elif slat:
                r, g, b = 52, 44, 36
            else:
                grain = ((x * 7 + y * 13) % 11) - 5
                r = max(0, min(255, 214 + grain))
                g = max(0, min(255, 190 + grain))
                b = max(0, min(255, 158 + grain))
            o = (y * w + x) * 4
            rgba[o:o + 4] = bytes((r, g, b, 255))
    return rgba


def make_sluice_gate_rgba(monitor_rgba: bytearray, mw: int, mh: int, w=64, h=64) -> bytearray:
    """Original rising bronze/steel sluice gate with centered ClasSICK monitor-c emblem."""
    rgba = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            # Industrial hazard stripe bottom + brushed bronze/slate door
            if y >= h - 8:
                stripe = ((x + y) // 6) & 1
                r, g, b = (240, 168, 48) if stripe else (44, 42, 38)
            elif x < 4 or x >= w - 4 or y < 4:
                r, g, b = 82, 92, 102
            else:
                rib = 14 if (y % 8 == 0) else 0
                r, g, b = 64 + rib, 102 + rib, 96 + rib
            o = (y * w + x) * 4
            rgba[o:o + 4] = bytes((r, g, b, 255))
    # Stamp scaled monitor-c emblem (3x) in center in CuRT teal!
    scale = 3
    ox = (w - mw * scale) // 2
    oy = (h - 8 - mh * scale) // 2
    for my in range(mh):
        for mx in range(mw):
            mo = (my * mw + mx) * 4
            # Monochrome monitor png has black strokes on white background
            if monitor_rgba[mo] < 128:
                for sy in range(scale):
                    for sx in range(scale):
                        tx, ty = ox + mx * scale + sx, oy + my * scale + sy
                        if 0 <= tx < w and 0 <= ty < h:
                            o = (ty * w + tx) * 4
                            rgba[o:o + 4] = bytes((0, 181, 184, 255))
    return rgba


def make_conchars_pixels() -> bytes:
    """Original 128x128 Quake CONCHARS grid (16x16 grid of 8x8 glyphs, index 255 transparent)."""
    # Compact crisp 5x7 glyphs for basic ASCII 32..95 (enough for menus/HUD/status numbers)
    glyphs = {
        "0": (0x3C, 0x66, 0x6E, 0x76, 0x66, 0x66, 0x3C, 0),
        "1": (0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x7E, 0),
        "2": (0x3C, 0x66, 0x06, 0x1C, 0x30, 0x60, 0x7E, 0),
        "3": (0x3C, 0x66, 0x06, 0x1C, 0x06, 0x66, 0x3C, 0),
        "4": (0x0C, 0x1C, 0x3C, 0x6C, 0x7E, 0x0C, 0x0C, 0),
        "5": (0x7E, 0x60, 0x7C, 0x06, 0x06, 0x66, 0x3C, 0),
        "6": (0x3C, 0x60, 0x7C, 0x66, 0x66, 0x66, 0x3C, 0),
        "7": (0x7E, 0x06, 0x0C, 0x18, 0x30, 0x30, 0x30, 0),
        "8": (0x3C, 0x66, 0x66, 0x3C, 0x66, 0x66, 0x3C, 0),
        "9": (0x3C, 0x66, 0x66, 0x3E, 0x06, 0x0C, 0x38, 0),
        "A": (0x18, 0x3C, 0x66, 0x66, 0x7E, 0x66, 0x66, 0),
        "C": (0x3C, 0x66, 0x60, 0x60, 0x60, 0x66, 0x3C, 0),
        "I": (0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0),
        "K": (0x66, 0x6C, 0x78, 0x70, 0x78, 0x6C, 0x66, 0),
        "L": (0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x7E, 0),
        "S": (0x3C, 0x66, 0x60, 0x3C, 0x06, 0x66, 0x3C, 0),
    }
    buf = bytearray([255] * (128 * 128))
    for ch, rows in glyphs.items():
        code = ord(ch)
        gx = (code % 16) * 8
        gy = (code // 16) * 8
        for ry in range(8):
            bits = rows[ry]
            for rx in range(8):
                if bits & (0x80 >> rx):
                    buf[(gy + ry) * 128 + (gx + rx)] = 232  # CuRT teal!
    return bytes(buf)


def write_wad2(lumps: list[tuple[str, int, bytes]], out_path: Path):
    """Serialize authentic Quake 1 WAD2 file (little-endian wadinfo_t + lump payloads + lumpinfo_t table)."""
    out_path.parent.mkdir(parents=True, exist_ok=True)
    body = bytearray()
    dir_entries = []
    cur_pos = 12  # sizeof(wadinfo_t)
    for name, ltype, payload in lumps:
        # 4-byte align lump offsets (standard Quake qfiles/qlumpy convention)
        pad = (4 - (cur_pos & 3)) & 3
        if pad:
            body.extend(b"\x00" * pad)
            cur_pos += pad
        clean = name.lower().encode("ascii")[:15].ljust(16, b"\x00")
        dir_entries.append((cur_pos, len(payload), len(payload), ltype, CMP_NONE, clean))
        body.extend(payload)
        cur_pos += len(payload)

    infotableofs = cur_pos
    directory = bytearray()
    for fpos, dsize, size, ltype, comp, clean in dir_entries:
        directory.extend(struct.pack("<IIIBBBB16s", fpos, dsize, size, ltype, comp, 0, 0, clean))

    header = struct.pack("<4sII", b"WAD2", len(lumps), infotableofs)
    out_path.write_bytes(header + body + directory)


def read_wad2_for_preview(wad_path: Path) -> tuple[list[tuple[int, int, int]], dict]:
    """Parse back the generated WAD2 strictly from disk to prove roundtrip integrity & render preview."""
    raw = wad_path.read_bytes()
    ident, numlumps, ofs = struct.unpack_from("<4sII", raw, 0)
    assert ident == b"WAD2", f"bad WAD2 header: {ident!r}"
    lumps = {}
    for i in range(numlumps):
        fpos, dsize, size, ltype, comp, _, _, name_b = struct.unpack_from("<IIIBBBB16s", raw, ofs + i * 32)
        name = name_b.split(b"\x00", 1)[0].decode("ascii")
        lumps[name] = (ltype, raw[fpos:fpos + size])
    pal_bytes = lumps["palette"][1]
    assert len(pal_bytes) == 768
    pal = [(pal_bytes[i * 3], pal_bytes[i * 3 + 1], pal_bytes[i * 3 + 2]) for i in range(256)]
    return pal, lumps


def write_ppm(path: Path, w: int, h: int, rgb: bytes):
    path.write_bytes(f"P6\n{w} {h}\n255\n".encode("ascii") + rgb)


def write_png_rgb(path: Path, w: int, h: int, rgb: bytes):
    """Pure-stdlib RGB24 PNG writer for crisp visual inspection (works with or without zlib)."""
    def chunk(tag: bytes, payload: bytes) -> bytes:
        crc = _crc32(tag + payload)
        return struct.pack(">I", len(payload)) + tag + payload + struct.pack(">I", crc)

    scanlines = bytearray()
    for y in range(h):
        scanlines.append(0)
        scanlines.extend(rgb[y * w * 3:(y + 1) * w * 3])
    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", _zlib_store(bytes(scanlines))) + chunk(b"IEND", b"")
    path.write_bytes(png)


def render_contact_sheet(wad_path: Path, preview_png: Path, preview_ppm: Path):
    """Render a clean 2x-scaled visual contact sheet directly from the WAD2 lumps."""
    pal, lumps = read_wad2_for_preview(wad_path)
    cw, ch = 360, 224
    canvas = bytearray([24, 28, 34] * (cw * ch))

    def blit_indexed(ix: bytes, iw: int, ih: int, dx: int, dy: int, scale: int = 1):
        for y in range(ih):
            for x in range(iw):
                ci = ix[y * iw + x]
                if ci == 255:
                    continue
                r, g, b = pal[ci]
                for sy in range(scale):
                    for sx in range(scale):
                        tx, ty = dx + x * scale + sx, dy + y * scale + sy
                        if 0 <= tx < cw and 0 <= ty < ch:
                            o = (ty * cw + tx) * 3
                            canvas[o] = r; canvas[o + 1] = g; canvas[o + 2] = b

    # Top banner: CLASSICK_LOGO qpic
    logo_data = lumps["classick_logo"][1]
    lw, lh = struct.unpack_from("<II", logo_data, 0)
    blit_indexed(logo_data[8:], lw, lh, (cw - lw) // 2, 6, scale=1)

    # Row 1: Five 64x64 character wall miptex textures (mip0)
    wall_names = ["w_curt", "w_dot", "w_chip", "w_wes", "w_seymour"]
    for idx, wname in enumerate(wall_names):
        mdata = lumps[wname][1]
        mw, mh, ofs0 = struct.unpack_from("<III", mdata, 16)
        blit_indexed(mdata[ofs0:ofs0 + mw * mh], mw, mh, 8 + idx * 70, 44, scale=1)

    # Row 2: Five 24x24 HUD status faces (2x scaled = 48x48) + Sluice wall & gate miptex (48px cropped/full)
    for idx in range(5):
        fdata = lumps[f"face{idx + 1}"][1]
        fw, fh = struct.unpack_from("<II", fdata, 0)
        blit_indexed(fdata[8:], fw, fh, 16 + idx * 70, 118, scale=2)

    # Bottom row: W_SLUICE_WALL, W_SLUICE_GATE (mip1 32x32) + MENU_MONITOR (2x)
    for idx, mname in enumerate(["w_sluice_wall", "w_sluice_gate"]):
        mdata = lumps[mname][1]
        mw, mh, _, ofs1 = struct.unpack_from("<IIII", mdata, 16)
        blit_indexed(mdata[ofs1:ofs1 + (mw // 2) * (mh // 2)], mw // 2, mh // 2, 16 + idx * 44, 178, scale=1)

    mon_data = lumps["menu_monitor"][1]
    mw, mh = struct.unpack_from("<II", mon_data, 0)
    blit_indexed(mon_data[8:], mw, mh, 114, 178, scale=2)

    # Palette swatch bar at bottom right (16x16 grid, 2x2 per color = 32x32)
    for ci in range(256):
        px = 312 + (ci % 16) * 2
        py = 178 + (ci // 16) * 2
        r, g, b = pal[ci]
        for sy in range(2):
            for sx in range(2):
                o = ((py + sy) * cw + (px + sx)) * 3
                canvas[o] = r; canvas[o + 1] = g; canvas[o + 2] = b

    write_ppm(preview_ppm, cw, ch, bytes(canvas))
    write_png_rgb(preview_png, cw, ch, bytes(canvas))


def build_wad(assets_repo: Path, out_wad: Path, preview_dir: Path | None = None) -> dict:
    pal = build_classick_palette()
    pal_bytes = b"".join(bytes(c) for c in pal)
    lumps: list[tuple[str, int, bytes]] = [("PALETTE", TYP_PALETTE, pal_bytes)]
    provenance_inputs = []

    # Try recording ClasSICK-Assets git HEAD
    assets_commit = "unknown"
    try:
        res = subprocess.run(["git", "-C", str(assets_repo), "rev-parse", "HEAD"],
                             capture_output=True, text=True, timeout=5)
        if res.returncode == 0:
            assets_commit = res.stdout.strip()
    except OSError:
        pass

    # 1. Process all 5 ClasSICK characters into 24x24 HUD faces (FACE1..FACE5) and 64x64 wall miptexes!
    conback_faces = []
    for spec in CHARACTER_SPECS:
        src = assets_repo / spec["rel_path"]
        if not src.is_file():
            raise FileNotFoundError(f"Missing ClasSICK character asset: {src}")
        provenance_inputs.append({
            "char_id": spec["char_id"],
            "name": spec["name"],
            "asset_id": spec["asset_id"],
            "path": spec["rel_path"],
            "sha256": hashlib.sha256(src.read_bytes()).hexdigest(),
            "license": "GPL-3.0-or-later",
        })
        w, h, rgba = decode_png_rgba(src)

        face_rgba = crop_and_resize_rgba(w, h, rgba, spec["face_crop"], 24, 24)
        face_ix = quantize_to_palette(24, 24, face_rgba, pal, use_transparency=False, dither=True)
        lumps.append((spec["face_lump"], TYP_QPIC, make_qpic_lump(24, 24, face_ix)))

        wall_rgba = crop_and_resize_rgba(w, h, rgba, spec["wall_crop"], 64, 64)
        lumps.append((spec["wall_lump"], TYP_MIPTEX, make_miptex_lump(spec["wall_lump"], 64, 64, wall_rgba, pal)))
        conback_faces.append(crop_and_resize_rgba(w, h, rgba, spec["face_crop"], 32, 32))

    # 2. Brand logo (CLASSICK_LOGO 160x32 qpic + W_LOGO 128x32 miptex) & monitor-c menu icon (MENU_MONITOR 16x16)
    logo_src = assets_repo / BRAND_SPECS[0]["rel_path"]
    mon_src = assets_repo / BRAND_SPECS[1]["rel_path"]
    for bspec, bsrc in ((BRAND_SPECS[0], logo_src), (BRAND_SPECS[1], mon_src)):
        provenance_inputs.append({
            "asset_id": bspec["asset_id"],
            "path": bspec["rel_path"],
            "sha256": hashlib.sha256(bsrc.read_bytes()).hexdigest(),
            "license": "GPL-3.0-or-later",
        })

    lw, lh, lrgba = decode_png_rgba(logo_src)
    logo_q_rgba = crop_and_resize_rgba(lw, lh, lrgba, (0, 0, 1, 1), 160, 32)
    logo_q_ix = quantize_to_palette(160, 32, logo_q_rgba, pal, use_transparency=True, dither=False)
    lumps.append(("CLASSICK_LOGO", TYP_QPIC, make_qpic_lump(160, 32, logo_q_ix)))

    # Opaque banner miptex (128x32) over dark CRT glass background
    logo_m_rgba = bytearray([28, 36, 44, 255] * (128 * 32))
    logo_scaled = crop_and_resize_rgba(lw, lh, lrgba, (0, 0, 1, 1), 120, 24)
    for y in range(24):
        for x in range(120):
            s = (y * 120 + x) * 4
            if logo_scaled[s + 3] >= 128:
                d = ((y + 4) * 128 + (x + 4)) * 4
                logo_m_rgba[d:d + 4] = logo_scaled[s:s + 4]
    lumps.append(("W_LOGO", TYP_MIPTEX, make_miptex_lump("W_LOGO", 128, 32, logo_m_rgba, pal)))

    mw, mh, mrgba = decode_png_rgba(mon_src)
    mon_16_rgba = bytearray([0, 0, 0, 0] * (16 * 16))
    for y in range(mh):
        for x in range(mw):
            s = (y * mw + x) * 4
            if mrgba[s] < 128:
                d = ((y + 2) * 16 + (x + 3)) * 4
                mon_16_rgba[d:d + 4] = bytes((0, 181, 184, 255))
    mon_16_ix = quantize_to_palette(16, 16, mon_16_rgba, pal, use_transparency=True, dither=False)
    lumps.append(("MENU_MONITOR", TYP_QPIC, make_qpic_lump(16, 16, mon_16_ix)))

    # 3. Sluice architectural wall & rising gate miptexes
    lumps.append(("W_SLUICE_WALL", TYP_MIPTEX, make_miptex_lump("W_SLUICE_WALL", 64, 64, make_sluice_wall_rgba(), pal)))
    lumps.append(("W_SLUICE_GATE", TYP_MIPTEX, make_miptex_lump("W_SLUICE_GATE", 64, 64, make_sluice_gate_rgba(mrgba, mw, mh), pal)))

    # 4. CONBACK (160x100 cast console backdrop) & CONCHARS (128x128 font)
    conback_rgba = bytearray([28, 36, 44, 255] * (160 * 100))
    # Composite logo at top + all 5 character 32x32 portraits across bottom
    for y in range(24):
        for x in range(120):
            s = (y * 120 + x) * 4
            if logo_scaled[s + 3] >= 128:
                d = ((y + 12) * 160 + (x + 20)) * 4
                conback_rgba[d:d + 4] = logo_scaled[s:s + 4]
    for ci, face32 in enumerate(conback_faces):
        ox = ci * 32
        oy = 52
        for y in range(32):
            for x in range(32):
                s = (y * 32 + x) * 4
                d = ((oy + y) * 160 + (ox + x)) * 4
                conback_rgba[d:d + 4] = face32[s:s + 4]
    conback_ix = quantize_to_palette(160, 100, conback_rgba, pal, use_transparency=False, dither=True)
    lumps.append(("CONBACK", TYP_QPIC, make_qpic_lump(160, 100, conback_ix)))
    lumps.append(("CONCHARS", TYP_QPIC, make_conchars_pixels()))

    # 5. Write WAD2 binary + manifest + optional preview contact sheet
    write_wad2(lumps, out_wad)
    wad_sha = hashlib.sha256(out_wad.read_bytes()).hexdigest()

    manifest = {
        "schema_version": "boothush.classick_wad2.v1",
        "wad_format": "Quake I WAD2",
        "wad_path": str(out_wad),
        "wad_bytes": out_wad.stat().st_size,
        "wad_sha256": wad_sha,
        "assets_repo_commit": assets_commit,
        "license": "GPL-3.0-or-later (ClasSICK-Assets artwork); GPL-2.0 compatible WAD2 layout",
        "inputs": provenance_inputs,
        "lumps": [
            {"name": n.lower(), "type": t, "bytes": len(p)} for n, t, p in lumps
        ],
    }
    manifest_path = out_wad.with_suffix(".wad.manifest.json")
    manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    if preview_dir is not None:
        preview_dir.mkdir(parents=True, exist_ok=True)
        render_contact_sheet(out_wad, preview_dir / "classick_wad_preview.png", preview_dir / "classick_wad_preview.ppm")

    return manifest


def read_sluice_wad(out_dir: Path, wad_path: Path | None = None) -> bytes:
    """Prepare the two 64 KiB WAD banks in the v2-v5 Sluice guest images."""
    # Generate per build. A stale shared out/classick-wad archive must never
    # mask a change to the selected assets or a failed clean build.
    if wad_path is None:
        wad_path = out_dir / "classick_quake.wad"
        build_wad(DEFAULT_ASSETS_REPO, wad_path)
    elif not wad_path.exists():
        build_wad(DEFAULT_ASSETS_REPO, wad_path)
    with wad_path.open("rb") as wad:
        data = wad.read(0x20000 + 1)
    if len(data) > 0x20000:
        raise ValueError(f"WAD exceeds Sluice SDRAM banks 2 and 3 (128 KiB): {wad_path}")
    return data


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--assets-repo", default=DEFAULT_ASSETS_REPO, type=Path)
    p.add_argument("--output", required=True, type=Path)
    p.add_argument("--preview-dir", type=Path, default=None)
    a = p.parse_args()
    manifest = build_wad(a.assets_repo, a.output, a.preview_dir)
    print(json.dumps({"status": "built", "wad_path": manifest["wad_path"], "wad_bytes": manifest["wad_bytes"],
                      "wad_sha256": manifest["wad_sha256"], "num_lumps": len(manifest["lumps"])}))


if __name__ == "__main__":
    main()
