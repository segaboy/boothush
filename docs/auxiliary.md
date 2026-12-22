# V19 auxiliary buses

[All chips v19](../boards/all-chips-v19.bhm) pins
`cede2a10eb89029444576d3810c07b36f9e513cb8bd707bdae4d1ea8fed1a7cc`.
The [generator](../scripts/generate_idea0002_v19.py) verifies the frozen inputs in `boards/raster-v18`.
It preserves the 254 entries, adds 32 ARM60 windows and routes, and emits an
independent catalog, selection, lock, contract and ledger. All raster v18 images
continue to select the original lock. Rebuild images to opt into v19.

| ARM60 base | Target | Width in bytes |
| --- | --- | --- |
| `0x18000000`, `0x18010000`, `0x18020000` | MBC3, MBC7 and MMC3 cartridge sockets | 1 |
| `0x18030000`, `0x18032000`, `0x18032010` | OBC1, DSP2 and S-RTC | 1 |
| `0x18032100` | Existing S-DD1 diagnostic transform | 4 |
| `0x18040000` | Genesis VDP data and control ports | 2 or 4 |
| `0x18040100`, `0x18040200`, `0x18040300` | TIA, RIOT and SARA | 1 |
| `0x19000000 + 4096*i` | First 256 bytes of bank `HISTORIES[i]`, i from 0 through 20 | 1 |

The mapper models accept `data_only` segments for the two Game Boy ROMs,
the MMC3 PRG and CHR ROMs, and the four-byte virtual tilt fixture. Mapper
state and writable memory belong to the running board. A 32-bit controls
read copies button bits 0 through 3 to active-low RIOT SWCHA bits 4 through
7, preserving the lower nibble.

## Display

Genesis VRAM offsets `0xffe0..0xffe3` hold a big-endian signature
`0x494e5301`. Two consecutive 12-byte records select a Plane A rectangle
and a WSYNC-latched TIA rectangle. Each holds six big-endian 16-bit words
for source x and y, destination x and y, width and height. The compositor
copies each rectangle at native scale after the 32X overlay and before
publication. Enable display via VDP register 1 bit 6. Empty or out-of-range
rectangles leave the previous layers visible. No full console timing or
S-DD1 stream decompression is implied.

## Scheduling

The v19 loader allows extra Moira 68000 processors to request
`poll_wait_cycles` from 1 through 4096 on their first plain byte mailbox.
Only a repeated sample incurs the additional charge. The master clock
includes the bus delay once. A new byte has only its normal bus cost.
Without polling options the previous path stays active.

The scheduler caches scaled rational times only when the frequency bounds
allow exact ordering, with the original comparison as fallback. CPU block
transfers visit selected registers in ascending order. PS1 spans and PowerVR
sampling and DMA have standalone regression vectors. Run the tests
`board_arm_perf19`, `board_perf_graphics`, `machine_raster` and `machine_aux`.
Regenerate in check mode with
`python -B scripts/generate_idea0002_v19.py --boothush PATH_TO_CLI --check`.
