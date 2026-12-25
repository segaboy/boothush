<h1 align="center">
  <a href="docs/brand/README.md"><img src="docs/brand/BootHush-banner.png" alt="BootHush" width="960"></a>
</h1>

<p align="center">
  <strong>Build a virtual mainboard. Run real guest code. Inspect what happened.</strong>
</p>

What if an Atari 7800 CPU could address 16 MiB of Dreamcast RAM? What if
an NES program could play both Genesis sound chips? In BootHush, those
are two small JSON files and two runnable examples.

BootHush is a **headless emulator and development platform**. Use it to
design hardware combinations, test a port on a fixed machine, or embed
an emulated board in a player. The same board and guest images work in
an unattended test and in a host that supplies input and presents frames.

![A drag race from the countdown to third gear, with a panel on the right that lists processors and memory banks](docs/images/full-board.gif)

A race in the made-up test city of [NSFU-BH](https://github.com/segaboy/NSFU-BH),
a game that puts all 40 processors of the [full board](boards/all-chips-v21.bhm)
to work. The [panel](docs/board-activity.md#wide-view) beside it lists what
they do and how much memory they use.

[Windows and Linux builds](https://github.com/segaboy/boothush/actions/workflows/build.yml) · [Build and test](#build-and-test) · [Machine format](docs/machines.md) ·
[Python SDK](docs/machine-sdk.md) · [C API](docs/board-api.md) ·
[Command reference](docs/cli-reference.md) · [Logo and startup assets](docs/brand/README.md)

## BootHush Desktop preview

**Working on BootHush itself?** Open `BootHush-Dev.cmd` in the Windows
clone or run `sh ./BootHush-Dev.sh` on Linux. The [development launcher](docs/desktop.md#work-from-a-source-checkout)
builds the engine and opens the GUI from this checkout. Use **Copy AI
instructions** to work on a game and the engine together. The repositories
keep their own commits. See the [workspace rules](docs/workspace-AGENTS.md).

Extract the [portable desktop](docs/desktop.md) to a writable folder
outside Git. Run `BootHush.exe` on Windows or `./BootHush` on Linux.
Each game gets its own repository under `Projects/`. All games share
the SDK in `App/` and write output to `Builds/`. Move the whole folder
to take your projects and builds with you.

Get the newest desktop prerelease from [GitHub Releases](https://github.com/segaboy/boothush/releases).
Choose **Update** in the toolbar for subsequent versions. BootHush
checks the latest tested Windows and Linux pair and restarts after a
verified update. Developer Mode fast-forwards a clean local `main`.

Sign in on the **Git** tab. Choose **Projects → My GitHub projects** to
find your public and private games. Select **Clone & open** or **Open local**,
then [review your commits and push](docs/desktop.md#commit-and-push-a-game).
For a new game, use the [Workshop prompt](docs/game-development.md#1-accept-the-workshop-handoff)
and [project layout](docs/project-layout.md). A versioned `game.json` on
the default branch makes the game discoverable.

To assemble a [prepared port](docs/ports.md), choose a local project,
a public GitHub release or a `.bhp`, then supply your own original media.
BootHush checks the file and writes a private `.bhc` outside Git. Try
**Build cartridge** then **Try sample** with the included `Starfield.bin`.

| Choose a port and your own media | Test the finished cartridge |
| --- | --- |
| ![The Build cartridge tab with the Starship sample and the file Starfield.bin](docs/images/desktop-build.png) | ![The Test game tab with the finished cartridge and the buttons Quick test and Play](docs/images/desktop-test.png) |

## Try a board

Each example generates original guest programs locally. No commercial ROM,
firmware download, external emulator or graphics window is required.

| Machine | What the guest does | What to check |
| --- | --- | --- |
| [Atari 7800 + Dreamcast](boards/atari-dreamcast.bhm) | A 6502C selects pages of Dreamcast SDRAM through a 16-bit register. | The final byte of the 16 MiB bank is `5a`. The same CPU address on another page holds `27`. |
| [NES + Genesis](boards/nes-genesis.bhm) | A 2A03 program drives the SN76489 and YM2612 through byte ports. | Inspect the two WAV stems and their mix. |
| [N64 + five 16-bit systems](boards/mips-16bit.bhm) | A VR4300 sends a byte to the SNES, Genesis, Sega CD, Neo Geo and 32X processors in sequence. | Five replies turn `A` into `F`. Change the input and the result changes too. |
| [All chips v19](boards/all-chips-v19.bhm) | Add ARM cartridge buses, two inset planes and 21 independent banks to the [raster board](docs/auxiliary.md). | Use the v19 image manifest and `--strict-full`. |
| [All chips v20](boards/all-chips-v20.bhm) | Add a [media drive](docs/media-drive.md) for loading during play and guest save commits. | Use the v20 image manifest and `--strict-full`. |
| [All chips v21](boards/all-chips-v21.bhm) | Play samples on a 64-channel [AICA](docs/aica.md), mix in stereo and read an analog stick. | Use the v21 image manifest and `--strict-full`. |
| [All chips v22](boards/all-chips-v22.bhm) | Play movies on the PlayStation's [motion decoder](docs/mdec.md) in 24-bit color, and add four buttons and a gamepad's motors. | Use the v22 image manifest and `--strict-full`. |
| [All chips v18 raster](boards/raster-v18/all-chips-v18.bhm) | Keep the v17 display stack and add 25 [raster and DMA ports](docs/raster.md). | Check both ARM masters with `--strict-full`. |
| [All chips v17](boards/all-chips.bhm) | Select the entire v17 reference board, preserving its wiring and exact lock hash. | See which parts have implementations and which still need work. |

From the checkout, after building, run any of these PowerShell commands.
Use a fresh output directory on each run.

```powershell
$bh = 'out/windows/boothush.exe'
python -B examples/machine_guests.py $bh atari-dreamcast out/banks --run
python -B examples/machine_guests.py $bh nes-genesis out/sound --run
python -B examples/machine_guests.py $bh mips-16bit out/relay --run
(& $bh --board-validate boards/all-chips.bhm | ConvertFrom-Json).summary.counts
```

The first three runs deliberately stop at a scheduler tick limit. Read
`run.inspections` in the JSON result for the memory examples. The sound
example writes WAVs under `out/sound/evidence`.
The [PC Engine sound ports](docs/machines.md#pc-engine-waveforms) also
let a guest program a separate 32-sample waveform for each PSG channel.

## Design your own machine

Save this as `boards/my-board.bhm`. The base supplies available parts,
their dependencies and their original connections.

```json
{
  "schema_version": "boothush.machine.v1",
  "base": "idea0002-full-v17.lock.json",
  "hardware": ["atari7800.cpu_6502c", "dreamcast.main_ram_16m"]
}
```

```powershell
$catalog = & $bh --board-catalog boards/idea0002-full-v17.lock.json | ConvertFrom-Json
$catalog.instances | Where-Object programmable | Select-Object instance_id, model, implemented
& $bh --board-validate boards/my-board.bhm
& $bh --board-resolve boards/my-board.bhm --output out/my-board.lock.json
```

Use a `.bhm` directly during development. Freeze a lock to reproduce a
build. The image manifest binds the software to the resolved board by
SHA-256. An incompatible board fails before the guest starts.

A board editor can populate checkboxes from the catalog, generate
[versioned JSON](docs/boothush.machine.v1.schema.json), and show the
dependencies and address map returned by validation. Pick individual
components, whole donor systems or the entire inventory. Set memory limits,
wire a shared bank, add wait states or assign a page selector. The
[format guide](docs/machines.md) explains automatic wiring and its limits.

### Combine Genesis and TurboGrafx-16 video

The [v18 machine example](docs/machines.md#genesis-and-turbografx-16) selects
both complete donors. The HuC6270 scrolls a tile background, the HuC6260
supplies its palette, and the Genesis VDP draws sprites and an overlay.
The [player port](docs/machine-player.md#paired-video) publishes the result
as a 4:3 frame. Use the [wide dashboard](docs/board-activity.md#wide-view)
to see both video systems, RAM traffic and optional
[CPU idle-loop profiles](docs/idle-profile.md) alongside the game.

The player and [offline renderer](docs/machine-player.md#display-filter)
scale the original paired 256×224 raster directly to the 4:3 game area.
Add `--scanlines soft` to a custom play session or dashboard BMP capture.
F3 cycles through soft, strong and off. Telemetry stays unfiltered.

Paired video also supports a per-line Genesis Plane A scroll table and a
guest-controlled additive mixer with black and white fades. Independent
eight-bit gains on the TurboGrafx-16 and Genesis inputs allow crossfades
under guest control. See the [port addresses and example](docs/machine-player.md#paired-video).
Optional [paired raster tables](docs/machine-player.md#paired-raster-tables)
let a guest scroll the VDC background and Genesis Plane B independently
on every row. The board combines the two palettes for 15-bit color and
can average both layers behind ordinary sprites and text.
The independent [paired sprite color mode](docs/machine-player.md#paired-sprite-colors)
uses the same board to display selected Genesis sprites in RGB555 or
RGB666 with a guest-provided two-bit tone per pixel. A guest can use
[foreground stencils](docs/machine-player.md#foreground-stencils) to
let those sprites pass behind individual pixels of scrolling scenery.

Custom machines can select a larger read-only program ROM and map it into the address spaces
of multiple processors. For longer sequences use `--capture-seconds N` with
an evidence directory to bound both sound and video recording at up to
240 seconds. Allow enough disk space for every uncompressed panel image.

## Package a game for a console

Name your console in a `.bhm`, then build a **BootHush Cartridge** (`.bhc`).
The [cartridge SDK](docs/cartridges.md) bundles the design, frozen wiring,
guest programs and optional console and game artwork. Test the packaged
copy with a bounded replay or pass its verified files to a native host.
For a new project give a developer or coding agent your `.bhm` and the
[game development guide](docs/game-development.md).

```powershell
python -B examples/starboard.py out/windows/boothush.exe out/starboard
python -B sdk/cartridge.py --boothush out/windows/boothush.exe verify out/starboard/ship.bhc
```

On Linux build `all board-api` and use `python3` and `out/linux/boothush`.
In the example, Starboard is the console and Starship is the game. Changing
the console's name preserves the hardware fingerprint. The demonstration
removes the loose build files before checking that Right moves the ship.

## Choose how to run it

| Application | Interface |
| --- | --- |
| Build scripts, developer tools and CI | [Python SDK](sdk/boothush.py) or `--machine custom` with bounded runs, replay, inspection and evidence files |
| Console shell or native application | [C API](docs/board-api.md) with independent sessions, guest-time stepping, digital buttons, an analog stick and triggers, a gamepad's motors, RGB24 frames, signed mono or stereo PCM and physical memory access |
| Playtesting on Windows | Opt in to `--play-window`, [gamepad input and the activity panel](docs/board-activity.md) |
| Fixed-machine port development | [Macintosh 128K and PC/AT 286](docs/classick-integration.md), [NES](docs/nes.md), [NES C library](docs/nes-api.md), [frame capture](docs/headless-capture.md) and [x64 development probes](docs/classick-x64.md) |

[![Four cars race beside the activity panel in full size](docs/images/panel.png)](docs/images/panel.png)

The wide panel takes the right quarter of a 16:9 picture, in play and in
headless captures. Open the picture to read it, and see
[what the meters mean](docs/board-activity.md#reading-the-meters).

For longer headless tests, [mark guest polling loops](docs/idle-profile.md)
and use `--warp-idle --skip-media` to check guest state. Use
`--verify-suite` to run independent cases in parallel. For visual and
audio checks, `--inspect-snes` reads an offline reference dump and
`--compare-snes` measures differences against either a recording or a
running custom board. Use [dual playthrough](docs/machine-sdk.md#dual-playthrough)
to stream live reference frames directly into a second guest run, compare
selected scenes and locate the worst matching frames. See the [command reference](docs/cli-reference.md#headless-custom-board-checks)
for the input formats and timing limits.

Processors whose code and data nothing else can reach run in long stretches.
On one Linux host this cut the time for eight seconds of a race on the full
board from 10.4 to 5.9 seconds, with the same results to the byte. Add
`--single-steps` to [rule it out](docs/idea0002-operator-guide.md#checking-scheduling-and-video-optimizations)
when a result looks wrong.

### See input reach a guest

```powershell
python -B examples/player.py $bh out/player
```

The [ship example](docs/machine-player.md) runs for 650 ms of guest time.
The 6502 program reads scheduled controls, moves a ship, changes its color
and publishes seven frames. Inspect `out/player/run/frame.ppm` or follow
the guide to play with WASD and Space. The C host can supply the same
buttons and retrieve identical pixels without opening a window.

![A small ship flies a loop over a field of stars, and the keys that move it light up below](docs/images/ship.gif)

This is the same guest with a longer schedule. The row of keys was added
to the picture. It shows which buttons the replay holds at that moment.

## Build and test

GitHub Actions builds Windows x64 and Linux x86-64 from the same source.
Open a successful [build run](https://github.com/segaboy/boothush/actions/workflows/build.yml)
and extract the artifact for your host. The command-line runner lives in
`bin/` in the SDK and `App/bin/` in the portable desktop.

### Windows

Use CMake 3.21+, Ninja, a Windows C11/C++20 toolchain and Python 3.9+.
The following configuration uses LLVM-MinGW. Start in a fresh build directory.

```powershell
cmake -S . -B out/windows -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release -DBOOTHUSH_GUEST_ONLY=ON
cmake --build out/windows
ctest --test-dir out/windows --output-on-failure
cmake --install out/windows --prefix out/sdk
```

The install includes the native libraries, C headers, CMake packages,
Python SDK, schema and example boards. The [C integration guide](docs/board-api.md)
shows how to link with `BootHush::board`. The Python module takes the path
to the CLI. For optional test media, ARM tools and longer regressions see
[build details](docs/cli-reference.md#build-and-test) and the
[guest-only test guide](docs/idea0002-operator-guide.md#guest-only-regression).

### Linux

```sh
make -f Makefile.linux -j4 BOOTHUSH_GUEST_ONLY=ON OUT=out/linux
python3 -B examples/machine_guests.py out/linux/boothush mips-16bit out/relay --run
```

See [Linux build and tests](docs/linux-build.md) for the native headless
build, optional shared library and host limitations.

## What the numbers mean

The inventories v17 to v19 have **254 entries from 26 donor systems and
board helpers**. V20 and v21 have **255** with the [media drive](docs/media-drive.md),
and v22 has **257** with the PlayStation's [motion decoder](docs/mdec.md) and its DMA channels.
BootHush recognizes **229** implementations in v17 and **231** in v18,
which adds the two TurboGrafx-16 video models. Every entry has a registered
model in v19 to v22 and in the [v18 raster board](docs/raster.md) they
build on. Those [raster devices](docs/raster.md) implement specific
operations, including tile fetches, blits, color math, scanout samples and
a DMA transfer. The counts include memory, bridges and subfunctions. They
measure available models and say nothing about how much work a particular
game assigns to each chip.

- **23 entries in v18 and 25 in v17 lack a backend.** Use `--strict-full` to reject boards with
  unsupported entries. Check runtime evidence for actual processor, memory,
  video and sound activity.
- Some devices require a specific group of processors, banks and registers.
  An address map can validate even when a guest uses an unsupported instruction
  or device operation. The models have different timing and fidelity limits.
- The full-board inventory can grow. A new CPU family such as a 486 needs
  an execution backend, bus and reset support, a toolchain contract and tests.
  Today's PC/AT profile models a 286. The [x64 probes](docs/classick-x64.md)
  do not boot a complete UEFI guest.
- Only load trusted local definitions and images. Machine files can reference
  other files. Keep commercial media, generated guests and captures out of Git.

## Projects and technical guides

- [Tideworks](https://github.com/segaboy/Tideworks) develops the standalone
  game on the v10 board. BootHush keeps an earlier [campaign fixture](docs/idea0002-tideworks.md)
  for compatibility tests.
- [Board projects and graphics](docs/board-projects.md) covers the PS1,
  Dreamcast, Jaguar, N64, 32X and Saturn paths, the sound mixer and the
  [hardware specification](docs/idea0002-hardware-spec.md).
- [ClasSICK integration](docs/classick-integration.md) covers boot and
  device checks for replacement firmware and operating system development.
- [Project direction](docs/project-direction.md) and the [engineering log](docs/idea0002-progress.md)
  track current work, test evidence and remaining gaps.

## Local process API

The [CLI reference](docs/cli-reference.md#local-process-api) preserves the
profile commands, observation formats, timing boundaries and fault behavior.

### Device trace

See [device tracing](docs/cli-reference.md#device-trace) and
[human test sessions](docs/human-testing.md) for input and replay details.

## Third-party code

[Moira](third_party/moira/UPSTREAM.md) supplies the 68000 core under MIT.
[MAME's i286/i86 core](third_party/mame-i286/README.md) supplies the
80286 core under BSD-3-Clause. The optional [Agnes reference](third_party/agnes/LICENSE)
is test-only. Linux dashboard captures draw their text with
[outlines of Selawik and Cascadia Mono](third_party/panel-fonts/README.md)
under the SIL Open Font License 1.1. The guest-only build excludes Agnes and
the standalone host Quake test programs. See the [floppy](docs/mac-floppy.md),
[keyboard](docs/mac-keyboard.md) and [RTC](docs/mac-rtc.md) references for
Macintosh device provenance. BootHush ships separately from ClasSICK firmware.
