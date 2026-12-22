# V18 blits and scanout

Each board command produces eight pixels in `out[0]` through `out[7]`. The
arguments are unsigned 32-bit bridge words. Addresses are byte offsets in
the socket's local bank. Set unused words and flag bits to zero.

The bridge checks all spans, formats, alignment and reserved bits before
touching memory. Rejected commands leave both pixel results and memory
unchanged. Commands that read and write the same bank latch the source
pixels before modifying the destination. Per-bank counters count byte
accesses through this adapter. These counts do not model bus cycles.

## 0 · 3DO MADAM

Render one unpacked, uncoded RGB555 cel row to 3DO VRAM. Argument
`a[0]` selects 16 consecutive source bytes on a halfword boundary.
`a[1]` selects a 32-byte destination row pair on a word boundary. Each
32-bit destination word contains two big-endian pixels at the same X
on successive lines. Bit 0 of `a[2]` selects which line to update.
Bit 1 enables BGND, which writes black. With BGND clear, zero RGB keeps
the destination pixel. The other line always survives.

The adapter's `a[3]` values 0, 1, 2 and 3 retain bit 0, clear it, copy bit
4 to it or copy bit 5 to it respectively. Zero selects the common preserve
case. Both P modes select an opaque copy. Results are the resulting
halfwords including any retained destination pixels. This models the
[source decoder and row-pair layout](https://3dodev.com/doku.php?do=&id=documentation:development:opera:pf25:ppgfldr:ggsfldr:gpgfldr:creating_a_preamble).
Cel control block traversal, arbitrary PIXC programs and projection remain
outside this path.

## 9 · Jaguar TOM

`a[0]` and `a[1]` select source and destination phrases in Jaguar DRAM.
Both start on eight-byte boundaries and cover 16 bytes. The blitter
applies [B_CMD logical functions](https://asterick.github.io/jag-docs/tom/blitter.html)
to eight big-endian 16-bit pixel pairs. `a[2]` supplies the four LFU bits
right justified. Each output bit comes from truth-table entry
`2 * source_bit + destination_bit`. Values 6, 8, 12 and 14 select XOR,
AND, copy and OR. The result words are also written to the destination.
This subset omits Z, interpolation and automatic channel stepping.

## 10 · Lynx Suzy

`a[0]` selects four bytes of literal sprite payload in Lynx DRAM and
`a[1]` the destination byte. The high nibble is the left pixel. When
`a[3]` is nonzero it points at a packed eight-byte translation table
for 16 pen codes. Zero selects identity mapping. The
[Suzy pen rules](https://github.com/asterick/atari-lynx-hardware-reference/blob/main/docs/07-sprite-engine.md)
apply after translation. Normal pen zero retains the old screen pixel.

| Bit of `a[2]` | Effect |
| --- | --- |
| 0 | Reverse source order. |
| 1 | Draw as background, including pen zero. |
| 2 | XOR nonzero pens with the existing pixels. This excludes background mode. |
| 3 | Start in the low nibble. The destination then spans five bytes instead of four. |

Results are the final four-bit pens. Collision storage, sprite list
walking, compression and scaling are omitted.

## 11 and 12 · Nintendo 64 RDP and VI

RDP and VI share RDRAM. A guest can fill a row, then scan that same row
through VI. Choose eight-byte aligned row origins for both commands.

| Socket | `a[0]` | `a[1]` | `a[2]` | `a[3]` | Results |
| --- | --- | --- | --- | --- | --- |
| RDP | Destination | 32-bit fill color | 0 for RGBA5551, 1 for RGBA8888 | 0 | Native pixels stored |
| VI | Source | 0 for RGBA5551, 1 for RGBA8888 | Horizontal step | Initial phase | RGB888 in the low 24 bits |

The [fill cycle](https://ultra64.ca/files/documentation/online-manuals/man/n64man/gdp/gDPSetFillColor.html)
repeats a big-endian word throughout the span. In 16-bit mode its upper
and lower halves alternate. VI reads from the supplied origin with an
unsigned 2.10 step and phase. A zero step selects unity. Output X samples
source pixel `(phase + X * step) >> 10`. The bridge expands a five-bit
channel with `(c << 3) | (c >> 2)` and discards alpha.

For example, RDP arguments `[256, 0xf80107c1, 0]` write alternating red
and green pixels. VI arguments `[256, 0, 512, 0]` yield red, red, green,
green twice. Both operations account for actual bank traffic. They omit
hidden coverage bits, geometry and texture commands, vertical timing,
gamma and antialias filters.

## 20 · Sega CD 315-5548

Render a trace across a single 16 by 16 stamp in Word RAM. Argument
`a[0]` is the nonzero 128-byte aligned stamp base. `a[1]` is the even
destination address of four packed bytes. The
[stamp pattern](https://segaretro.org/images/archive/6/6f/20190509144929%21Mega-CD_Software_Development_Manual.pdf#page=25)
uses four 8 by 8 cells in column order. The high nibble is the left dot.

The four low halfwords `a[2..5]` hold start X and Y in 13.3 format and
signed X and Y increments with 11 fractional bits. Supply negative steps
as 16-bit two's complement with a zero upper halfword. The bridge advances
both coordinates for each dot and wraps within the stamp. For example,
`[256, 384, 56, 0, 0xf800, 0]` draws the first row's first eight pixels
in reverse order. Results are the eight four-bit indices written. The
guest selects the stamp and destination row directly. Stamp-map traversal,
priority modes and completion interrupts remain unimplemented.

## Reproduction

[The original test vectors](../tests/raster_blit.h) check both lines of
a VRAM pair, all 16 Jaguar truth tables, pen mapping and odd nibble
preservation, fill-to-scanout sharing, affine stamp sampling and command
rejection without memory transactions. They test the board operations
above. Complete donor-console compatibility and cycle accuracy remain
unverified.
