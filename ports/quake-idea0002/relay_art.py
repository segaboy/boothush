# SPDX-License-Identifier: GPL-2.0-only
"""Relay station artwork for Tideworks. Original 64×64 indexed pixel art.

Each bank is a ramp from silhouette to highlight. The ARM60 converts RGBX
to 5-bit channels when it uploads the palettes. Slot zero clears sprites.
"""

_RAMPS = (
    "000000 0c0b1d 15142e 201c42 302858 403671 55498c 7566ad",  # violet
    "0c1224 141d35 26314b 364568 506289 7589ab a3bed3 e4f7ff",  # steel
    "0c1a32 10304a 184967 106787 0a9caf 10daea 75fff2 dffff8",  # coolant
    "2c0e22 55112b 852338 b6382f ec4923 ff7925 ffbd59 fff6c4",  # plasma
    "311926 673224 9c4e21 cf7616 f7a322 ffd034 ffeb72 fffed4",  # brass
    "301733 5a1636 8c1543 b52040 e63445 ff555d ff9898 ffeaea",  # enamel
)
V, S, C, O, G, R = (range(i, i + 8) for i in range(0, 48, 8))
INK = V[1]


class _Sheet(bytearray):
    def box(self, x, y, w, h, color, cut=0):
        """Filled rectangle with optional clipped corners."""
        for j in range(h):
            d = max(0, cut - min(j, h - 1 - j))
            start = 64 * (y + j) + x + d
            self[start:start+w-2*d] = bytes([color]) * (w - 2*d)

    def lamp(self, x, y, w, h, colors):
        self.box(x, y, w, h, colors[1], 2)
        self.box(x+1, y+1, w-2, h-2, colors[3], 1)
        self.box(x+2, y+2, w-4, h-4, colors[5])
        self.box(x+3, y+2, w-6, 1, colors[7])

    def plate(self, x, y, w, h, colors):
        self.box(x, y, w, h, INK, 4)
        self.box(x+1, y+1, w-2, h-2, colors[1], 4)
        self.box(x+1, y+1, w-3, h-4, colors[5], 4)
        self.box(x+2, y+2, w-4, h-5, colors[4], 3)
        self.box(x+3, y+3, w-5, h-6, colors[3], 2)
        for col in (x+5, x+w-7):
            for row in (y+4, y+h-7):
                self.box(col, row, 2, 2, colors[1])
                self.box(col, row+1, 1, 1, colors[5])

    def caution(self, x, y, w, h):
        for row in range(h):
            for col in range(w):
                yellow = (col + row) % 12 < 6
                self[(y+row)*64+x+col] = G[5 if not row else 4] if yellow else S[1]


def _turbine_room():
    # Enamel access hatches with paired horizontal cooling lines.
    wall = _Sheet([INK] * 4096)
    wall.plate(0, 0, 64, 46, V)
    wall.box(9, 9, 46, 26, V[2], 5)
    wall.box(9, 10, 46, 23, V[4], 4)
    for y in range(14, 30, 5):
        wall.box(14, y, 36, 3, V[2], 1)
        wall.box(15, y+2, 34, 1, V[6])
    wall.box(25, 36, 14, 3, V[2])
    for x in (26, 30, 34):
        wall.box(x, 37, 3, 1, O[6])
    for y, ramp in ((47, C), (56, S)):
        for i, color in enumerate((2, 4, 6, 5, 4, 3, 1)):
            wall.box(0, y+i, 64, 1, ramp[color])
    for x in (5, 51):
        wall.box(x, 45, 8, 19, INK, 1)
        wall.box(x+1, 46, 6, 16, S[3], 1)
        wall.box(x+2, 47, 1, 14, S[5])
        wall.box(x+3, 52, 2, 3, S[1])
    return wall


