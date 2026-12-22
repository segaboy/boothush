# V18 tile rows

Seven sockets can decode a row of eight background pixels from a local
memory bank. The guest selects the pattern and requests a row. It can
then use the eight return words directly in a compositor or as palette
indices. These operations model tile fetch, attribute handling and
color lookup. The board supplies the command registers and relocatable
memory windows. It does not emulate a complete console display,
including its native CPU register ports, sprite evaluation, priority,
scrolling, DMA, beam timing or interrupts.

## Command arguments

`a[0]` is the byte offset of the first byte of an 8 by 8 tile in the
socket's bank. `a[1]` selects the display row, from 0 through 7. Write
zero to unused arguments. The operation returns the leftmost pixel in
`out[0]` and the rightmost in `out[7]`. For planar patterns, bit 7 of
each plane supplies the leftmost source pixel. The first plane holds
the low bit of the pixel index.

| Socket | Pattern in the selected bank | Optional arguments | Result per pixel |
| --- | --- | --- | --- |
| 4 · ColecoVision TMS9928A | Eight 1-bit rows followed by eight Graphics II color bytes | Set `a[2]=1` to fetch the color rows separately at byte offset `a[3]`. The low four bits of `a[4]` set the backdrop. | Set bits select the high color nibble and clear bits select the low nibble. Color 0 uses the backdrop. |
| 5 · Game Boy DMG | Eight pairs of low and high plane bytes | `a[2]=0` uses the identity palette. `a[2]=0x100 \| BGP` maps each two-bit index through the supplied BGP byte. | Two-bit shade |
| 6 · Game Gear | Eight rows of four plane bytes in Mode 4 order | Mode 4 options below | Five-bit palette index or 12-bit color |
| 7 · Game Boy Color | Eight pairs of low and high plane bytes | In `a[2]`, bits 0–2 select the palette, bit 3 adds 8192 bytes for VRAM bank 1, bit 5 mirrors X and bit 6 mirrors Y. | Five-bit background palette index |
| 14 · NES 2C02 | Eight low plane bytes then eight high plane bytes | `a[2]` is the attribute byte. `a[3]` selects its bit pair, from 0 to 3 in top-left, top-right, bottom-left, bottom-right order. | Background palette index from 0 through 15. Pattern value 0 selects the universal background entry. |
| 21 · Master System | Eight rows of four plane bytes in Mode 4 order | Mode 4 options below | Five-bit palette index or six-bit color |
| 24 · WonderSwan Color Sphinx | Eight rows of four plane bytes or packed pixel pairs | In `a[2]`, bits 9–12 select the palette, bit 14 mirrors X and bit 15 mirrors Y. Set `a[3]=1` for packed pixels, high nibble first. | Eight-bit palette index |

The Game Boy base must leave the complete pattern within one 8 KiB bank.
The NES socket takes staged pattern data in the board's VRAM aperture.
Cartridge CHR mapping and nametable reads are outside this command.

### Mode 4 options

In `a[2]`, bit 9 mirrors X, bit 10 mirrors Y and bit 11 selects
the second 16-color palette. The default result combines the four
pattern bits with the palette select bit. To request colors, set
`a[4]=1` and point `a[3]` to the base byte offset of a 32-entry
copy of color RAM in the socket's bank. The Master System reads one
byte per entry and retains the low six bits in BBGGRR order. The
Game Gear reads a little-endian word and retains the low twelve
bits in BBBBGGGGRRRR order. Color RAM staging is specific to this
board interface.

## Reproducible probes

With the optional arguments zero, a tile filled with `0xff` yields
eight values of 3 on slots 5, 7 and 14, or eight values of 15 on
the other four. For a more discriminating test, write `0x80 0x40
0x20 0x10` at the start of a 32-byte tile. Row zero on the Sphinx
returns 1, 2, 4, 8, 0, 0, 0, 0 in planar mode and 8, 0, 4, 0, 2, 0,
1, 0 in packed mode.

An invalid row, an unsupported option, a missing bank or an incomplete
pattern or palette range fails before any bank read. The output words
remain unchanged in the decoder. The [vectors](../tests/raster_planar.h)
exercise the seven operations, native color widths, orientation, bank
selection, palette addressing, memory traffic and rejection cases.

## Format references

- [TI pattern graphics notes](https://www.smspower.org/Development/TMS9918ArizonaTechnicalSymposiumDraft)
- [Pan Docs on tile data](https://gbdev.io/pandocs/Tile_Data.html) and [tile attributes](https://gbdev.io/pandocs/Tile_Maps.html)
- [NESdev pattern tables](https://www.nesdev.org/wiki/PPU_pattern_tables) and [attribute quadrants](https://www.nesdev.org/wiki/PPU_attribute_tables)
- SMS Power on [Mode 4 tiles](https://www.smspower.org/Development/Tiles), [tile maps](https://www.smspower.org/Development/Tilemap) and [color RAM](https://www.smspower.org/maxim/HowToProgram/Palette)
- [WSdev tile data](https://ws.nesdev.org/wiki/Display/Tile_Data) and [WonderSwan color modes](https://wonderful.asie.pl/doc/libws/group__system.html)
