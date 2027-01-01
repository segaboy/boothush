# IDEA-0002 v10 PS1 GPU

The v10 board routes two ARM masters to one command stream and one 1 MiB
bank named `ps1.vram_1m`. Guest packets select, texture and draw the geometry.
The board's frame latch samples the GPU's display rectangle. There is no
PlayStation firmware, game-specific drawing path or external emulator.

## First frame

Use aligned little-endian 32-bit writes to GP0 at `0x07000000` and GP1 at
`0x07000004`. A read at GP1 returns GPUSTAT. GP0 reads fault. Keep each
packet and its data together across both masters. For example, use a shared
RAM flag to pass ownership to the second CPU after initialization.

This sequence draws a white triangle over a blue background. Each table row
lists consecutive words for a single port in hexadecimal.

| Port | Words | Effect |
|---|---|---|
| GP1 | `00000000 08000001 05000000 03000000` | Reset, 320×240 NTSC, origin (0,0), enable |
| GP0 | `E3000000 E403BD3F E5000000 E6000000` | Set inclusive clip (0,0) through (319,239), offset zero, masks off |
| GP0 | `02FF0000 00000000 00F00140` | Fill 320×240 |
| GP0 | `20FFFFFF 00200020 00200120 00D00020` | Draw at (32,32), (288,32), (32,208) |
| ARM60 board latch at `0x05000008` | `00000001` | Publish the current display |

The last write is an IDEA-0002 board operation. VRAM remains live, so later
writes can change bank inspections without changing the published frame.
The latch reads 320×240 words starting at GP1(05h)'s X and Y, wrapping each
axis. Display channels expand from five bits to eight by repeating the top
three bits after the original five. Bit 15 is invisible. The latch gives black
with no scanout reads until GP1(08h) selects mode 1 and GP1(03h) enables output.

## Command coverage

The [original device model](../src/board_ps1_gpu.h) consumes up to nine words
per draw packet. The high byte of the first word selects the command. VRAM
addresses use halfwords with X in 0–1023 and Y in 0–511. The least significant
five bits are red, followed by green and blue. GP0 primitive colors use one
byte per channel in the same order.

| GP0 | Operation |
|---|---|
| `00`, `01` | No-op and cache clear. Every texture and palette fetch reads VRAM directly. |
| `02` | Fill. Align X down and width up to multiples of 16 after masking to ten bits. Mask height to nine bits. Zero size skips drawing. Ignore clipping, offset and E6. |
| `20`, `28` | Flat opaque triangle or quad. Quads split into vertices 1/2/3 and 2/3/4. |
| `24`, `25`, `2C`, `2D` | Textured triangle or quad. Even opcodes modulate and odd opcodes use raw color. Alternate XY and UV words. UV1 carries CLUT in its high half and UV2 updates the low nine page bits in E1. |
| `2E`, `2F` | Semi-transparent textured quads. Send nine words as for `2C` or `2D`. The first form modulates and the second takes raw texels. UV2 sets the blend mode as part of the page. |
| `60`, `64`, `65` | Variable rectangles, respectively flat, modulated and raw. Textured sprites use E1 and a single UV/CLUT word after XY. Width and height use ten and nine bits respectively. |
| `62`, `66`, `67` | Semi-transparent forms of the same variable rectangles. The packet layouts are unchanged. E1 bits 5–6 select the blend mode. |
| `A0` | CPU upload. Destination XY and width/height precede the payload. A zero masked dimension means 1024 or 512. Consume each low halfword first, continuing across rows until the rectangle is full. Ignore the final high halfword for an odd area. Both axes wrap. |
| `E1`, `E2` | Draw mode and UV window. E1 controls page, texture depth, polygon dither and sprite flips. `E2000318` tiles the first 64×64 texels in both directions. |
| `E3`, `E4`, `E5` | Inclusive drawing limits and signed offset. Limits reset to (0,0). Decode each vertex component and each offset as signed 11-bit values before addition. |
| `E6` | Bit 0 forces bit 15 on writes. Bit 1 protects existing bit-15 pixels. Applies to drawing and uploads. |

