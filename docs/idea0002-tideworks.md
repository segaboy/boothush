# Tideworks | The Sluice and Relay

> Historical v8-v10 qualification fixture from commit 25c16a4. New game
> development and packaging live at [Tideworks](https://github.com/segaboy/Tideworks).
> Rebuilds with current BootHush use Space to jump and E to interact on
> jump-enabled boards. The old guest artwork and launch text still refer to
> the original controls. This guide describes the original packaged binaries.
> See [board activity](board-activity.md) for offscreen monitoring.

Open **`out\Tideworks-Campaign\Play-Tideworks.cmd`** on Windows to start
The Sluice. **`Play-Relay.cmd`** in the same folder goes straight to level
two. Keep the package together. To launch from another folder, make a
shortcut pointing at the packaged script. Click the game to focus.
Both launchers use real-time input with no replay. The single-stage builds
remain in `out\Tideworks-GPU`, `out\Tideworks-3D` and `out\Tideworks`.

The two original levels run on the same v10 board. The soundtrack moves
from Grieg's *In the Hall of the Mountain King* to Beethoven's *Ode to Joy*.
See [the score notes](idea0002-music.md) for instrumentation and provenance.

| Action | Keyboard or mouse | Replay mask |
| --- | --- | --- |
| Forward, back | W, S or Up, Down | 1, 2 |
| Strafe left, right | A, D | 4, 8 |
| Turn left, right | Left, Right or hold a horizontal left-button drag | 16, 32 |
| Use gate or exit | Space | 64 |
| Fire a pulse | F or left Ctrl, hold for repeat | 128 |
| Restart | R, release before next restart | 256 |
| Jump from the ground (v9 and v10) | J, release before next jump | 512 |
| Close | Escape | Window only |

Walk through the gold key and stop by the gate. Press Space. Face the
Skimmer and hold F until the kill counter reads 1. The Skimmer can chase you
through the open gate. Repeated contact drains health. If hurt, look for
the red medkit south of the pump hall. The exit is in the southeast.
Walk east along the hall, turn right into the channel and climb the first
two steps. Press J while moving forward at the tall striped barrier.
Use Space at the green EXIT panel. On the north-up chart, cyan marks you,
white marks your heading and gold marks the key, gate or exit. R works during a round,
after defeat and after completion.

## Restore power in Relay

Release Space after clearing The Sluice and tap it again. R restarts
the current stage. Each stage starts at 100 life with a fresh key and gate.

1. Collect the key. Open the gate and keep the sentry in your sights.
   Hold F for four hits. The sentry stays put. It takes 20 life after three
   seconds of continuous sight. Duck behind a column to reset its charge.
2. Follow the gold squares on the chart. Walk onto both marked floor pads
   in either order. Each circuit stays lit until you restart the stage.
   The exit needs both circuits and a defeated sentry.
3. Watch the moving white tick. The blue grid is safe for 2.4 seconds.
   Amber warns for 0.8 seconds, then the red grid is live for 0.8 seconds.
   Wait or jump across. Landing on a live tile costs 20 life. Damage
   grants one second of protection. A red medkit can restore up to 40.
4. Climb the steps and jump the striped ledge. Use Space at the exit.
   Release it and tap again to start a new campaign. The ending distinguishes
   clearing both levels from playing Relay alone.

## Reproduce the campaign

Use fresh output names, the guest-only build and the tools described below.
The campaign requires the ensemble and the Genesis bridge. The packaged
game contains no external game engine or original commercial game data.

```powershell
$bh = (Resolve-Path out/idea0002-audit-v6/boothush.exe).Path
$pkg = 'out/Tideworks-Campaign'
python -B scripts/generate_idea0002_v10.py --boothush $bh --check
python -B ports/quake-idea0002/build_tideworks.py --campaign --out-dir $pkg --package $bh
$run = @('--machine','custom','--board',"$pkg/idea0002-full-v10.lock.json",
         '--images',"$pkg/tideworks.images.json",'--input',"$pkg/walkthrough.json",
         '--ticks','340000000','--until-us','29900000','--timeout-ms','230000',
         '--inspect-bank','3do.dram_2m:0x10000:156','--inspect-bank','3do.dram_2m:0x10100:4',
         '--inspect-bank','3do.dram_2m:0x10140:76','--inspect-bank','genesis.work_ram_64k:0x600:28',
         '--inspect-bank','sms.ram_8k:0x80:2','--inspect-bank','atari5200.ram_16k:0x80:2',
         '--inspect-bank','gameboy.wram_8k:0x80:2','--inspect-bank','genesis.work_ram_64k:0x500:20')
& "$pkg/boothush.exe" @run --evidence "$pkg-win" --video-fps 30 --long-audio
& "$pkg/boothush.exe" @run --evidence "$pkg-repeat" --video-fps 30 --long-audio
Get-FileHash "$pkg-win/run_manifest.json","$pkg-repeat/run_manifest.json"
python -B scripts/check_idea0002_mix.py --images "$pkg/tideworks.images.json" --evidence "$pkg-win"
python -B scripts/verify_tideworks_mix.py $pkg "$pkg-win" --jobs 3
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -R tideworks
```

Use `campaign.json` for the fast route through both exits. For Relay alone,
use `relay.json` and add `--overlay 3do.dram_2m:0x1013c:01000000`.
The loader reads the four-byte stage selector only at boot. The stage
change holds the previous publication for three extra control intervals
(200,001 microseconds). No jobs or polls run in that interval. The
conductor starts the new music on the transition, before the new view.
Use `video.samples[].publication` to count held views. The 15 Hz game
clock and 30 Hz rendering schedule resume after loading.

### Processor responsibilities and inspections

The v10 lock already provides these routes. Only the guest image set
changes. The 3DO ARM60 handles input, collision, line of sight, damage,
game rules and HUD. It reloads the stage's BSP and textures before sending
the next job to the ST018. The ST018 rebuilds its Dreamcast RAM index on
stage changes and projects the world on the PS1 GPU. Four direct-color
pages hold the pads, check mark and grate. GP0 62h blends the score card
background and alert panels with the world.

The Genesis 68000 conducts 30 sound sources directly and sends notes
to the Genesis Z80, Neo Geo Z80, Neo Geo Pocket Color Z80, SNES SPC700,
Saturn 68EC000 and Dreamcast AICA ARM7. It also forwards the following
three independent requests in Relay once on reset and once per active tick.

| Worker | Genesis RAM request / reply | Worker state |
| --- | --- | --- |
| Master System Z80A | `610 / 614` | Latched A and B bits |
| Atari 5200 6502C | `611 / 615` | Grid phase 0–59, warning at 36, live at 48 |
| Game Boy LR35902 | `612 / 616` | Consecutive tracking ticks, fires at 45 |

Offsets are hexadecimal. In each worker's own RAM, bytes 80 and 81
show the last request and state. The conductor remembers forwarded
requests at 618–61A. Bit 6 marks a valid transfer. Bit 7 alternates.
The low six bits carry the argument or result. A zero argument resets
the worker. A shared 20 ms guest deadline bounds the wait for replies.
The error word at 3DO offset 10100 reports 31, 32 or 33 for a missing
reply in table order and 34 for an out-of-range reply.

The campaign preserves the first 27 little-endian words of PlayState.
At 3DO offset 10000, words 27–34 add stage (0 or 1), circuits, grid phase,
charge, grounded on grid, grid damage count, shots fired and sentry hits.
Words 35–38 add last transition load time in microseconds, completed rounds
of worker exchanges, prior Sluice ticks and pad notification ticks left.
Direct Relay starts with zero prior ticks. The 76-byte renderer mailbox
below is unchanged. All these measurements use modeled time.

## Build and verify the v10 package

Use the tools in the build instructions below. From the checkout root,
choose a fresh package folder. `--gpu` opts into the v10 ABI. A silent
build uses the two ARM processors, a direct music build adds the 68000,
and `--ensemble` or `--package` adds another six sound CPUs.

```powershell
$bh = (Resolve-Path out/idea0002-audit-v6/boothush.exe).Path
python -B scripts/generate_idea0002_v10.py --boothush $bh --check
python -B ports/quake-idea0002/build_tideworks.py --gpu --out-dir out/Tideworks-GPU --package $bh
Push-Location out/Tideworks-GPU
try {
    $run = @('--machine','custom','--board','idea0002-full-v10.lock.json',
             '--images','tideworks.images.json','--input','walkthrough.json',
             '--video-fps','30','--ticks','330000000','--until-us','12000000',
             '--timeout-ms','145000','--inspect-bank','3do.dram_2m:0x10000:108',
             '--inspect-bank','3do.dram_2m:0x10100:4','--inspect-bank','3do.dram_2m:0x10140:76',
             '--inspect-bank','genesis.work_ram_64k:0x500:20')
    & ./boothush.exe @run --evidence ../Tideworks-GPU-win
    & ./boothush.exe @run --evidence ../Tideworks-GPU-repeat
} finally {
    Pop-Location
}
Get-FileHash out/Tideworks-GPU-*/run_manifest.json
python -B scripts/check_idea0002_mix.py --images out/Tideworks-GPU/tideworks.images.json --evidence out/Tideworks-GPU-win
python -B scripts/verify_tideworks_mix.py out/Tideworks-GPU out/Tideworks-GPU-win --jobs 3
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -R tideworks
```

The faster test uses `route.json` and 8,145,000 microseconds. Use
`schedule(steps, START_3D)` to build v9 or v10 input. Frame zero is due at
150,000 µs, with the first control read 66,667 µs later. Button masks
are held until replaced. The maximum for both is 1023. Earlier boards retain
the 511 limit. A jump needs a fresh press on the ground. Holding the
key through a landing never starts another jump.

### Native video and evidence in v10

The ARM60 validates the same BSP29 data as v9 and marks visible leaves.
It initializes the [GPU](idea0002-ps1-gpu.md) with ten indexed texture
sheets, two palettes, hazard stripes and an original font. The ST018
uses 7,168 bytes of Dreamcast main RAM to index the 154 axial faces by
tile. It visits visible tiles from back to front, transforms the surfaces,
clips the near and screen edges, splits close surfaces into smaller pieces
and submits textured triangles and quads through GP0. The ARM60 waits
for the reply, adds the instrument panel and publishes the display.
The world covers 320×208 and the panel occupies the bottom 32 rows.
Both are drawn in the same 320×240 BGR555 area in PS1 VRAM.

The two views per tick have alternating budgets of 33,333 and 33,334 µs.
Publications 1 and 2 show the spawn. The first control poll advances the
simulation once. Publication 3 shows the midpoint between the previous
and current camera and drone positions, and publication 4 shows the full
move. The yaw follows the shorter arc. Restarts snap to spawn. Rules, HUD,
leaf selection and audio events follow the current 15 Hz simulation.
The camera can therefore trail the HUD by half a movement step.

Each `video.samples[].publication` identifies the last frame latched
at that sample. Zero means black before the first latch. Sampling begins
at 1/30 second and excludes the stop boundary. In a 12-second run the
359 samples can include repeats and omit a final publication. Inspect
`frame.ppm` for the final latched image. Memory inspections refer to the
stop boundary, and VRAM may already be receiving the next frame.

The v10 mailbox at `3do.dram_2m:0x10140:76` has 19 little-endian words.
Words 0–6 and 10–11 retain the v9 meanings below. Words 7–9 now count
tiles in visible leaves, selected surface pieces before subdivision and
submitted world packets. Words 12–17 give camera X/Y/Z, yaw and drone X/Y.
Word 18 is maximum time from the due time to publication in microseconds,
including the HUD. See `devices["ps1.gpu"]` for packet and VRAM counters.

The painter assumes one deck, one roof and at most one wall per tile edge.
Billboards are ordered by cell. Edge occlusion, affine texture swimming and
small seams can be visible, especially in oblique views. There is no GPU
cycle model. Guest deadlines do not measure host presentation speed.

### Preserved v9 software renderer and shared inspection fields

To reproduce v9 use `--3d` in place of `--gpu`, the v9 generator and lock,
fresh `Tideworks-3D` paths, `--video-fps 15` and a 48-byte render mailbox.

The ARM60 validates the external-texture BSP29 subset, constructs the
floor index and marks visible leaves. The ST018 reads its job, intersects
those rectangles with vertical view planes and draws textured strips.
The walls, ceiling, stairs, door and decks use the same projection.
Horizontal visibility and collision still use different BSP trees.
The floor support height is the maximum under four hull corners. A
grounded player can step up 32 Q8 units. The third rise is 96. The eye
is 112 above the feet and the body is 152 high beneath a ceiling at 384.

The ST018 boots in 16 KiB of local RAM. Its data windows are
`0x02000000` for 2 MiB of 3DO DRAM, `0x04000000` for 8 MiB of Dreamcast
VRAM and `0x06000000` for the first MiB of Dreamcast main RAM, which
holds the column and depth buffers. The mappings are specific to this
custom board. The current A32 guests use byte and word transfers.
The world uses 80 pairs of columns by 104 rows. Sprites and the HUD use
the 160-pixel width. The ARM60 waits for the completed sequence number,
draws the HUD and publishes a 160×120 frame doubled to 320×240.
The fixed-rate evidence sampler can repeat the last complete image.

Inspect these little-endian words in `3do.dram_2m` with `--inspect-bank`.

| Offset and length | Meaning |
| --- | --- |
| `0x10000:108` | v8 state plus feet Z, vertical speed, grounded, jumps, landings, blocked step this poll, peak Z. One tile is 256 units. |
| `0x10100:4` | Zero on success. Errors 20 through 28 denote face table, vertex, texture, edge tables, leaf ownership, face header, edge chain, geometry and floor coverage. Error 30 denotes no render acknowledgement in 250 ms. |
| `0x10140:48` | Request, completion, visible leaf mask, key X/Y, medkit X/Y, faces considered, submitted after culling, nonempty spans, maximum worker latency in µs, late frames. Treat statistics as complete only after acknowledgement. |
| `0x60000:4` | Published face count. The following 32-byte records store axis, distance, side, two U limits, two V limits and material. |
| `0x64004:16` | Leaf start indices and exclusive end, 0, 65, 114 and 154. |

This is an axial polygon subset with one deck per cell, a common ceiling,
upright camera, billboard actors and distance shading. No sloped floors,
overhangs, baked lightmaps, arbitrary BSPs or general QuakeC support.
The Skimmer and interaction traces still use horizontal collision rules.
Wall-clock speed depends on the host. See the [verified v9 run](idea0002-progress.md).

## Build tools and preserved v8 package

From the repository root on Windows, use CMake, Ninja, Python, LLVM Clang
and ld.lld. Use fresh output paths. The generator refuses to overwrite
the guest directory. The artwork comes from the sibling ClasSICK-Assets
checkout. The WAD manifest identifies individual input files and hashes.
If the ARM tools are separate, set `BOOTHUSH_ARM_LLVM_BIN` to their directory.

```powershell
cmake -S . -B out/idea0002-audit-v6 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DBOOTHUSH_GUEST_ONLY=ON -DBOOTHUSH_TEST_MUSIC_LOOP=ON
cmake --build out/idea0002-audit-v6 -j 5
$bh = (Resolve-Path out/idea0002-audit-v6/boothush.exe).Path
python -B scripts/generate_idea0002_v8.py --boothush $bh --check
python -B ports/quake-idea0002/build_tideworks.py --out-dir out/Tideworks --package $bh
```

The package copies the executable and immutable lock and builds the
eight-CPU ensemble. For a separate development directory, use
`--ensemble` in place of `--package $bh` to omit the launcher and
emulator. Omitting both uses two CPUs with direct music register writes.
`--silent` builds just the ARM guest. `--wad PATH` can supply a compatible
prebuilt local Sluice WAD. Keep all packages and captures under ignored
`out/`. No external game, PAK or firmware is required.

For manual use only, the launcher supplies `--play-window`, 15 billion
instructions, 30 minutes of guest time and a 35-minute wall timeout. It
exits at the first limit or when closed. The window uses ordinary Win32
messages. Key taps are latched per reader until its next sample and focus
loss clears controls. Multiple taps between two polls can merge. Holding
a drag beyond eight client pixels from the starting point turns until
release or mouse leave. The host never grabs the system mouse. The game
continues when unfocused. Actual refresh and playback depend on the host.

## Reproduce the v8 run with no display or sound device

```powershell
$pkg = 'out/Tideworks'
$board = "$pkg/idea0002-full-v8.lock.json"
$images = "$pkg/tideworks.images.json"
$run = @('--machine','custom','--board',$board,'--images',$images,
         '--input',"$pkg/walkthrough.json",'--ticks','120000000',
         '--until-us','12000000','--timeout-ms','90000',
         '--inspect-bank','3do.dram_2m:0x10000:80',
         '--inspect-bank','genesis.work_ram_64k:0x500:20',
         '--inspect-bank','3do.dram_2m:0x10100:4',
         '--inspect-bank','genesis.work_ram_64k:0x600:8',
         '--inspect-bank','3do.dram_2m:0x10110:16')
& "$pkg/boothush.exe" @run --video-fps 15 --evidence out/Tideworks-run1
& "$pkg/boothush.exe" @run --video-fps 15 --evidence out/Tideworks-run2
Get-FileHash out/Tideworks-run*/run_manifest.json
python -B scripts/verify_tideworks_mix.py out/Tideworks out/Tideworks-run1 --jobs 3
```

The verification script performs one unmuted stream check and 36 independent
muted runs using the same BootHush executable. It checks the reference WAV
payload, identities, CPU states, input delivery, inspections, sample counts
and the change in the mixed PCM hash. For a faster route use `route.json`
and 7,800,000 microseconds. For a longer interactive audio-path smoke test
without a window or replay use the following command.

```powershell
& "$pkg/boothush.exe" --machine custom --board $board --images $images --ticks 15000000000 --until-us 31000000 --timeout-ms 180000 --check-stream --inspect-bank genesis.work_ram_64k:0x500:20 --inspect-bank 3do.dram_2m:0x10000:80
```

The extended idle check uses the same command with `--until-us 180000000`
and `--timeout-ms 260000`. For the exploratory run, generate an input
file from the checkout root with the following Python and run twice
using the command below. Neither run needs the window.

```python
import random
import sys
from pathlib import Path
sys.path.insert(0, "ports/quake-idea0002")
from build_tideworks import schedule, write_json
rng = random.Random(215344)
steps = [(1, 16), (64, 1), (128, 8), (1, 10)]
for _ in range(130):
    mask = rng.choice((1,1,1,2,4,8,5,9)) | rng.choice((0,0,16,32)) | rng.choice((0,64,128))
    steps.append((mask, rng.randint(3, 11)))
steps = steps[:55] + [(256,1)] + steps[55:100] + [(256,1)] + steps[100:]
write_json(Path("out/Tideworks-exploration.json"), schedule(steps))
```

```powershell
& "$pkg/boothush.exe" --machine custom --board $board --images $images --input out/Tideworks-exploration.json --ticks 500000000 --until-us 61200306 --timeout-ms 90000 --inspect-bank 3do.dram_2m:0x10000:80 --inspect-bank 3do.dram_2m:0x10100:4 --check-stream
```

The regression fixtures generate a small independent WAD. Only BootHush
executes the guest. The focused suite checks movement, key and gate
requirements, combat, health depletion, restart, visibility, physical
blocking, entity placement, script changes, malformed data, stream
equivalence, invalid buttons and path protection.

```powershell
$env:BOOTHUSH_EXE = $bh
python -B -m unittest discover -v -s tests -p test_idea0002_tideworks.py
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -R tideworks_window
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -j 4
```

The Windows-only `tideworks_window` test builds a separate BootHush CLI.
It leaves the window hidden and the audio driver closed. Only that target
replaces focus detection with synthetic focus messages and posts Win32
keys after guest frame publications. The test covers overlapping bindings,
focus loss, ignored keys, a restart tap, the full route and Escape. The
guest reads the normal control register. There is no replay file. The
manifest identifies `hidden_test_messages`. No production command or
environment option enables this input source.

To repeat that test with the packaged art from this checkout, use the
test executable explicitly. This command checks the full route. The CTest
fixture also samples an earlier stop after focus loss.

```powershell
& ./out/idea0002-audit-v6/boothush_board_window_test.exe --machine custom --board $board --images $images --play-window --ticks 100000000 --until-us 9000000 --timeout-ms 30000 --inspect-bank 3do.dram_2m:0x10000:80 --inspect-bank 3do.dram_2m:0x10110:16
```

## December 15 v8 verification

These SHA-256 values identify the local run. ClasSICK-Assets was at
`58b078c3c5dbe3428c96d3c0fdda74fbc44e4206` with local changes.
Use the WAD and its input hashes to identify the artwork.

| Item | SHA-256 |
| --- | --- |
| BootHush executable | `4de479d053b8e956fb3a45aaf3673a887c716972555abaf9d43bcb7274f71ea0` |
| WAD | `d0d8316cbb0de6d39bf51c2da13332a160f84b0f2928498aa095d512746a080e` |
| BSP | `ba65f069544e9c0325a452eef20a7206304679ffd72ef6b474f278c0d60fd4a3` |
| Rules | `84367f92fed4263f05d4e2b0b4ca1fb854bf6064cd89bab806c16db73c946fc1` |
| ARM guest | `dbb535dcbcf1e969fd6709cc367cab3aaf1d7070d48b52250ed06c77e335b1fd` |
| Guest image manifest | `a7f9bc3d47b3ed6c531e4f80a27b11a399b480aeee8819bc01fa438a0014c5f5` |
| Walkthrough input | `bc6c8ec591a6bc9ea1e74d0710ceddb58f6b428884c39e533d4b4e7867b7507c` |
| Both run manifests | `8e5b888a7f4cb542024b8a49fb6660c778f4a0f5c118ca0ec024b680a9486622` |
| Unmuted PCM | `f3c240bbcb2b5e3c60f32b14a884f0db577eee7eee96f7ae5724c8c2c79ae34f` |
| Rebuilt CLI after hidden-test integration and Mac warning cleanup | `451c20bfa65d6564c06aa89764bdb7c631f518184d8e6614282d1b1e671e752b` |
| Hidden test CLI | `9f6fd36ee3682be14eee90df93eba2080330b1ff234029ffc2b7f150cc1a6c2b` |

The long walkthrough ended with 100 HP, one key, an open gate, one
defeated Skimmer and a completed level. Each run executed 81,969,382
instructions and accessed ten banks. The guest accepted four effects.
The shorter test route holds pulse longer and produces eleven effects.
The rebuilt regular CLI reproduced the same walkthrough manifest as the
packaged executable. The hidden CLI with the packaged images closed on
Escape after 114 publications, 113 guest polls and zero scheduled inputs.
Its final state had the same position, health and objectives. The different
initial input sequence includes a restart, so the audio duration and VM
counters differ.

The packaged batch file was also exercised in a temporary path with
spaces using the hidden test CLI in place of the windowed executable.
The unmodified batch file located its local lock and images when started
from a different working directory, then returned exit code zero after
114 publications. This check never took focus or wrote to a sound device.

A separate damage and healing route used the following (mask, poll count)
pairs in `build_tideworks.schedule`. Stop after the first five pairs at
4,321,688 us to observe 60 HP and the defeated Skimmer. The sixth pair
ends at 5,055,025 us with 100 HP and the medkit consumed. The full route
ends at 10,855,054 us with the exit active and victory set.

```python
[(1,16), (64,1), (1,16), (0,24), (128,7), (8,11),
 (4,11), (1,27), (32,16), (1,32), (64,1)]
```

The full regression run also used these local environment variables.

```powershell
$env:BOOTHUSH_CLASSICK_LIVE_ROM = 'C:\ClasSICK\mac-candidate-anchored-20261112-a\classick-live.rom'
$env:BOOTHUSH_TEST_FFMPEG = 'C:\Repos\boothush\out\windows\ffmpeg\ffmpeg.exe'
```

For the separate [active-profile build](active-profile-build-20261115.md),
the manual Windows link now includes winmm. Keep the pinned media archive
unchanged and use a fresh output path outside the repository.

```powershell
$tools = 'C:/ClasSICK/bootstrap-clean-source-verified/.tools'
$env:CMAKE_BUILD_PARALLEL_LEVEL = "4"
python -B scripts/build_active_profiles.py --cmake "$tools/cmake/cmake-4.4.4-windows-x86_64/bin/cmake.exe" --ninja "$tools/ninja/ninja.exe" --compiler-bin "$tools/llvm-mingw/llvm-mingw-20260908-ucrt-x86_64/bin" --x64-media-archive C:/Repos/.task-temp/boothush-replay-series-20261114-a/libboothush_x64_media.a --output C:/Repos/.task-temp/boothush-tideworks-twins-20261215-b
& C:/Repos/.task-temp/boothush-tideworks-twins-20261215-b/a/boothush-active.exe @run --video-fps 15 --evidence out/Tideworks-active
```

## Guest contract and time

V8 retains the v7 catalog and declares the ARM60 little-endian. The new
bridge is custom wiring. A 32-bit read at `0x05000000` returns the full
button mask. At `+4` it returns the low 32 bits of guest microseconds.
The 68000 can read high and low input words at `0x4000c0` and `0x4000c2`.
A 32-bit write to `+8` publishes the finished 160 by 120 RGBX surface
at `0x04000000` in Dreamcast VRAM. BootHush expands each pixel to a
two-by-two square for the existing 320 by 240 output. The host does
no game simulation, visibility, scene drawing or collision work.

Use `boothush.input_replay.v1` events with `device_id` equal to
`board.play_controls`, pin `buttons`, integer `time_ns` and the combined
mask (0 through 511). Each event replaces the state. At most 65,536
events are accepted. Equal-time changes keep file order. The stop check
precedes due inputs, then video sampling, then the next instruction.
The guest renders once at startup, then polls at a nominal 66,667 us
cadence. Slow frames can delay polling. The guest discards accumulated
lateness. Replay events placed halfway between polls avoid ties.
A delivered event need not have been sampled. The trace records changed
input values, while `controls_reads` counts all samples.

The sampler takes the last published surface at the first scheduler
boundary on or after each requested time. The first sample is due at
66,666,667 ns. The exclusive 12-second stop leaves 179 samples. The
walkthrough video adds one black frame before them for alignment with
the mix starting at zero. The live framebuffer may already be partway
through the next redraw. End-of-run bank inspections describe guest
memory at the stop boundary, independently of any sampled image.

| Inspect | Meaning |
| --- | --- |
| `3do.dram_2m:0x10000:80` | 20 little-endian 32-bit fields in `PlayState` order. First eight are x, y, yaw, HP, key, gate, kills, victory. Divide positions by 256 for tiles. A turn is 256 yaw units clockwise from east. |
| `3do.dram_2m:0x10100:4` | Little-endian level status. Zero means loaded, 1–10 indicate invalid BSP structures, 11–12 invalid entities or placement, 13–15 bad program and 16 a runaway script. Failures publish a guest diagnostic screen. |
| `3do.dram_2m:0x10110:16` | Four little-endian words counting touch and use calls, statement count and last result mask. Use bits 1, 2 and 4 mean open, win and deny. |
| `genesis.work_ram_64k:0x500:20` | Five big-endian words for the score cursor, next deadline, dispatch count, gate level and last dispatch time. |
| `genesis.work_ram_64k:0x600:8` | Shared with the ARM at `0x06000600`. Gate byte, pending effect byte, two reserved bytes and a big-endian accepted-effect counter. |

The [score](idea0002-music.md) follows gate changes. Pickup, pulse,
damage and victory share a second voice on the CLIO model. A newer
effect can preempt an older one. Simultaneous changes share a single
command slot. The 68000 polls it independently of the display.
`--play-window` uses waveOut when available. `--check-stream` drains
the same signed 16-bit, mono, 44.1 kHz mix in headless mode. Output
blocks retire at roughly 1/30 second guest intervals. The final drain
zero-pads unequal tails. The digest covers PCM before device submission.
The manifest distinguishes queued, rejected and suppressed samples,
queue saturation and output failures. An unavailable device permits silent
play. Closing the window can discard the last queued blocks. No speaker
underrun measurement is available. Neither option accepts `--evidence`.
Replay input is exclusive with the window.

## V8 engine boundary

The freestanding C guest uses Clang's ARMv4 target and the A32 subset
implemented on this ARM60 model. Its 12.5 MHz clock and instruction
costs are modeled. SWI yields while waiting for a frame. Collision
uses the fixed-point BSP29 hull and the dynamic door. Render leaves
drive the compiled PVS worker. Entity records supply six positions.
Two original programs in a 544-byte `progs.dat` govern the key, gate,
denial and exit. The VM implements DONE, STORE_F, RETURN, IF, IFNOT and
GOTO with a custom globals ABI and a 64-statement limit per call.
See [source provenance](../ports/quake-idea0002/UPSTREAM.md).

This level uses textured grid raycasting and depth-tested sprites,
fixed-height rooms, a simple pursuit routine and a square player hull.
The renderer reads the material grid separately from BSP collision.
Arbitrary BSPs, a polygon renderer, general QuakeC, edict physics, full
engine startup and the original game's assets are outside this build.
The sound sources are modeled to varying degrees. The play profile
does not exercise every CPU, memory bank or video controller. The
emulator reports `locked_board_implemented_prefix` for this run.
