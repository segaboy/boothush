# V18 raster and DMA bridge

[All chips v18 raster](../boards/raster-v18/all-chips-v18.bhm) resolves to
`3ffda29e6cf10cde6b824031c2abb7d08448b92483a528f7a4ecb7dfd695e8b2`.
This revision keeps v17's 254 entries, adds 25 working operations and
passes `--strict-full`. The existing v17 image binding remains unchanged.
It shares its board ID with the [TurboGrafx-16 video board](machines.md#two-boards-named-v18),
which has a different hash and no raster bus.

## A command from ARM60 or ST018

Both CPUs see the same device registers. Serialize access to each socket.
For slot `i` add `0x12000000 + i * 0x100` to the offset below. Transfers
are aligned 32-bit little-endian accesses. Use the chip's byte order
inside the local bank. The RAM is shared with its other owners. Reserve
addresses outside their code, stacks, exchange areas and active graphics.

| Offset | Access | Effect |
| --- | --- | --- |
| `0x00..0x1c` | Read or write | Eight argument words in order. Set unused fields to zero. |
| `0x20` | Write | Write one to execute one span synchronously. The bus charges eight additional wait units. |
| `0x24` | Read | Completed command count, low 32 bits |
| `0x28` | Read or write | Local byte cursor, aligned to four bytes |
| `0x2c` | Read or write | Four bytes at cursor, least significant byte first. Advance by four. |
| `0x40..0x5c` | Read | Eight output words from the last successful command |

A bad command, invalid register direction, unsupported width, invalid
memory extent or result read before the first command faults the bus.
The local cursor never wraps at the end of memory. The second SCU bank
is the DMA destination only. Uploads target its first bank.

| Slots | Operations |
| --- | --- |
| 0, 9, 10, 11, 12, 20 | [3DO cel, Jaguar LFU, Lynx sprite, N64 fill and scanout, Mega-CD stamp](raster-blit.md) |
| 1, 2, 3, 8, 13, 15, 16 | [Atari playfields, line RAM, GRAM cards, Neo Geo and Odyssey sprites](raster-classic.md) |
| 4, 5, 6, 7, 14, 21, 24 | [TMS9928A, DMG, Game Gear, CGB, NES, Master System and WonderSwan tiles](raster-planar.md) |
| 17, 18, 19, 22, 23 | [PC Engine color and tile, SCU DMA, SNES tiles and color math](raster-colors.md) |

Each device uses an existing memory bank. The [generator](../scripts/generate_idea0002_v18_raster.py)
lists the exact banks in slot order. The register bus, transfer lengths
and synchronous timing are board conventions. Each donor model implements
a chosen subset of its native graphics or transfer behavior. None of these
commands boots its original console, models a complete display processor
or establishes hardware timing. A guest decides how to consume the
results. The board never paints them over an existing framebuffer on its own.

## Verification

The CLI report lists per-device `commands`, `result_reads`, `register_writes`,
`uploaded_bytes`, `downloaded_bytes` and `output_samples` or `dma_bytes`.
The activity report exposes the same counters under `raster`. A command
does not imply that the guest read the result or displayed it.

```powershell
$env:BOOTHUSH_EXE = (Resolve-Path out/windows/boothush.exe).Path
python -B scripts/generate_idea0002_v18_raster.py --boothush $env:BOOTHUSH_EXE --check
python -B tests/test_raster_board.py
ctest --test-dir out/windows -R raster --output-on-failure
```

The C++ vectors cover valid and rejected arguments, memory bounds and
device-specific outputs. The guest tests issue strict commands separately
from both ARM masters and check 200 result words per run, the VDP1 DMA
destination, selected subsets, inventory integrity and invalid wiring.
