# PowerVR2 tile renderer

The v16 board adds a bounded packed-color polygon path to the existing
640 by 480 display. See [the register sequence](idea0002-operator-guide.md#powervr2-rendering-on-v16)
for the guest windows, render setup and publication order. Older board
contracts continue to use their original displays.

## Command format

Each record contains eight little-endian words. The guest supplies projected
coordinates and positive inverse depth. CPU FIFO writes and the custom
board's VRAM DMA path enter the same parser.

| Record | Word 0 | Words 1 through 7 |
| --- | --- | --- |
| Polygon | PCW | ISP, TSP, TCW, four reserved words |
| Strip vertex | 0xe0000000 | X, Y, inverse depth, U, V, base ARGB, offset ARGB |
| Last vertex of a strip | 0xf0000000 | Same fields as a strip vertex |
| End of list | 0 | Seven zero words |

Position, depth and UV words are IEEE 754 binary32. U and V are normalized.
Color words use packed 8-bit channels. A strip needs at least three vertices.
Additional vertices complete successive triangles. The same polygon state
can serve multiple strips. Finish the strip before changing state.

One supported textured state uses PCW 0x8484000e, ISP 0xc2000000, TSP
0x2091a0ff and TCW 0x04020000. It selects Gouraud color with offset,
punch-through alpha, greater-or-equal inverse depth and a clamped bilinear
1024 by 1024 ARGB1555 texture at byte offset 0x100000. Store textures
linearly in VRAM. The low 20 TCW bits address eight-byte units.

## Rendering and limits

The model bins projected triangles into a 20 by 15 grid of 32-pixel square
tiles. Pixel centers and a shared edge convention determine coverage. The
opaque pass keeps the closest primitive per sample and shades only the
winner. The punch-through pass samples before taking ownership so alpha
below 127.5 preserves the previous pixel and depth. The model uses
perspective-correct texture coordinates, linear ARGB1555 or RGB565
textures and nearest or bilinear filtering. The target is RGB565, with
zero keyed out during board composition.

A submission is limited to 262,144 words, 8,192 triangles and 32,768
tile references. Incomplete strips, nonfinite coordinates, unsupported
modes, invalid DMA ranges and texture overlap with the output are errors.
Keep live command data separate from the target as well. The board executes
the render synchronously. Tile time, cache contention, interrupts,
translucent lists, twiddling, VQ, mipmaps and modifier volumes are outside
this model.

## Verification

Run the native board_pvr_ta and board_pvr_tiles tests with CTest. The
tests/test_pvr_submission.py integration tests also exercise dual-ARM
submission and the order of the four display layers. The report counts
submitted triangles, nonempty tiles, texture words read and destination
pixels written separately. Full-target writes include clears. The visible
pixel count measures nonzero pixels at this stage of the composite, before
later layers can cover them.