def _relay_bank():
    # A luminous conduit between tall, quiet steel columns.
    wall = _Sheet([INK] * 4096)
    for x in (0, 42):
        wall.plate(x, 0, 22, 64, S)
        wall.box(x+6, 10, 10, 42, S[2], 2)
        wall.box(x+7, 11, 7, 38, S[3], 1)
        wall.box(x+13, 12, 1, 36, S[4])
        wall.lamp(x+6, 16, 10, 6, O)
    wall.box(23, 0, 18, 64, C[1])
    for x in (25, 33):
        for i, tone in enumerate((2, 4, 6, 5, 4, 3)):
            wall.box(x+i, 0, 1, 64, C[tone])
    for y in (6, 45):
        wall.box(21, y, 22, 10, INK, 2)
        wall.box(22, y+1, 20, 6, S[3], 2)
        wall.box(24, y+1, 16, 1, S[5])
        wall.box(27, y+3, 10, 2, S[1])
    return wall


def _furnace():
    wall = _Sheet([V[2]] * 4096)
    wall.plate(0, 0, 64, 64, V)
    wall.box(9, 7, 46, 46, INK, 7)
    wall.box(11, 9, 42, 42, O[1], 6)
    for y in (12, 20, 28, 36, 44):
        wall.lamp(14, y, 36, 6, O)
    wall.box(25, 8, 14, 44, S[1])
    wall.box(26, 8, 12, 42, S[3])
    wall.box(27, 8, 2, 42, S[4])
    wall.box(18, 20, 28, 20, INK, 5)
    wall.box(20, 22, 24, 16, S[4], 4)
    wall.box(21, 23, 22, 14, S[2], 4)
    for row in range(14):
        x = 32 - row // 2 if row < 7 else 37 - row // 2
        wall.box(x-2, 23+row, 5 if row not in (6, 7) else 8, 1, G[5])
    wall.caution(14, 55, 36, 4)
    return wall

