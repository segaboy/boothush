# V18 background, color and DMA commands

Each call runs one bounded operation. Arguments are 32-bit bridge values.
Addresses are byte offsets in the indicated bank. Clear unused arguments.
These commands model selected chip operations on a custom bus. They do not
implement the donor consoles' register layouts, scanline scheduling, interrupts,
sprite priority or full display engines.

| Slot | Device | Arguments in order | Eight outputs |
| --- | --- | --- | --- |
| 18 | PC Engine HuC6270 VDC | Pattern or attribute offset, row and lookup flags | Background indices |
| 17 | PC Engine HuC6260 VCE | Packed indices, palette base, group 0–15 | 9-bit GRB colors |
| 22 | SNES 5C77 PPU1 | Pattern offset, row and flip flags, depth | Pattern indices |
| 23 | SNES 5C78 PPU2 | Packed indices, palette base, group 0–7, fixed color, math flags | 15-bit BGR colors |
| 19 | Saturn SCU | Source offset, destination offset, write increment code | Longwords sent to VDP1 |

## Tiles and palette lookup

Both decoders select row 0–7 in the low three flag bits. A pair of
bitplanes occupies 16 bytes, two bytes per row. The first byte supplies
the less significant plane. Bit 7 is leftmost. The caller can pack eight
4-bit outputs for the second device by placing pixel `x` at shift `4*x`
in argument zero. The guest controls that transfer explicitly.

* **VDC** uses `pce.vram_64k`. With flag bit 3 clear, the source is a
  32-byte aligned four-plane pattern. With bit 3 set, the source is a
  word-aligned little-endian background attribute table entry. The low
  12 bits select the pattern by number and the top four select a palette.
  Nonzero pixel indices include this palette in their high nibble. Send
  that group separately to the VCE. An out-of-bank pattern faults after
  the two attribute bytes have been fetched.
* **PPU1** uses `snes.vram_64k`. Bit 3 flips horizontally and bit 4 flips
  vertically. Supported depths are 2, 4 and 8 bits per pixel, with zero
  choosing 4. Align the source to one tile of the requested depth.
  The bridge's downstream packed color lookup covers four-bit pixels.
  An eight-bit decoder result must be consumed separately by the guest.
* **VCE and PPU2** read little-endian palette words from the corresponding
  VRAM bank. The shared VRAM window substitutes for a separate color RAM
  socket on this board. The base must be even. Each group has 16 words.
  Index zero picks the common backdrop at the base regardless of group.
  VCE keeps `GGGRRRBBB`. PPU2 keeps `BBBBBGGGGGRRRRR`.
* **PPU2 fixed color** accepts a 15-bit operand. A zero math mode bypasses
  blending. Bit 0 enables math, bit 1 halves, and bit 2 selects subtraction
  instead of addition. Each channel operates independently. Subtraction
  floors at zero. Halving discards fractions before saturation at 31.
  The operation applies to the entire row including the backdrop. This
  subset omits color windows and subscreen selection.

For a test ramp place bytes `55 33` at pattern offset `0x100` and
`0f 00` at `0x110`. Row zero yields indices 0 through 7. The packed
value is `0x76543210`. Place words `i * 0x49` for indices 0 through 7
at `0x140` in PC Engine VRAM. VCE arguments
`[0x76543210, 0x140, 0]` produce black through white.

## SCU direct DMA

The SCU reads 32 bytes from `saturn.work_ram_high_1m` on a four-byte
boundary. It transfers eight big-endian longwords to
`saturn.vdp1_vram_512k` as 16 consecutive B-bus word transactions.
The byte stream is preserved. A bridge increment code of zero selects
contiguous writes. Codes 1–7 advance by two to 128 bytes, in powers of
two, after each word. Align the destination to two bytes. Both extents,
destination writability and bank separation are checked before the first
transfer. The operation is synchronous and fixed length. There is no SCU
DSP, indirect list, arbitration or cache model here.

## Evidence and references

[Original test vectors](../tests/raster_colors.h) check tile and palette
dependencies, clipping and halving, byte order, strided writes, memory
accounting and rejection of invalid spans. Their scope is functional.

* [PC Engine architecture](https://www.copetti.org/writings/consoles/pc-engine/) and [HuC6260 color fields](https://magicengine.com/mkit/doc_hard_vce.html)
* SNESdev [palette formats](https://snes.nesdev.org/wiki/Palettes) and [color math](https://snes.nesdev.org/wiki/Color_math)
* Sega [SCU User’s Manual, sections 2 and 3](https://antime.kapsi.fi/sega/files/ST-097-R5-072694.pdf)
