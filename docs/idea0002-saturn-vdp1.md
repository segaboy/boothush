# Saturn VDP1 on the v15 board

The [v15 contract](idea0002-operator-guide.md#saturn-sprites-and-low-work-ram-on-v15)
connects a 512 KiB VDP1 VRAM bank to the ARM60 and ST018. The guest
supplies the command list, RGB555 texels, coordinates and lighting.
BootHush executes a bounded subset of the drawing commands. The board
combines the resulting 512x256 page at 1:1 with the 640x480 PVR2 and PS1
display before the [32X display](idea0002-32x-vdp.md).

Sega's [VDP1 User's Manual, ST-013-R3-061694](https://antime.kapsi.fi/sega/files/ST-013-R3-061694.pdf)
describes registers in chapter 4 and command formats and drawing in
chapters 5 and 6. The little-endian ARM bridge, overlay placement, optional
blending with the preceding RGB layer and frame publication are custom board
functions. This model has no VDP2, Saturn CPU or cycle-accurate video timing.

## Registers

Both ARM masters have the same apertures. VRAM starts at 0x0A000000.
Use aligned 16-bit or 32-bit accesses. The low half of a word goes to the
lower address. The register window at 0x0A080000 accepts aligned halfwords.

| Offset | Access | Meaning |
| --- | --- | --- |
| 0x00 | Write | TVMR accepts 0 for normal 16-bit pixels. |
| 0x02 | Write | FBCR accepts 0 for automatic page changes. |
| 0x04 | Write | PTMR accepts 0 for idle or 1 to draw immediately from VRAM byte 0. |
| 0x10 | Read | EDSR bit 1 signals the current list reached END. Bit 0 holds the preceding completion bit captured at page change or plot start. |
| 0x12 | Read | LOPR holds the last command address at page change, divided by eight. |
| 0x14 | Read | COPR holds the most recently fetched command address, divided by eight. |
| 0x20 | Read/write | Board X origin in output pixels, 0 through 128. Default 64. |
| 0x22 | Read/write | Board Y origin in output pixels, 0 through 224. Default 224. |
| 0x24 | Read/write | Board blend extension. Set to 1 before plotting to admit the lower RGB layer for shadow and half-transparency. Default 0. |

Each plot clears the back page to transparent, initializes full-page
clipping and uses local origin (0,0). A completed plot becomes visible on
the next guest frame publication. A second plot before publication
replaces the pending page. Publication without another plot repeats the
front page. Before the first completed plot the layer is blank. A list
containing only END removes all sprites on the next publication.
Overwriting VRAM after PTMR does not change a completed page. Repainting
the host window cannot trigger a plot or a page change.

## Example list

Store these little-endian halfwords starting at VRAM byte zero. Unlisted
words are zero. The example places a 176x104 sprite at (232,328) in
the final display using the default tap position.

| Byte offset | Value | Meaning |
| --- | --- | --- |
| 0x00 | 0x0000 | Normal sprite, then next command. |
| 0x04 | 0x00AC | Direct RGB, Gouraud shading, end codes off, transparent zero. |
| 0x08 | 0x0200 | Source starts at VRAM byte 0x1000. |
| 0x0A | 0x1668 | Width divided by eight in the high byte and height in the low byte. |
| 0x0C | 168 | Page X. |
| 0x0E | 104 | Page Y. |
| 0x1C | 8 | Shading table starts at VRAM byte 0x40. |
| 0x20 | 0x8000 | END. |
| 0x40, 0x42, 0x44, 0x46 | 0x4210 | Four neutral lighting values. |

Supply 18,304 row-major halfwords at 0x1000, then write 1 to PTMR.
A direct RGB pixel sets bit 15, with red in bits 4–0, green in bits
9–5 and blue in bits 14–10. Black is 0x8000. The board displays only
pixels with bit 15 set. A source of zero normally preserves the prior
page pixel. Use 0x00A8 in the mode word for unshaded replacement.

### Command processing

Each command occupies 32 bytes. Bit 15 of the first word ends drawing.
Bits 14–12 select next, assign, call, return, or the corresponding skip
form. The link word at +0x02 uses eight-byte units and must point at a
32-byte boundary. Calls have one return slot. Multiply the texture
and lighting addresses by eight as well.

| Low nibble | Command | Coordinates in bytes relative to the command |
| --- | --- | --- |
| 0 | Normal sprite | A at +0x0C and +0x0E is the top left. |
| 1 | Two-coordinate scaled sprite | A and C (+0x14 and +0x16) specify inclusive top-left and bottom-right points. |
| 8 | User clipping | A and C bound an inclusive page rectangle. |
| 9 | System clipping | C is the inclusive bottom-right limit from (0,0). |
| 10 | Local coordinates | A offsets subsequent sprite coordinates. |

Source width ranges from 8 to 504 in steps of eight and height from
1 to 255. Coordinates use signed 11-bit values. Control bits 4 and 5
flip the texture horizontally and vertically. Scaling uses nearest
texels. The implementation caches repeated source rows. A malformed
address, nested call, unsupported drawing operation or invalid texture
range faults the guest. A plot can fetch at most 4,096 commands including
END. Its work limit is 4,194,304 samples, charged as the sum of source
width and clipped destination width for each visible row. A failed plot
cannot expose a partly drawn page.

### Pixel processing

Mode bits 5–3 must select direct RGB (5). Bit 7 disables end codes.
With end codes enabled the first 0x7FFF in source scan order is skipped
and the second ends that row. Bit 6 disables the transparent-zero test.
Bit 8 enables a checkerboard mesh, bit 10 enables the user clip, and
bit 9 inverts that clip. System clipping always applies.

| Mode bits 2–0 | Effect |
| --- | --- |
| 0 | Replace. |
| 1 | Halve the existing RGB pixel, leaving a blank destination alone. |
| 2 | Halve source luminance. |
| 3 | Average source and an existing RGB destination, or replace on blank. |
| 4 | Gouraud shading. |
| 6, 7 | Shade before half-luminance or half-transparency. |

The four shading words map clockwise from the upper left to corners
A, B, C and D. Values use the same channel order as texels. Subtract
16 from each interpolated five-bit channel to get a signed adjustment.
Clamp the adjusted source channel to 0 through 31. Equal entries give a
uniform tint. The rectangular interpolator uses integer bilinear weights.

With the blend extension enabled a shadow or half-transparent pixel on
blank space retains half the underlying board color. This contribution
is applied at publication. The RGB555 contribution is quantized during
drawing. Further blends halve the retained contribution again. An opaque
replacement cancels it. This behavior is separate from VDP1 arithmetic
between pixels already present on a page.

The subset omits distorted sprites, other zoom anchors, polygons, palette
modes, programmable erase, direct CPU access to the two internal pages,
interrupts, raster timing and exact pre-clipping behavior.

## Verification

The run manifest reports `devices["saturn.vdp1"]`. The detailed dashboard
also includes the report under `gpus`. Command reads count 16 halfwords
per table entry including END. A shaded sprite adds four shading reads.
Texture reads count actual halfword fetches. All three contribute to the
VRAM bank's read count and byte traffic. Pixel writes include overdraw.
Visible pixels count page pixels reaching the board tap before the 32X
layer. Swaps count newly latched pages and frames include repeated scans.

With the build configured under `out/vdp1`, run these headless checks
from the repository root in PowerShell.

```powershell
cmake --build out/vdp1 --target boothush boothush_vdp1_test
ctest --test-dir out/vdp1 -R '^board_vdp1$' --output-on-failure
$env:BOOTHUSH_EXE = (Resolve-Path out/vdp1/boothush.exe).Path
$env:BOOTHUSH_TEST_TMP = (Resolve-Path out/vdp1).Path
python -B -m unittest discover -v -s tests -p test_vdp1.py
```

The native test checks plots, clips, scale, end codes, lighting, color
calculations, page changes and bounded failures. The ARM60/ST018 test
compares every byte of a 640x480 PPM after all four display layers,
checks both status reads and memory counters, then exercises an invalid
register width and a looping command list.
