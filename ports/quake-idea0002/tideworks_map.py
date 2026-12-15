"""Build the original Tideworks map's BSP29 collision and visibility data.

This is a partial map for the custom guest. The axial clip hull subdivides
the tile grid. Two separate render nodes identify the three visibility
regions. There are no polygon faces, lighting or compiled brush models.
The guest draws its own textured walls and handles the moving door.

Disk layout reference: id Software WinQuake/bspfile.h at the revision
recorded in UPSTREAM.md. No external assets or map compiler are required.
"""
import struct


LEVEL = (
    "1111112222222222",
    "1....12........2",
    "1.11.12..22.2..2",
    "1....12..22.2..2",
    "1.....2........2",
    "1.....4........2",
    "1...112....2...2",
    "1....12..222...2",
    "113.332.......22",
    "3.....322222..22",
    "3..33.3........3",
    "3.....3..33....3",
    "3.3...3..33.3533",
    "3...333.....3..3",
    "3.....3........3",
    "3333333333333333",
)

TILE = 256
EMPTY = -1
SOLID = -2


SITES = (
        ("info_player_start", 2, 5),
        ("tide_key", 4, 5),
        ("tide_skimmer", 10, 5),
        ("tide_exit", 13, 12),
        ("tide_door", 6, 5),
        ("tide_medkit", 8, 7),
)


def _entities(sites=SITES, title="Tideworks"):
    text = ['{\n"classname" "worldspawn"\n"message" "' + title + '"\n}\n']
    for name, x, y in sites:
        origin = f"{x * TILE + TILE // 2} {y * TILE + TILE // 2} 0"
        text.append(f'{{\n"classname" "{name}"\n"origin" "{origin}"\n}}\n')
    return "".join(text).encode("ascii") + b"\0"


def _plane(axis, edge):
    # Share the fifteen positive X and fifteen positive Y split planes.
    return 15 * axis + edge - 1


def _clipnodes(level=LEVEL):
    nodes = bytearray(255 * 8)

    def split(i, x, y, width, height, axis):
        if width == height == 1:
            # The dynamic door is traversable in the static hull. Its runtime
            # state can close this cell. The exit panel is always solid.
            return EMPTY if level[y][x] in ".4" else SOLID
        if axis == 0:
            width //= 2
            edge = x + width
            high = split(2 * i + 1, edge, y, width, height, 1)
        else:
            height //= 2
            edge = y + height
            high = split(2 * i + 1, x, edge, width, height, 0)
        low = split(2 * i + 2, x, y, width, height, 1 - axis)
        struct.pack_into("<Ihh", nodes, i * 8, _plane(axis, edge), high, low)
        return i

    split(0, 0, 0, 16, 16, 0)
    return bytes(nodes)


def _bounds(x0, y0, x1, y1):
    return x0 * TILE, y0 * TILE, 0, x1 * TILE, y1 * TILE, TILE


def build_bsp(level=LEVEL, sites=SITES, title="Tideworks") -> bytes:
    """Return the aligned little-endian BSP used by the Tideworks guest."""
    lumps = [b""] * 15
    lumps[0] = _entities(sites, title)
    lumps[1] = b"".join(
        struct.pack("<4fi", 1 - axis, axis, 0, edge * TILE, axis)
        for axis in (0, 1) for edge in range(1, 16)
    )
    # The three one-byte visibility rows describe the open portal. The
    # guest limits the intake's view while the key door is closed.
    lumps[4] = b"\x03\x07\x06"
    entire = _bounds(0, 0, 16, 16)
    east = _bounds(6, 0, 16, 16)
    # Negative render children encode -(leaf + 1), distinct from contents.
    lumps[5] = (struct.pack("<Ihh6hHH", _plane(0, 6), 1, -2, *entire, 0, 0)
                + struct.pack("<Ihh6hHH", _plane(1, 9), -4, -3, *east, 0, 0))
    lumps[9] = _clipnodes(level)
    leaves = [(SOLID, -1, entire), (EMPTY, 0, _bounds(0, 0, 6, 16)),
              (EMPTY, 1, _bounds(6, 0, 16, 9)), (EMPTY, 2, _bounds(6, 9, 16, 16))]
    lumps[10] = b"".join(struct.pack("<ii6hHH4x", contents, vis, *bounds, 0, 0)
                         for contents, vis, bounds in leaves)
    lumps[14] = struct.pack("<9f7i", *entire, 0, 0, 0, 0, 0, -1, -1, 3, 0, 0)

    data = bytearray(4 + 8 * len(lumps))
    struct.pack_into("<i", data, 0, 29)
    for i, lump in enumerate(lumps):
        struct.pack_into("<ii", data, 4 + 8 * i, len(data), len(lump))
        data.extend(lump)
        data.extend(bytes((-len(data)) & 3))
    if len(data) > 65536:
        raise ValueError("Tideworks BSP exceeds the guest map aperture")
    return bytes(data)
