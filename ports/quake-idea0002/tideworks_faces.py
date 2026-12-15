"""Build Tideworks' BSP29 axial surfaces from the original Sluice layout.

Disk records follow WinQuake/bspfile.h at the revision in UPSTREAM.md.
The three coarse visibility leaves own surfaces via marksurfaces. The guest
draws those lists directly. No offline lightmaps or texture bytes are embedded.
Coordinates are integer Q8 units stored as exactly representable binary32.
"""
from collections import defaultdict
import struct

from tideworks_map import LEVEL, TILE, SITES, build_bsp

CEILING = 384
Z_PLANES = (0, 32, 64, 128, 160, CEILING)
DOOR, EXIT, ROOF, DECK, RISER = 3, 4, 5, 6, 7


def floor_z(x, y):
    """Return elevation in Q8 units for a tile. The third rise needs a jump."""
    if x < 12 or y < 7:
        return 0
    return (32, 64, 160, 128)[min(y - 7, 3)]


def _rectangles(cells):
    """Partition one leaf's horizontal unit tiles into deterministic rectangles."""
    while cells:
        x0, y0 = min(cells, key=lambda p: (p[1], p[0]))
        x1 = x0 + 1
        while (x1, y0) in cells:
            x1 += 1
        y1 = y0 + 1
        while all((x, y1) in cells for x in range(x0, x1)):
            y1 += 1
        for y in range(y0, y1):
            for x in range(x0, x1):
                cells.remove((x, y))
        yield x0, y0, x1, y1


def _surfaces(level=LEVEL, elevation=floor_z):
    """Yield leaf, normal axis, distance, side, material and local rectangle."""
    horizontal = defaultdict(set)
    vertical = defaultdict(set)
    for y, row in enumerate(level):
        for x, tile in enumerate(row):
            if tile not in ".4":
                continue
            # The leaf splits in tideworks_map are X=6 and Y=9.
            leaf = 1 if x < 6 else 2 if y < 9 else 3
            z = elevation(x, y)
            horizontal[leaf, z, 0, DECK].add((x, y))
            horizontal[leaf, CEILING, 1, ROOF].add((x, y))
            for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                nx, ny = x + dx, y + dy
                neighbor = level[ny][nx]  # The outer ring is solid.
                high = CEILING
                if neighbor == "4":
                    material = DOOR
                elif neighbor == ".":
                    high = elevation(nx, ny)
                    if high <= z:
                        continue
                    material = RISER
                else:
                    material = int(neighbor) - 1
                # From a low walkable cell looking toward a positive axis,
                # we see the negative side of the plane at its far boundary.
                axis = 0 if dx else 1
                side = int(dx + dy > 0)
                dist = ((x if dx else y) + side) * TILE
                vertical[leaf, axis, dist, side, material, z, high].add(y if dx else x)

    for (leaf, z, side, material), cells in sorted(horizontal.items()):
        for rect in _rectangles(cells):
            yield leaf, 2, z, side, material, tuple(n * TILE for n in rect)
    for key, cells in sorted(vertical.items()):
        leaf, axis, dist, side, material, low, high = key
        while cells:
            start = stop = min(cells)
            while stop in cells:
                cells.remove(stop)
                stop += 1
            yield leaf, axis, dist, side, material, (start * TILE, low, stop * TILE, high)


def _corners(axis, dist, side, rect):
    """Clockwise from the visible side, as in WinQuake's surface loops."""
    u0, v0, u1, v1 = rect
    loop = [(u0, v0), (u1, v0), (u1, v1), (u0, v1)]
    # The X,Z basis on a Y wall has negative rather than positive handedness.
    if side == (axis == 1):
        loop.reverse()
    for u, v in loop:
        yield ((dist, u, v), (u, dist, v), (u, v, dist))[axis]


def _texinfo(axis, material):
    # One 64-texel repeat per tile. Z increases upward on wall faces.
    s = (0, .25, 0, 0) if axis == 0 else (.25, 0, 0, 0)
    t = (0, .25, 0, 0) if axis == 2 else (0, 0, -.25, 0)
    return struct.pack("<8fii", *s, *t, material, 0)


def build_world(level=LEVEL, sites=SITES, elevation=floor_z, title="Tideworks") -> bytes:
    original = build_bsp(level, sites, title)
    lumps = []
    for offset, size in struct.iter_unpack("<II", original[4:124]):
        lumps.append(bytearray(original[offset:offset + size]))

    # Keep all existing collision and visibility plane indices intact.
    for z in Z_PLANES:
        lumps[1].extend(struct.pack("<4fi", 0, 0, 1, z, 2))
    # Missing texture offsets identify the external sheets in guest memory.
    lumps[2].extend(struct.pack("<9i", 8, *([-1] * 8)))
    vertices, edges, textures = {}, {}, {}
    lumps[12].extend(bytes(4))  # Reserve edge zero so reversal is unambiguous.
    counts = [0] * 4
    for index, (leaf, axis, dist, side, material, rect) in enumerate(sorted(_surfaces(level, elevation))):
        plane = 30 + Z_PLANES.index(dist) if axis == 2 else 15 * axis + dist // TILE - 1
        if (axis, material) not in textures:
            textures[axis, material] = len(textures)
            lumps[6].extend(_texinfo(axis, material))
        tex = textures[axis, material]
        lumps[7].extend(struct.pack("<hhihh4Bi", plane, side, index*4, 4, tex,
                                    255, 255, 255, 255, -1))
        counts[leaf] += 1
        lumps[11].extend(struct.pack("<H", index))

        loop = []
        for point in _corners(axis, dist, side, rect):
            if point not in vertices:
                vertices[point] = len(vertices)
                lumps[3].extend(struct.pack("<3f", *point))
            loop.append(vertices[point])
        for a, b in zip(loop, loop[1:] + loop[:1]):
            if (b, a) in edges:
                edge = -edges[b, a]
            else:
                if (a, b) not in edges:
                    edges[a, b] = len(edges) + 1
                    lumps[12].extend(struct.pack("<HH", a, b))
                edge = edges[a, b]
            lumps[13].extend(struct.pack("<i", edge))

    first = 0
    for leaf, count in enumerate(counts):
        struct.pack_into("<hHH", lumps[10], leaf*28 + 18, CEILING, first, count)
        first += count
    for i in range(2):
        struct.pack_into("<h", lumps[5], i*24 + 18, CEILING)
    struct.pack_into("<f", lumps[14], 20, CEILING)
    struct.pack_into("<ii", lumps[14], 56, 0, first)

    result = bytearray(original[:124])
    for i, lump in enumerate(lumps):
        struct.pack_into("<II", result, 4 + i*8, len(result), len(lump))
        result.extend(lump)
        result.extend(bytes(-len(result) % 4))
    if len(result) > 65532:
        raise ValueError("world exceeds the guest BSP aperture")
    return bytes(result)