GP1 accepts reset (`00`), command abort (`01`), interrupt acknowledge (`02`),
display disable bit (`03`), DMA off (`04`), display origin (`05`, X in bits
0–9, Y in bits 10–18) and mode (`08`, low byte 1 only). Reset restores
GPUSTAT to `14802000` and cancels pending packets and uploads. Previously
written pixels and counters survive. Abort cancels only the stream in
progress. Acknowledge has no effect because interrupt generation is absent.
From v22 on, mode `11` shows 320×240 in 24-bit color and `04` takes DMA
direction 2. The R3000A then also has the console's own port at `0x1F801810`.
See [the motion decoder](mdec.md). Other commands, DMA directions and display modes report a
`ps1_gpu_command` bus fault with the offending word. This includes
semi-transparent triangles, semi-transparent untextured quads,
fixed-size rectangles, lines, Gouraud shading, VRAM blits and readback.

## Blending rectangles and textured quads

Use `62` to overlay a flat color. Use `66` for a modulated sprite or
`67` for a raw sprite. Use `2E` and `2F` for the equivalent textured quads.
On all four textured commands a zero texel leaves the frame
untouched. The GPU blends a nonzero texel only when its bit 15 (STP)
is set. Otherwise it writes the texel opaquely. Indexed textures take STP
from the palette entry. Modulation precedes blending.

For quads, follow the command and color with four XY and UV pairs.
Place the CLUT selector in the upper half of word 3 and the texture
page in the upper half of word 5, counting the command as word 1.
The page's bits 6–5 override the previous blend mode. For example, the
guest probe uses page `000A` to average raw colors and page `006A` to
add modulated colors at quarter strength. It verifies both triangles
share a diagonal without applying the blend twice.

The table shows the model's per-channel operations on the existing
destination B and incoming color F. The GPU clamps to 0–31 after each
operation. The five-bit rounding convention is deterministic and has
not been checked against physical hardware.

| E1 bits 6–5 | Effect | Result |
|---|---|---|
| 00 | Average | `(B + F) >> 1` |
| 01 | Add | `B + F` |
| 10 | Subtract | `B - F` |
| 11 | Add at quarter strength | `B + (F >> 2)` |

For instance, with drawing enabled and zero offset, send
`E1000020 62000080 000A0008 00040010` to add red to a 16×4 area at
(8,10). Restore E1 before drawing sprites that need a different page.
The normal E6 mask check still protects the old destination. A successful
draw writes bit 15 from the source texel (zero for flat colors) or forces
it high with E6 bit 0. Forcing this output bit does not enable blending.

## Raster and timing limits

For each triangle the model rejects extents above 1023×511 or a zero area,
then evaluates signed edge functions on integer screen coordinates.
Winding is normalized. Top and left edges own ties so adjacent triangles
share a diagonal without double drawing. UVs are affine, rounded to the
nearest integer with half ties upward. This is a reproducible coverage and
interpolation rule. Exact fixed-point GPU rounding has not been verified.

Texture coordinates wrap to eight bits before window substitution. A page
starts on a 64-word X and 256-row Y boundary. Four- and eight-bit indices
are packed low first and select a 16-word-aligned CLUT. Depths 2 and 3
read direct 15-bit color. Only a resolved word of zero skips a pixel.
`8000` is opaque black on opaque commands and blended black on
semi-transparent sprites and textured quads. For each modulated channel, multiply the five-bit
texel by the command byte, discard four low bits, add any 4×4 dither
adjustment and clamp to 0–255 before dropping the last three bits.
`808080` preserves intensity without dithering. Only modulated polygons
can dither. The model preserves texel bit 15 unless E6 forces it on.

The board applies each complete drawing command synchronously. Upload
words take effect as they arrive. Each primitive is bounded by VRAM size
and the drawing limits. There is no device-specific timing, scanline
progress, VBlank, FIFO contention, cache staleness or interlaced display.
GPUSTAT reports fixed ready flags. The E1 display drawing bit is retained
in status without enforcing contention. The high Y page bit is ignored on
this 1 MiB device. Sprite sampling uses unit steps with optional reversal
and omits hardware-revision-specific sampling glitches. The board's fixed
publication area does not reproduce CRT blanking ranges. These limits also
apply to self-overlapping texture and destination regions. Use separate
regions for reproducibility across hardware.

