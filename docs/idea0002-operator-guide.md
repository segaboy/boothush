# IDEA-0002 Operator Guide

For live CPU and memory activity and headless capture, see
[board activity](board-activity.md). Add `--extended-audio` with evidence
to retain up to 60 seconds of stems and 1,800 video samples. The independent
[Tideworks](https://github.com/segaboy/Tideworks) guest is a three-stage
example using the unchanged v10 contract and a guest-specific labels file.

For the historical two-stage campaign and earlier builds, see [Tideworks](idea0002-tideworks.md).
The v10, v9 and v8 launchers opt into a window and audio. The same images support
headless replay, inspection, frame capture and stream verification.
The v10 [PS1 GPU reference](idea0002-ps1-gpu.md) covers the shared
command ports, display latch and per-processor evidence counters.

## ARM data layouts

The custom board's shared ARM interpreter accepts aligned LDRH, STRH,
LDRSH and LDRSB through each master's mapped bus. Use ARM state, immediate
or unshifted register offsets, with pre- or post-indexing. Odd halfword
addresses fault. The long multiply family supports signed and unsigned
products, optional accumulation and N/Z updates. The shared instruction
set is a software target for compiled board guests. It exceeds the ARMv3
instruction set of physical ARM60 hardware. Timing follows the board's
existing two-cycle estimate plus bus waits. No map or ABI change is needed.
Run `ctest --test-dir out/guest -R board_arm_transfers --output-on-failure`
to check these instructions, predication and fault handling.

## Vertical look on v10

Add `--look-controls` to a v10 custom machine command to extend the existing
play port. Both window input and scheduled replays accept the additional
buttons. The guest implements the camera motion. The older two-stage fixture
records the input word but does not move its camera vertically.

| Action | Focused window | Replay mask |
| --- | --- | ---: |
| Look up | I | 1024 |
| Look down | K | 2048 |
| Center the view vertically | J | 4096 |
| Fire | Left mouse button, F or left Ctrl | 128 |

Hold the right button over the game and move to aim. Each five client
pixels produce one step. Stopping the mouse stops the turn. The cursor
stays free, so release and reposition it at the edge of the window.
The 32-bit play-port reader consumes signed horizontal (bits 16–23,
positive right) and vertical (24–31, positive up) deltas on each read.
Live 16-bit readers keep the button interface. Up and Down still move
forward and back. Losing focus clears motion, held buttons and pending taps.

With the same flag a replay accepts buttons 0–8191 plus those two optional
motion bytes. Bits 13–15 must be zero. Each event replaces the complete
word until the next event, so explicitly clear motion on the following
poll for a single turn. Default v10 still accepts 0–1023. The manifest includes
`input_accounting.look_controls` set to true. The board lock is unchanged.
Earlier guest ABIs reject the option. The `board_look_controls` test sends
messages to its own hidden window, and `tideworks_window` checks the replay
limits and the word received by the guest.

## Guest-only regression

Use a fresh output directory. With LLVM-MinGW Clang, Ninja, Python and CMake on PATH,
run the following from the checkout.

```powershell
cmake -S . -B out/idea0002-audit-v6 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DBOOTHUSH_GUEST_ONLY=ON
cmake --build out/idea0002-audit-v6 -j 5
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -j 4
```

The default build retains the three historical host references. The guest-only
suite excludes these and adds a preflight to reject a stale host WAD helper.
See [Linux build](linux-build.md) for the GNU Make equivalent.

The `board_scheduler` test compares each dispatch against a full scan of
active clocks. BootHush orders processors by exact cycle count divided by
frequency, breaking ties in the original master order. After each instruction
and its bus waits, the scheduler updates only the comparisons on that
processor's path through a tournament tree. For 16 continuously active
masters that takes four comparisons instead of 15. The SH-4 is considered
separately because a different master can hold it in reset or change its
start time. No guest instructions or device ticks are skipped. The
[shortcuts](#checking-scheduling-and-video-optimizations) that save host
time give the same result.

## Custom machine evidence

With `--machine custom --evidence DIR`, add `--long-audio` once to extend
all 44,100 Hz stem buffers to 1,323,000 sample periods each (30 seconds).
The default stays at 15 seconds for devices other than the NES APU,
which already holds 30 seconds. Extended manifests add
`audio.stem_limit_samples`. This flag increases memory and disk use.
At capacity, 36 WAV stems and the mix take about 98 MB before video.
Use `--until-us` to bound the run independently. Check
`audio.truncated`, each stem's `expected_samples`, `source_samples`,
`dropped_samples` and `padded_samples`. Use a deadline slightly below
30 seconds to leave room for instruction-boundary overshoot.
The flag requires evidence and is incompatible with both `--play-window`
and `--check-stream`, which drain the audio buffers during execution.

See [Undertow](idea0002-music.md) for the v7 board generation check,
standalone music preview, `mix_q8` gains, individual mutes and paired
Sluice runs. Select `--version 7` explicitly when building that guest.

On the custom profile, `--until-us N` sets a guest-time deadline of 1 to
3,600,000,000 microseconds. Also supply a sufficient `--ticks` instruction
budget and `--timeout-ms` host limit. The run stops before dispatching the
first instruction at or after the deadline across all active masters.
Events and timed frames at the deadline remain pending. Check for
`guest_time_limit`, `stop_boundary_ns` and `ticks_completed`. Hitting the
instruction budget first returns `tick_limit` and exit 1 in this mode.
Without a deadline, reaching the tick budget remains a successful stop.

Use `--coalesce-polls` on long custom runs when you need every change
but can discard intermediate poll times. The default trace remains
unchanged. In `trace.mode = coalesce_polls_v1`, RIOT SWCHA and SPC host
reads each track one preceding observation. A repeat must match the
master, device, PC, address, width, value, wait count and note. Other
events may occur between the two reads. All writes, input deliveries
and changes remain separate. The trace still holds at most 65,536 rows.

`id` orders retained rows and `first_event` numbers every original
event from 1. A merged row has a count of additional reads in
`repetitions`, plus `last_event` and `last_time_ns`. Those endpoints
can span events in other rows. Do not infer individual times, bus
ordering between endpoints or the absence of intervening writes.
`trace.observed` equals retained rows plus `coalesced` plus `dropped`.
Any nonzero drop count means evidence was lost beyond these summaries.
This option affects trace retention only. Input delivery, guest reads,
device counters and their effects still execute.

Recreate the v6 inventory in a temporary directory and compare it with
the checked-in lock and generated files using the following commands.

```powershell
$bh = (Resolve-Path out/idea0002-audit-v6/boothush.exe).Path
python -B scripts/generate_idea0002_v6.py --boothush $bh --check
python -B ports/quake-idea0002/build_v6_diagnostics.py --out-dir out/v6-check/guest --boothush $bh --evidence out/v6-check/evidence
python -B scripts/render_idea0002_pcb_blueprint.py --out out/v6-check/board.png
```

The v6 68000 boot image may specify `extra_audio_ids` to drive the sound
ports in `guest_abi.m68k_sound_ports`. Each 512-byte aperture accepts byte
writes except for the word-wide PS1 SPU and 32X PWM. The native CPU owns
its clock when loaded. Otherwise the board advances that device with the
68000, preserving the modeled device rate. Load sample-only SNES ARAM
segments with `data_only: true` and no entry point. The two timer words at
`m68k_timer_us` expose low then high microseconds. Read high, low, high
and retry on rollover. This bridge is board logic, not a retail console bus.

The manifest lists all loaded segments in order in `guest_image_segments`.
The legacy per-bank hash refers to the last image. A segment's optional `sha256`
pins the source bytes. Keep the loaded segments, replay hash and ordered
`applied_overlays` together when comparing runs. An overlay modifies the
emulated bank before reset. Source files stay unchanged.

The CLI rejects unknown mute targets, invalid pin values and out-of-bank probes.
Use up to 128 overlays and 128 inspections per run, 1 through 4,096 bytes per
inspection. Resident bank storage is limited to 512 MiB. Use a new evidence
directory per run. An output error invalidates the run, including partial files.

Timed video samples start at frame 1. The target for sample n is
`ceil(n * 1000000000 / fps)` ns. Each record gives requested and observed
guest nanoseconds and the PPM name and hash. This samples the compositor at
a scheduler boundary. It does not imply synchronized donor VBLs. Check
`video.dropped_frames` after the 1,200-frame retention limit and inspect the
audio stem source, expected, dropped and padded sample counts. A zero final
clip count alone says nothing about the accuracy of the synthesis.

An address window for a cartridge math unit or console DSP may explicitly set
`register_layout` to `master-endian-v1` for register access in master byte
order. Legacy windows retain their existing lane conventions. Memory banks
remain byte-addressable storage. Wait states are expressed in master cycles.
CPU instructions and device interfaces model subsets of the physical parts.

## Fast state checks and reference captures

For an input-driven regression, choose the guest deadline and the exact
bytes that demonstrate success. Record a normal run first. Substitute the
paths to the current guest's labels, replay, machine and images below.
`$probe` is the project's `BANK:OFFSET:LENGTH` observation.

```powershell
$common = @('--machine','custom','--board',$board,'--images',$images,
            '--input',$replay,'--until-us','5000000','--ticks','100000000',
            '--timeout-ms','30000','--inspect-bank',$probe)
& $bh @common
& $bh @common --warp-idle --idle-labels $labels --skip-media
```

Check `guest_time_limit` and the same `inspections` in both reports.
Use `warp.jumps` and `warp.cycles` to distinguish requesting acceleration
from actually skipping polls. Keep the [idle ranges](idle-profile.md)
in sync with each guest build. Put independent bounded cases into a
[verification suite](cli-reference.md#parallel-verification) to check
expected manifest fields together.

Run comparisons separately with media enabled. For an existing 60 Hz
reference directory in `$ref`, the next command compares the first
120 timed samples, checks the shared audio envelope and writes a raw
256 × 224 stream that can be analyzed again without rerunning the guest.
Use a fresh private directory in `$out`.

```powershell
& $bh --inspect-snes $ref
& $bh @common --compare-snes $ref --snes-range intro:0:0:120 --snes-audio --video-rgb "$out/port.rgb" --video-rgb-256 --snes-report "$out/intro.json"
& $bh --compare-snes $ref --port-frames "$out/port.rgb" --snes-range intro:0:0:120
```

The standalone invocation above rechecks video only. Check segment
coverage and alignment before interpreting any error metric. See the
[dump format and measurements](cli-reference.md#snes-dump-inspection-and-comparison)
for offsets, transforms, audio inputs and reporting limits.

## Optional battery-backed RAM

For a guest that reserves a writable RAM range for persistent data, add
both `--battery BANK:OFFSET:LENGTH` and `--battery-file PATH`. The offset
is a physical byte offset inside one existing bank. For example, this
launch reserves 1 KiB of 3DO DRAM at offsets `0x1a0000` through `0x1a03ff`.
Use an existing private directory and a separate file per guest and
profile. Only one process should use a given file at a time.

```powershell
& $bh --machine custom --board $lock --images $images --ticks 10000000 `
    --timeout-ms 30000 --until-us 100000 `
    --battery 3do.dram_2m:0x1a0000:1024 --battery-file "$private\profile.sav"
```

The runner checks the bank, range and all loaded image segments before
restoring RAM. Length may be 1 through 1,048,576 bytes. ROM, overlapping
images and out-of-range slices are rejected. A missing file leaves the
initial RAM contents in place. Explicit overlays run after restore.
Without the pair the runner uses ordinary volatile RAM.

The runner saves only on a normal play-window close or the requested
`--until-us` boundary. A tick cap, timeout, guest fault or forced exit
does not save. The runner checks the previous contents again, writes an
exclusive sibling `.tmp` file, flushes it and renames it into place. A
stale temporary file blocks a changed save. The destination must be an
ordinary file with one link. Symbolic links and Windows reparse points
in the path are rejected. Invalid saves produce a load error and stay
untouched.

Each save starts with five LF-terminated ASCII lines containing
`BHBAT01`, bank ID, decimal offset, decimal length and lowercase SHA-256
of the payload. Exactly that many raw RAM bytes follow. The guest owns
their meaning. For reproducible runs, preserve the starting file or use
a new private path.

## CLI Reference

```powershell
# Resolve a selection into a canonical SHA-256 locked board definition
& $bh --board-resolve boards\idea0002-full-v1.selection.json --output out\new.lock.json

# Validate a locked board and inspect resolved-vs-supported backend counts
& $bh --board-validate boards\idea0002-full-v1.lock.json --report out\validation.json

# Run a guest image manifest on a locked board with scheduled input and full evidence capture
& $bh --machine custom --board boards\idea0002-full-v1.lock.json `
  --images out\guest\images.json --input out\replay.json `
  --ticks 120000 --timeout-ms 20000 --evidence out\run_a `
  --inspect-bank genesis.work_ram_64k:0:84

# Causal falsification controls
# 1) Single-source audio mute (identical CPU/bus trace, muted source stem peak = 0):
& $bh --machine custom ... --mute-audio snes.dsp_sdsp --evidence out\run_mute_sdsp
# 2) Controlled memory byte overlay (e.g. flip 1 bit in Area A PVS in Dreamcast SDRAM Bank 1):
& $bh --machine custom ... --overlay dreamcast.main_ram_16m:0x10000:01 --evidence out\run_1bit
# 3) Strict full-board gate (exits 1 with missing_backend while unimplemented devices remain):
& $bh --machine custom ... --strict-full
```

## 32X video windows on v14

Both the ARM60 and ST018 can read and write these three windows. Neither
processor can execute code in them. A 32-bit store to a framebuffer
writes two consecutive little-endian words, low halfword first.

| Guest ABI field | Address range | Access width | Destination |
| --- | --- | --- | --- |
| `sega32x_fb0_base` | `0x09000000`–`0x0901ffff` | 16 or 32 bits | `sega32x.fb_dram_0_128k` |
| `sega32x_fb1_base` | `0x09020000`–`0x0903ffff` | 16 or 32 bits | `sega32x.fb_dram_1_128k` |
| `sega32x_vdp_base` | `0x09040000`–`0x0904001f` | 16 bits | `sega32x.vdp_315_5781` |

Each framebuffer has `sega32x_fb_size` bytes (128 KiB). Frame publication
latches the selected bank. Its line table feeds a 128×28 direct-color
window into the 640×480 PVR2 output at double scale. See the
[32X VDP register guide](idea0002-32x-vdp.md) for the implemented offsets,
priority, keying and bounds. Check the immutable artifacts with
`python -B scripts/generate_idea0002_v14.py --boothush EXE --check`.

## Saturn sprites and low work RAM on v15

Board `idea0002-full-v15` keeps all 254 v14 instance IDs. The new
`saturn_vdp1` backend drives the existing Saturn GPU. Both ARM masters
share these read/write, non-executable apertures. The bridge presents
little-endian words to the ARM60 and ST018.

| Guest ABI field | Address range | Access width | Destination |
| --- | --- | --- | --- |
| `saturn_vdp1_vram_base` | `0x0a000000`-`0x0a07ffff` | 16 or 32 bits | `saturn.vdp1_vram_512k` |
| `saturn_vdp1_base` | `0x0a080000`-`0x0a08003f` | 16 bits | `saturn.vdp1` |
| `saturn_low_base` | `0x0b000000`-`0x0b0fffff` | 8, 16 or 32 bits | `saturn.work_ram_low_1m` |

VDP1 fetches commands and direct-color textures from its 512 KiB bank.
The separate 1 MiB low work RAM can hold shared guest data. Writing
`1` to PTMR at offset `0x04` requests a draw. Frame publication
swaps a completed 512x256 internal page into the 640x480 PVR2 output
at native scale. A zero pixel leaves the underlying layer visible.
The board adds X and Y position registers at offsets `0x20` and `0x22`
(default 64, 224) and a blend control at `0x24` (default off).
The two internal pages use no space in either guest-visible bank.
See the [VDP1 programming guide](idea0002-saturn-vdp1.md) for supported
commands, color formats, blending and limits.

The v15 lock SHA-256 is
`9c832de6bd705f9b07819cbb9d1bcb6582bc0522360e10eb9dbf7039d6f3de3b`.
Check all generated artifacts with
`python -B scripts/generate_idea0002_v15.py --boothush EXE --check`.
Registration alone does not prove useful output. For an active sprite
layer, inspect `saturn.vdp1` command and texture reads, completed swaps
and visible pixels in the run manifest.

## PowerVR2 rendering on v16

The `idea0002-full-v16` lock keeps all 254 v15 IDs and assigns
`pvr2_ta` to `dreamcast.pvr2_clx2`. Both ARM processors can still
reach the same 8 MiB of little-endian VRAM at `0x04000000` with
8-, 16- or 32-bit transfers. The 32-bit window below aliases that storage.
Guest code cannot execute in these video windows.

| Guest ABI field | Address range | 32-bit access | Destination |
| --- | --- | --- | --- |
| `pvr2_base` | `0x08000000`-`0x08001fff` | Register dependent | Existing PVR2 display, TA and board DMA registers |
| `pvr2_vram_base` | `0x0d000000`-`0x0d7fffff` | Read and write | `dreamcast.vram_8m` |
| `pvr2_fifo_base` | `0x10000000`-`0x1000001f` | Write only | TA input FIFO |

A render pass uses the following offsets from `pvr2_base`.

1. Set `0x48` to `1` for RGB565 and `0x4c` to `160` for the 1,280-byte
   stride. Set `0x60` to an 8-byte-aligned VRAM offset with space for
   640x480 pixels (614,400 bytes). Keep it clear of live textures, lists
   and the background framebuffer.
2. Write `0x80000000` to `0x144` to open a new list. Submit 32-byte
   records in order, either as eight word writes to the FIFO or through
   the board's list DMA adapter. For DMA, write the 32-byte-aligned VRAM
   byte offset to `0x1000`, then a positive byte count divisible by 32
   to `0x1004`. Both paths feed the same parser.
3. Terminate a complete list with a zero record. Write `1` to `0x14`
   to render. At frame publication, nonzero RGB565 pixels replace the
   PS1 scene before the Saturn and 32X layers are applied. Zero keeps
   the underlying pixel. DMA and keyed composition are board extensions.

The board adapter exposes a read-only status word at `0x1008`. Bit 0
means a list is open, bit 1 marks a completed list ready to render, and
bit 2 stays set after the first successful render. Offset `0x100c` reads
the low 32 bits of the render count. These offsets belong to the custom
board, alongside the DMA controls.

See the [tile renderer guide](idea0002-pvr-tiles.md) for the raster
subset. Inspect `ta_fifo_words` and `ta_dma_words` separately, then
check `ta_triangles`, `ta_writes` and `ta_visible_pixels`. A DMA-only
list can render while the FIFO write counter stays at zero. For multiple
images in one bank, verify `guest_image_segments` by target and offset.

The v16 lock SHA-256 is
`e4c331b90c729fe0df6d220ce5d0ec81ac5168347cf38ec1e691a9796d531601`.
Verify the artifacts with
`python -B scripts/generate_idea0002_v16.py --boothush EXE --check`.
To check guest submission, set `BOOTHUSH_EXE` to the absolute path of
a guest-enabled build and run
`python -B -m unittest discover -s tests -p test_pvr_submission.py`.
The test splits a FIFO list between the ARM60 and ST018 and compares
each output pixel against the expected colors. It repeats the scene
with DMA and checks malformed transfers separately.

## Saturn bitmap background on v17

Board idea0002-full-v17 connects the physical 512 KiB VDP2 VRAM and VDP2
device to both ARM processors. The 254 instance IDs are unchanged. Version
17 registers 229 models including 40 processor interfaces and eight display
functions. A registered socket alone cannot demonstrate use in a guest.

| ARM byte address | Transfer size | Use |
| --- | --- | --- |
| 0x11000000 through 0x1107ffff | 16 or 32 bits | Shared bitmap in little-endian word order |
| 0x11080000 | 16 bits | Write 1 to enable, 0 to disable. Disabled after reset. |
| 0x11080002 | 16 bits | Horizontal source offset, masked to 10 bits |
| 0x11080004 | 16 bits | Vertical source offset, masked to 8 bits |
| 0x11080006 | Reserved | Reads or writes fault |

The board adapter accepts register readback. Guests can also initialize
the bitmap through a data_only segment targeting saturn.vdp2_vram_512k.
The full surface holds 1024 by 256 BGR555 words with red in the low five
bits. Bit 15 makes a pixel opaque, including black (0x8000). At each
publication, the adapter adds the two scroll offsets to the destination
coordinates, wraps both source axes and shows the top 640 by 256 window
above the PVR2 RGB565 image and behind nonzero PS1 pixels. The lower 224
rows keep their existing composition. TA rendering, VDP1 sprites and 32X
overlay retain their relative priorities.

The device report and detailed activity output include enabled, x, y,
register_writes, frames, pixels_read and visible_pixels. The final count
measures opacity after PS1 masking, before the later overlays. An enabled
publication charges 163,840 16-bit reads to VDP2 VRAM, with byte telemetry
split at row wrap. Disabled frames consume no bitmap traffic. The fixed
priority, registers and synchronous publication are custom board features.
Tile maps, rotation, palettes, per-line effects and cycle-level scanout
remain outside this subset.

From the worktree root, with a guest-only build available, run the
reproducibility and original dual-ARM fixture tests as follows.

~~~powershell
$env:BOOTHUSH_EXE = (Resolve-Path out/arm/boothush.exe).Path
python -B scripts/generate_idea0002_v17.py --boothush $env:BOOTHUSH_EXE --check
python -B -m unittest discover -s tests -p test_idea0002_v17_contract.py -v
~~~

## Checking scheduling and video optimizations

The fast paths require no flag or new lock. The scheduler caches integer
time keys and retains rational comparison for ties, with bus order deciding
equal clocks. Page lookup and direct ARM video writes retain mapped bounds,
clock ordering and activity accounting. The PS1 rasterizer reduces repeated
palette and dither work. The PVR2 compositor skips transparent RGB565 runs
while charging the guest for the same display reads.

An ARM program can run ahead of bus order in a memory that the board maps for
its processor and nothing else, such as the 16 KB of the ST018. It goes on as
long as it needs only its registers and this memory. It ends at any other
access, wait or unsupported instruction, before the next input, picture,
sound or media event, and at the instruction budget. When a fault, a
published picture with statistics or an earlier media event comes first, the
board takes back the instructions that are not due yet. A processor that
drives a sound device never runs ahead. With `--warp-idle` none does.

Sound devices whose samples do not depend on how their clock cycles are
divided advance in batches, and before every access to their registers.

`--single-steps` dispatches every instruction by itself. The report, the
evidence and the activity file stay the same, so use it to rule out the
running ahead when a result looks wrong. `tests/test_single_steps.py`
compares both ways at deadlines, instruction budgets, faults and pictures,
with two processors that depend on each other's timing. The
`board_arm_local_run` test does the same for random programs without a board.

Run these checks from the worktree with a guest-only build in out/arm.

~~~powershell
ctest --test-dir out/arm --output-on-failure -R '^board_'
~~~

Use the same board, images, replay and guest time when comparing binaries.
Compare state, sampled pictures, audio digest, tick count and activity.
Measure elapsed time separately from the simulated clock. When validating
the v16 build, the previous v16 test guest retained identical state and
activity over 224 frames. The older Tideworks campaign produced 224 matching
artifacts and all six Vault checks passed with the optimized binary.

## Worker timing and reads on v11 and later

The board clocks come from the lock. Two guest image fields control the
time between operations. Both are optional. Neither changes a clock.

* `standby_cycles` sets the cost of an explicit board standby operation on
  an ARM, SH or MIPS worker, including the Dreamcast SH-4. Choose a power
  of two from 64 through 4096. The default is 64 cycles. A program that
  executes several sleeps in a row incurs this cost for each instruction.
* `poll_wait_cycles` adds 1 through 4096 cycles after a repeated read of
  the same byte from the first address of an eligible plain mailbox.
  Omission adds no delay. The first read and every changed value pay
  only the normal mapped wait. Eligible extra processors are the 6502,
  Z80, LR35902, V30MZ, 8048, TLCS900H and Super FX families with a
  dedicated readable byte latch. A counter or side-effecting device
  cannot be substituted for that latch. Inspect the per-master
  `repeated_polls` and `poll_delay_cycles` in the run report.

A sampled read delays the next instruction, so new data arriving during
the delay may be observed later. With a one-slot protocol the producer
must wait for acknowledgement before replacing the byte. For example,
25 cycles on a 1 MHz master add 25 microseconds per repeated read.
Autonomous producers can be at different phases when sampled under two
different settings. Use identical image manifests for repeatability tests.

For eligible memory the decoder caches validated, unambiguous zero-wait
ranges. Reads preserve guest byte order, mirrors and activity marks.
Writes preserve bank counters and read-only checks. The 6507 READY
status and Genesis Z80 command shortcuts still charge the configured
bus wait and use the live device state. Data transfer and acknowledgement
continue through the regular bus. A cached read never retires an
instruction on behalf of the processor. On v11 and later, Super FX
ALT1 LDB and STB perform a single byte transfer. Previous profiles retain
their original word behavior.

To qualify decoder changes, run `boothush_board_activity_test` and compare
the same lock, images, scheduled inputs, guest time and stream-check
options in both binaries. Check every master, device, trace, audio hash,
inspected bank and final guest state. Separately test any change to wait
settings and record those settings with the result.

## Exit Codes

- `0`: Clean bounded completion (`resolved`, `valid`, or `tick_limit`).
- `1`: Guest/runtime failure (`bus_fault`, `cpu_fault`, `timeout`, `missing_backend`).
- `2`: Invalid configuration, hash mismatch (`lock_hash_mismatch` / `board_lock_sha256 mismatch`), bad reset vector, truncated image, or refusal to overwrite an existing output/evidence path.

## Reproducible End-to-End Driver & Verifier

```powershell
$bh = 'C:\Repos\boothush\out\idea0002-final\boothush.exe'
$ev = 'C:\Repos\boothush\out\idea0002-verify-' + [guid]::NewGuid().ToString('N').Substring(0,8)
python scripts\verify_idea0002.py --exe $bh --output $ev
```

The driver builds the guest images fresh from source, executes cold-boot repeat runs, Area A control, 1-bit PVS overlay, and single-source audio mutes, reconciles the participation ledger against the immutable 166-instance lock denominator, and writes `verified_ledger.json` and `verification_report.json` under `$ev`.
