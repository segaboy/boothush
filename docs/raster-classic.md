# V18 playfields, cards and sprites

A command produces eight samples from left to right. The guest supplies a
byte offset in `a[0]` into the socket's local bank. The table gives the
minimum space required from that offset and the remaining arguments.
Set unused arguments to zero. Invalid argument ranges and incomplete
source spans fail before a bank access. The engines read their banks
without modifying them. Keep source regions clear of any code, stack or
data in shared RAM.

## Atari playfields and line RAM

| Slot | Data at the byte offset | Other arguments | Result |
| --- | --- | --- | --- |
| 1 · ANTIC | 2 mode E bytes in 5200 RAM | None | Four two-bit selectors per byte, most significant pair first |
| 2 · GTIA | 4 bytes in 5200 RAM holding COLBK, COLPF0, COLPF1 and COLPF2 | `a[1]` holds eight selectors, one per nibble, each 0 through 3 | Hue and luminance codes with bit 0 cleared |
| 3 · MARIA | 2 direct-mode 160A bytes in 7800 SRAM | `a[1]` palette 0–7, `a[2]` prior line color 0–31, `a[3]` Kangaroo flag 0 or 1 | Palette times four plus nonzero pixel value. Zero pairs retain the prior color or select background 0 in Kangaroo mode |

For an ANTIC to GTIA transfer, pack `out[x]` at bit `4*x` of the next
command's `a[1]`. The guest owns that transfer. A mode E byte of
`0x1b` selects background and then playfield colors 0, 1 and 2.
MARIA uses a uniform prior line color for the entire operation.

## Cards, characters and sprites

| Slot | Data at the byte offset | Other arguments | Result |
| --- | --- | --- | --- |
| 8 · STIC | 8 bytes of an Intellivision GRAM card | `a[1]` foreground 0–7, `a[2]` background 0–15, `a[3]` row 0–7 | Foreground/background mode color indices. The left pixel uses bit 7 |
| 13 · LSPC2 | 32 bytes of FIX data staged in Neo Geo VRAM | `a[1]` palette 0–15, `a[2]` row 0–7 | Four-bit pixels with palette in the upper nibble. Index zero remains transparent |
| 15 · K2GE | 16 bytes of character data in NGPC VRAM | `a[1]` palette 0–15, `a[2]` row 0–7, `a[3]` bit 0 flips X, bit 1 flips Y | Two-bit pixels with palette in bits 2–5. Index zero remains transparent |
| 16 · 8244 | 8 sprite bytes staged in Odyssey² external RAM | `a[1]` control bits 3–5 select red, green and blue, bit 2 doubles size. `a[2]` display row, `a[3]` half, `a[4]` prior color 0–15 | Set pixels return 8 plus the three-bit BGR code. Clear pixels preserve the prior color |

The FIX reader fetches column pairs at byte offsets 16, 24, 0 and 8
plus the row. Each pair begins with the low nibble. K2GE reads a
little-endian word and starts at bits 15–14 before flipping. For the
8244, bit 0 is the left pixel. Normal size allows rows 0–7 and half 0.
Double size allows rows 0–15 and halves 0 or 1. Each source pixel
occupies a 2 by 2 square.

## Scope and verification

The bridge accepts guest-selected patterns, palettes and row coordinates.
FIX graphics normally come from dedicated graphics storage. The 8244
normally takes its bitmap from sprite registers. These custom-board
operations use equivalent bytes supplied in the listed banks. They omit
the donors' full display lists, character maps, object positioning, beam
timing, priority and collision systems. A command result can be used by
a guest renderer. It does not create a new video output by itself.

[Row tests](../tests/raster_classic.h) cover the ANTIC/GTIA transfer,
MARIA transparency, GRAM color ranges, FIX column order, K2GE flips,
8244 doubling, bank reads and rejected accesses.

## Format references

- [De Re Atari, chapter 2](https://hintermueller.de/dereatari/dereatari-chapter-2.html) and [Altirra Hardware Reference Manual](https://www.atari800xl.eu/docs/reference/altirra-hardware-reference-manual.pdf)
- [7800 Software Guide](https://www.atarihq.com/danb/files/7800%20Software%20Guide.pdf) and [MARIA palette and sprite bits](https://sites.google.com/site/atari7800wiki/graphics-modes/palette-sprite-bits)
- [Intellivision STIC foreground/background mode](https://wiki.intellivision.us/index.php/STIC)
- [Neo Geo FIX format](https://wiki.neogeodev.org/index.php/Fix_graphics_format) and [palette selection](https://wiki.neogeodev.org/index.php/Fix_layer)
- [Console graphics formats, section 9](https://github.com/shonumi/Emu-Docs/blob/master/Nintendo%20Entertainment%20System/consolegfx.txt)
- [G7000 BIOS reference, section 16.4](https://www.videopac.nl/g7kbios.pdf)