def _portal(exit_panel):
    art = _Sheet([INK] * 4096)
    for x in (4, 32):
        art.plate(x, 0, 28, 64, S)
        for y in (11, 48):
            art.box(x+5, y, 18, 4, S[2], 1)
            art.box(x+6, y, 16, 1, S[1])
    for x in (0, 60):
        art.box(x, 0, 4, 64, INK)
        art.box(x+1, 2, 2, 60, C[5] if exit_panel else G[5])
    art.box(3, 14, 58, 37, INK, 5)
    if exit_panel:
        art.box(4, 15, 56, 35, C[4], 5)
        art.box(6, 17, 52, 31, C[1], 4)
        art.box(7, 18, 50, 29, C[2], 3)
        # Hand-lettered luminous sign and a lit up-chevron.
        letters = ("111010101110111", "100010100100010", "111001000100010",
                   "100010100100010", "111010101110010")
        for j, row in enumerate(letters):
            for i, bit in enumerate(row):
                if bit == "1":
                    art.box(10+i*3, 27+j*3, 3, 3, C[7])
        for dx in range(-8, 9):
            art.box(32+dx, 19+abs(dx)//2, 1, 2, C[5])
        for x in (11, 35):
            art.lamp(x, 52, 18, 6, C)
    else:
        art.caution(5, 5, 54, 5)
        art.caution(5, 54, 54, 5)
        art.box(5, 16, 54, 33, V[3], 5)
        for x in (7, 46):
            for y in (24, 32, 40):
                art.lamp(x, y, 11, 6, O)
        # Keyhole under a squared-off illuminated shackle.
        art.box(22, 19, 20, 17, G[6], 5)
        art.box(26, 22, 12, 15, V[1], 3)
        art.box(18, 28, 28, 18, G[3], 2)
        art.box(18, 28, 28, 15, G[5], 2)
        art.box(20, 28, 24, 2, G[7])
        art.box(28, 32, 8, 6, INK, 1)
        art.box(30, 37, 4, 4, INK)
    return art


def _deck(roof):
    art = _Sheet([INK] * 4096)
    if roof:
        art.plate(0, 0, 64, 64, V)
        art.box(5, 10, 54, 43, V[2], 4)
        for y in (13, 42):
            art.lamp(10, y, 44, 8, C)
        for y in range(25, 41, 4):
            art.box(9, y, 46, 2, INK, 1)
    else:
        for x in (0, 32):
            for y in (0, 32):
                art.plate(x, y, 32, 32, V)
                art.box(x+4, y+4, 24, 23, S[3], 4)
                art.box(x+5, y+5, 22, 21, S[2], 4)
                for i in range(3):
                    art.box(x+9+i*5, y+14, 4, 3, S[3], 1)
        # A recessed locator beacon at the meeting of the four plates.
        art.box(25, 25, 14, 14, INK, 4)
        art.box(27, 27, 10, 10, V[4], 3)
        art.box(29, 29, 6, 6, C[4], 1)
        art.box(30, 30, 4, 4, C[6])
    return art


def _sentry():
    """Lenses, segmented enamel armor and a pair of hot induction coils."""
    art = _Sheet(4096)
    for x in (9, 45):
        art.box(x, 11, 10, 24, INK, 2)
        art.box(x+3, 7, 4, 14, O[6], 1)
        for y in (10, 14, 18):
            art.box(x-1, y, 12, 3, O[4], 1)
            art.box(x+1, y, 8, 1, O[7])
    for y in range(64):
        for x in range(64):
            u = min(x, 63-x)
            off = y*64+x
            # Swept shoulder blades and blue-white jets.
            if 39 <= y <= 60 and abs(u-10) <= (62-y)//3:
                art[off] = C[7 if y < 51 else 5 if y < 57 else 4]
            if 0 <= u <= 19 and 18+u//2 <= y < 35+u:
                rim = min(u, y-18-u//2, 34+u-y)
                art[off] = INK if rim < 2 else R[6 if rim == 2 else 4 if y < 34 else 2]
                if 5 <= u < 11 and 26 <= y-u//2 < 30:
                    art[off] = O[7]
            dx, dy = 31-u, abs(y-30)
            rim = min(20-dx, 24-dy, 33-dx-dy)
            if rim < 0:
                continue
            art[off] = INK if rim < 2 else O[6] if rim == 2 else R[4 if y < 26 else 2]
            if 9 <= y <= 16 and dx < 7:
                art[off] = R[6 if y < 13 else 5]
            if 40 <= y < 50 and dx < 11:
                art[off] = INK if dx % 4 < 2 else O[4]
            d = dx*dx + dy*dy
            if d < 18*18:
                art[off] = INK if d >= 15*15 else S[4 if y < 30 else 2]
            if d < 13*13:
                art[off] = O[1 if d >= 11*11 else 4 if d >= 9*9 else 6]
                if dx < 3 and dy < 7:
                    art[off] = INK
                if (x-27)**2+(y-26)**2 <= 10:
                    art[off] = G[7]
    return art


def _access_key():
    art = _Sheet(4096)
    for y in range(64):
        for x in range(64):
            along, across = x-y, x+y-63
            r = max(abs(x-46), abs(y-17), (abs(x-46)+abs(y-17))*3//4)
            i = y*64+x
            if -46 <= along <= 14 and abs(across) <= 7:
                art[i] = INK if abs(across) >= 6 else G[7 if across < -3 else 5 if across < 3 else 3]
            if (-45 <= along <= -37 or -33 <= along <= -26) and 6 <= across <= 17:
                art[i] = INK if across > 14 else G[4]
            if 5 <= r <= 16:
                art[i] = INK if r in (5, 6, 15, 16) else G[7 if across < -7 else 5 if across < 3 else 3]
    for x, y in ((36, 8), (50, 31)):
        art.box(x-5, y-1, 11, 3, G[7], 1)
        art.box(x-1, y-5, 3, 11, G[7], 1)
    return art


def _first_aid():
    art = _Sheet(4096)
    art.box(19, 9, 26, 17, INK, 5)
    art.box(21, 11, 22, 14, S[5], 3)
    art.box(25, 15, 14, 9, 0, 1)
    art.box(4, 19, 56, 40, INK, 6)
    art.box(6, 21, 52, 36, C[3], 5)
    art.box(6, 21, 52, 31, C[6], 5)
    art.box(7, 24, 50, 24, C[7], 3)
    for x in (10, 47):
        art.box(x, 21, 7, 35, S[1], 2)
        art.box(x+2, 22, 3, 29, S[4], 1)
        art.box(x-1, 32, 9, 7, S[2], 1)
        art.box(x+1, 34, 5, 2, C[6])
    for x in range(20, 44):
        d = 31-min(x, 63-x)
        for y in range(25, 49):
            if (d-6)**2+(y-32)**2 <= 35 or 32 <= y <= 47-d:
                art[64*y+x] = R[5 if y < 32 else 4 if y < 40 else 2]
    art.box(24, 29, 5, 3, R[7], 1)
    return art


def build_relay_assets() -> bytes:
    """Return the same 41,984-byte layout used by The Sluice."""
    palette = b"".join(bytes.fromhex(rgb) + b"\0" for ramp in _RAMPS for rgb in ramp.split())
    sheets = (_turbine_room(), _relay_bank(), _furnace(), _portal(False), _portal(True),
              _deck(True), _deck(False), _sentry(), _access_key(), _first_aid())
    return palette.ljust(1024, b"\0") + b"".join(sheets)


def build_pads() -> bytes:
    """Direct BGR555 floor pages A, B, powered and electric, facing south.

    The clocked floor hazard uses pale, red-rich highlights so GP0 modulation
    can turn it red. All four sheets use nonzero, opaque 15-bit colors.
    """
    glyphs = (
        ("01110", "11011", "10001", "11111", "10001", "10001", "10001"),
        ("11110", "10001", "10001", "11110", "10001", "10001", "11110"),
    )
    sheets = []
    for number, ramp in enumerate((G, G, C)):
        tile = _Sheet([INK] * 4096)
        tile.plate(0, 0, 64, 64, S)
        tile.box(3, 3, 58, 58, ramp[3], 11)
        tile.box(5, 5, 54, 54, ramp[1], 10)
        tile.box(8, 8, 48, 48, ramp[4], 9)
        tile.box(9, 9, 46, 46, ramp[0], 8)
        tile.box(12, 12, 40, 40, INK, 6)
        for edge in (4, 56):
            for pos in (13, 26, 39):
                tile.box(pos, edge, 12, 4, ramp[5], 1)
                tile.box(edge, pos, 4, 12, ramp[5], 1)
                tile.box(pos+1, edge+1, 10, 1, ramp[7])
                tile.box(edge+1, pos+1, 1, 10, ramp[7])
        if number < 2:
            for j, row in enumerate(glyphs[number]):
                for i, bit in enumerate(row):
                    if bit == "1":
                        tile.box(17+6*i, 16+5*j, 6, 5, ramp[3])
                        tile.box(17+6*i, 14+5*j, 6, 5, ramp[5])
                        if not j or glyphs[number][j-1][i] == "0":
                            tile.box(17+6*i, 14+5*j, 6, 1, ramp[7])
        else:
            # Keep the check distinct from either letter at grazing angles.
            for x in range(14, 50):
                y = 43 - abs(x-26)
                tile.box(x, y-4, 1, 10, C[5])
                tile.box(x, y-4, 1, 3, C[6])
        sheets.append(tile)

    grid = _Sheet([INK] * 4096)
    for y in range(64):
        for x in range(64):
            edge = min(x, y, 63-x, 63-y)
            if edge in (1, 7):
                color = S[4]
            elif 2 <= edge <= 6:
                color = S[6] if (x+y) % 14 < 7 else S[0]
            elif edge >= 9 and (x % 6 == 1 or y % 6 == 1):
                color = S[2]
            else:
                color = INK
            grid[64*y+x] = color
    # A broad white lightning bolt with a cyan edge and a recessed shadow.
    for border, color in ((5, INK), (3, C[4]), (0, C[7])):
        for row in range(40):
            left = 28-row//2 if row < 23 else 33-(row-23)//2
            right = 39-row//2 if row < 17 else 46-(row-17)
            grid.box(left-border, 12+row-border, right-left+2*border, 1+2*border, color)
    sheets.append(grid)

    packed = []
    for ramp in _RAMPS:
        for rgb in ramp.split():
            r, g, b = bytes.fromhex(rgb)
            packed.append(((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10)).to_bytes(2, "little"))
    # Positive Y is south. The south-facing viewer's right is negative X.
    return b"".join(packed[index] for tile in sheets for index in reversed(tile))