Here a triangle may sample the frame that it draws to. It goes row by row
from the top and from left to right, so a texel above or to the left in the
same triangle already holds its new color. A game can average its picture
with itself a few pixels away to smear it at speed. Set E6 bit 0 before
drawing the picture, because only texels with bit 15 blend. Pixels that were
never drawn stay zero and skip.

## Diagnostics and probes

In `devices["ps1.gpu"]`, `gp0_words` includes payload and `gp1_words` counts
control writes. Check `gp0_arm60`, `gp0_st018` and `unpublished_gp0_words`
for stream ownership and writes since the last latch. `pending` indicates
an incomplete packet or upload at the stop point. `triangles` counts two
per quad, including clipped or rejected triangles. `rectangles` excludes
`fills`. `uploads` counts complete transfers. `pixels_written` counts
successful VRAM word stores, including uploads and overwrites. `vram_reads`
counts texture, palette, destination and display word reads. Blending
and the destination-mask check share one destination read per pixel.
`display_reads` is the display subset. The bank tracks the exclusive byte
high-water mark and a bit per 16-byte block touched.

The host processes scanout, fills and unprotected opaque flat rectangles
in contiguous row segments. A fill or display window that crosses X=1023
starts another segment at X=0 on the same row. Activity accounting uses
each segment's exact byte range and retains the word counts above. Textured
triangles compute one rounded-up 48-bit fractional reciprocal per triangle
to reproduce the integer UV divisions. The guest probes check both axes
wrapping, overlapping writes, UV half ties and maximum triangle extents.

Unless E6 protects the destination, triangles with eight-bit or direct
textures intersect each row with the three inclusive or exclusive edge
limits. The inner loop steps the same rounded UV numerators by addition. It
reads the texel, any palette entry and any blend destination in raster order
so overlapping VRAM remains live. Activity records one span per
uninterrupted run of stores. Transparent gaps split the run. The read count
includes two halfwords per covered indexed sample, one per direct sample and
one extra per blended destination. A guest probe compares this path with the
scalar four-bit path using identical texels, with and without a forced mask
bit. `test_frame_as_its_own_texture` compares a picture that is averaged with
itself against a scalar model in Python.

Opaque 8-bit polygons can use a linear texture address when a shaded
palette is available, both texture windows are inactive and the 256-byte
row fits before column wrap. The renderer uses the maximum sampled byte
and maximum palette index to recover the highest halfword read. It reads
texture indices from live VRAM in draw order. Blending, raw textures,
wrapped pages and palette feedback retain their general paths.
Untextured polygons without destination protection use the same top-left
edge equations to fill one span per scanline. The probe
`test_opaque_cached_page_boundaries_and_flat_edges` compares a clipped
quad at the last byte of a page, a wrapped draw and protected flat
edges against scalar indexed rendering.

Run the [headless guest probes](../tests/tideworks_gpu.py) from a checkout
with `BOOTHUSH_EXE` pointing to the v10-capable executable.

```powershell
python -B tests/tideworks_gpu.py $env:BOOTHUSH_EXE -v
```

## Hardware reference

The technical reference is [PSX-SPX, Graphics Processing Unit](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/).
The implementation uses its [polygon](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/#gpu-render-polygon-commands)
and [rectangle](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/#gpu-render-rectangle-commands)
packet descriptions, [rendering attributes](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/#gpu-rendering-attributes),
[transfer rules](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/#gpu-memory-transfer-commands),
[GP1 controls](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/#gpu-display-control-commands-gp1),
[status fields](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/#gpu-status-register),
[VRAM formats](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/#gpu-video-memory-vram)
and the sections on dithering, [semi-transparency](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/#semi-transparency)
and modulation. This is secondary hardware
documentation. No physical PS1 measurement or independent silicon
comparison was made. The code and guest probes are original. No third-party
emulator code, firmware or assets were imported.
