# Quake visibility worker on the custom ST018 board

The builder cross-compiles the repository's [Quake-derived C worker](pvs_worker.c)
with a freestanding [entry point](st018_pvs.c). See [UPSTREAM.md](UPSTREAM.md)
for the WinQuake revision and GPL-2.0 provenance. The example uses original
compressed visibility rows and a synthetic 32-leaf tree. Only BootHush executes
the resulting ARM code.

## Build and test

Run from the repository root after a [guest-only build](../../docs/idea0002-operator-guide.md).
Use an ARM-capable Clang and ELF LLD. If necessary, set `BOOTHUSH_ARM_LLVM_BIN`
to the directory containing `clang` and `ld.lld`. Otherwise the builder checks
the LLVM-MinGW tool directory alongside its bundled Python, then PATH.
Use a fresh output name. The CLI rejects an existing file.

```powershell
$env:BOOTHUSH_EXE = (Resolve-Path out/idea0002-audit-v6/boothush.exe).Path
python -B ports/quake-idea0002/build_st018_pvs.py --output out/st018_pvs.bin
python -B -m unittest discover -v -s tests -p test_idea0002_st018.py
python -B -m unittest discover -v -s tests -p test_idea0002_integer_cores.py
```

The CLI prints the raw image SHA-256. LLVM-MinGW Clang and LLD 23.1.1 produced
4,116 bytes with SHA-256 `c17427797ee691e303ba92210664430a296589aecc61c5e57d72f5a95abb5aff`.
Other versions may generate different instructions. The worker test builds the
image twice, boots the v5 Genesis 68000 and ST018 guests for 15,000 scheduler
ticks per run, checks replay, and varies one input bit without changing the image.
It also checks malformed inputs, the leaf-zero all-visible path, both Sluice
subtrees and a cycle at the root. Without compiler tools, the focused worker
test skips unless the explicit override is set. An invalid override fails.

## Guest contract

Load the raw image into `snes.st018_ram_16k` at offset 0 with
`cpu_id=snes.addon_st018`, `entry_pc=0`, `init_sp=0x3ff0` and zero-initialized
remaining RAM. All words are little-endian 32-bit values. Send byte 2 to
`m68k_addon_st018_mbox` from the Genesis 68000. The ARM guest polls its own
mailbox at `0x10000`, completes one job, publishes the response, then idles.

| ST018 offset | Meaning |
|---|---|
| `0x0800` | Four ASCII bytes `ST18` on completion, followed by signed status, marked-leaf count, frame and signed previous viewleaf |
| `0x0814` | Four `AA` guard bytes, four decompressed row bytes, four `55` guard bytes |
| `0x1000` | Signed viewleaf, compressed length, signed root parent, output capacity. Defaults are 1, 4, -1 and 4 |
| `0x1010` | Up to four compressed bytes, initially `05 00 02 80` |
| `0x1800` | 36 nodes of three words each, storing frame, signed parent and reserved surface mask |

The initial row marks leaves 1, 3 and 32, their parent 34 and root 33. A success
reply has high nibble `9`. Bits 0 and 1 report visibility of leaves 1 and 3.
The 68000 therefore receives `0x93`. Applying
`--overlay snes.st018_ram_16k:0x1010:01` removes leaf 3 and yields `0x91`.
The two-CPU fixture saves that byte in `genesis.work_ram_64k` at offset
`0x488`. Errors return `0xe0 | abs(status)` using [the worker error codes](pvs_worker.h).
A failed decompression preserves the `CC` destination bytes. A bad parent
chain can leave a completed row, while frame, marks and previous leaf stay
unchanged.

## Sluice v6

Pass the generated v6 JSON object as `contract_v6` to `build_all_v5` to reuse
the v5 image layout with the compiled ARM worker. The default v5 build still
emits its original assembly stub. In v6 the Atari pressure-plate event prompts
the 68000 to request a visibility calculation and poll up to 4,096 times.
Only a successful result with leaf 3 visible (`0x92` or `0x93`) opens the
gate. The coordinator stores the response as a big-endian longword at work
RAM offset `0x488`, the gate flag at `0x18` and the SH-4 gate request at
`dreamcast.main_ram_16m` offset `0x2003`.

The integration test uses 33 masters, 19,000,000 scheduler ticks, a synthetic
WAD of solid color swatches, and the same input script twice. The one-bit
overlay changes the 68000 response from `0x93` to `0x91`, keeps the SH-4
at frame 1 instead of frame 2, changes gate lift from 52 to 0 and changes
the captured SH-4 layer hash. This ties one fixture visibility bit to one
scene transition. The renderer still draws a fixed scene.

## Limits

The build targets `arm-none-eabi -march=armv4 -marm` for ARM-state integer
instructions. The custom board models an instruction subset shared with older
ARM cores. Its writable code RAM, mailbox and SWI standby convention are
specific to BootHush. LDM/STM use a modeled two cycles plus one per word,
before bus waits. The core rejects unaligned bases, empty lists, PC bases,
banked transfers and writeback with the base in the list. See the
[ARM7TDMI data sheet, section 4.11](https://blogs.igalia.com/aboya/files/2025/08/ARM7TDMI-Manual-1995.pdf).
This test establishes a bounded visibility calculation and mailbox exchange.
Retail ST018 firmware, cartridge timing, whole-engine execution and physical
hardware behavior remain unverified.
