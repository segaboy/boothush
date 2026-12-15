# Sega 32X direct-color display

The v14 board uses the two physical 128 KiB 32X framebuffers. An ARM guest
writes both banks over a little-endian bridge. At each guest publication,
the VDP selects one bank and resolves the first 28 line pointers. The
custom board takes the leftmost 128 pixels from each selected row, doubles
them horizontally and vertically and places them over the 640×480 PVR2
and PS1 composite. A host repaint never latches a swap or scans RAM.

Sega's [32X Hardware Manual (1994)](https://consolemods.org/wiki/images/e/e9/32X_Hardware_Manual_1994_Sega_text.pdf)
describes bitmap mode and frame selection on printed pages 34–35, the
VDP register map in figure 3.4 on page 39, and the line table, priority
and direct color on pages 45–47. The bitmap register uses the base address
shown in figure 3.4. The page 34 register caption conflicts with that map.

## Programming the display

The ARM60 and ST018 can access both banks directly at 0x09000000 and
0x09020000. Halfword and word writes transfer 16-bit pixels in address
order. A 32-bit write places the low half at the lower address. Registers
at 0x09040000 accept aligned 16-bit transfers only.

| Offset | Register | Accepted values and readback |
| --- | --- | --- |
| 0x00 | Bitmap mode | Bits 1–0 select blank (0) or direct (2). Bit 7 selects 32X priority. Reads also set bit 15 for NTSC. |
| 0x0A | Framebuffer control | Write 0 or 1 to request the display bank. Reads return the current FS plus bit 13 for palette access. |
| 0x10 | Board color key | Bits 14–0 match a transparent BGR555 value, initially zero. |
| 0x12 | Board output X | Left edge in output pixels, 0–384. |
| 0x14 | Board output Y | Top edge in output pixels, 0–424. |

Both coordinates reset to zero. For a centered 256×56 overlay starting
68 pixels down, write 192 to X and 68 to Y. Position, key and scaling
are board functions. The donor controls supply the bitmap mode, display
bank and pixel priority.

Reserve the first 256 words in each bank for a line table. Entry *i* is a
16-bit **word index** into that bank. A conventional layout starts at
256 and advances by 320 words per row. Entries can repeat or point to rows
in arbitrary order. Each selected row must fit all 320 words beyond the
table, so accepted indices range from 256 through 65216. Unused rows
need no data. The board rejects an invalid selected line before changing
the destination pixels, committing the swap or accounting for a full scan.

Each source word stores red in bits 4–0, green in 9–5 and blue in 14–10.
Bit 15 reverses the priority selected by bitmap bit 7. The lower layer is
opaque. With mode 2, a non-keyed pixel wins if bit 15 is **set**. With
mode 0x82, a non-keyed pixel wins if bit 15 is **clear**. For example,
0x83E0 displays bright green in mode 2 with key zero. Channel expansion
replicates the upper three bits into the low bits of the eight-bit value.

The last requested FS wins at the next publication, including in blank
mode. Frame selection starts at zero. A blank publication leaves the
lower display alone and generates no line or pixel reads. This functional
subset omits raster timing, midline changes, horizontal shift, automatic
fill, palette and run-length modes, overwrite aliases and PAL timing.
Unsupported registers, values and bus widths fault.

## Evidence

The run manifest reports `devices.sega32x.vdp_315_5781`. The detailed
activity report includes the same fields under `gpus`.

| Field | Unit |
| --- | --- |
| `mode`, `fs` | Programmed bitmap controls and currently latched bank. |
| `register_writes`, `swaps` | Accepted register writes and committed bank transitions. |
| `frames` | Successful nonblank publications, including repeated scans of the same bank. |
| `line_reads`, `pixels_read` | Per active publication, 28 table words and 3,584 actual source pixel reads. |
| `bank0_reads`, `bank1_reads` | Table and pixel words fetched from each bank. Each complete scan adds 3,612 reads or 7,224 bytes to the selected bank. |
| `visible_pixels`, `output_pixels` | Source pixels passing priority and key, then RGB output pixels written at 2× scale in each dimension. |

The PVR2 and PS1 counters describe their own stage before this overlay.
The native `board_32x_vdp` CTest exercises both priority settings, key
changes, scan bounds, blanking, swap ordering and access accounting.
`tests/test_32x_vdp.py` boots a pair of synthetic ARM programs through
the v14 lock. It compares a complete latched PPM, checks the two physical
bank reads and rejects unsupported modes, wide MMIO and invalid lines.
