# BootHush profiles and command reference

[Start here](../README.md) for a first build. See the [machine format](machines.md) for custom boards.

## Profiles

The [EGA guide](ega.md) includes an original diagnostic-font generator for
readable 286 installer/error captures without a firmware font.

ClasSICK developers can start with the [headless integration guide](classick-integration.md) for the current Mac and 286 interfaces, runnable examples, and limitations. Read the local checkout to discover changes committed there.

The [x64 enablement notes](classick-x64.md) describe the headless ClasSICK UEFI goal and current development tools. **A complete x86-64 CPU, UEFI firmware, and x64 guest boot are not yet implemented.**

The experimental [NES target](nes.md) runs supported NROM and NES 2.0 mapper-2/submapper-1 cartridges headlessly, with NTSC/PAL timing models, independent scheduled input for both controllers, cycle-aligned input and memory observations, and approximate PPU and audio capture. CPU, graphics, audio and cartridge compatibility remain incomplete.

The [machine format](machines.md) adds runtime selection and two host APIs. The **IDEA-0002 custom board subsystem** resolves, validates, locks, and headlessly executes file-defined multi-chip virtual consoles via `--board-resolve`, `--board-validate`, and `--machine custom`. See the [hardware specification](idea0002-hardware-spec.md), [operator guide](idea0002-operator-guide.md), [Quake port guide](idea0002-quake-port.md), and [current progress handoff](idea0002-progress.md).

The custom board scheduler compares exact clock fractions and reuses comparisons between processors that have not advanced. The [scheduler regression test](idea0002-operator-guide.md#guest-only-regression) checks dispatch order against a full scan, including ties and reset holds.

The [capture guide](headless-capture.md) describes bounded, indexed NES and Mac frame series. The NES profile provides a filtered execution witness, while the Mac profile has opt-in [keyboard](mac-keyboard.md) fault injection and keyboard and display witnesses. The small [scenario comparison helper](scenario-comparison.md) compares explicitly mapped captured values and guest times.

Other Windows applications can embed that same core using the experimental [NES C library and API](nes-api.md). The build installs a DLL, C header and CMake package; an independent consumer example is included.

`--map-x64-media DISK --load-base ADDRESS` additionally extracts the EFI file from the validated disk and constructs a relocated PE32+ image in host memory for inspection. It does not execute a guest.

`--probe-x64-software DISK --steps N` interprets a small, explicitly documented set of x64 instructions from the disk's EFI entry point without a hypervisor. This experimental probe provides only a synthetic stack and zeroed registers, not a valid UEFI context; it is not a boot. Unsupported instructions and memory faults stop visibly. See the [x64 notes](classick-x64.md) for the exact limits and exit statuses.

An opt-in PS/2 auxiliary-device model has independent tests for ClasSICK's mouse startup and packet routing. It is not connected to a guest profile yet; see [PS/2 auxiliary model](ps2-auxiliary.md).

An independent x64 boot-services state model tests page allocation and stale memory-map keys, but is not yet connected to guest firmware or execution.

`--x64-capability` reports a Windows Hypervisor Platform availability query without creating a virtual machine or executing a guest. It does not establish that a usable backend exists in BootHush.

| Profile | Supported test path |
| --- | --- |
| `mac128k` | Motorola 68000, 128 KiB RAM, 64 KiB ROM, Macintosh reset overlay, 512 × 342 monochrome framebuffer, VIA/SCC mouse and keyboard input, serial RTC/PRAM, and single-sided 400 KiB IWM floppy media, protected by default with opt-in private sector writes. Verified with ClasSICK replacement ROMs and an original 68000 floppy boot fixture. |
| `pc286` | 6 MHz Intel 80286 and 640 KiB conventional RAM, targeting the IBM PC/AT 5170 with 640 × 350 planar EGA, a 1.2 MB floppy protected by default with opt-in built-in BIOS writes, and a 20 MB hard disk. Includes keyboard input, PIC/PIT/RTC, floppy DMA reads, fixed-disk PIO, and POST capture. Verified with original test ROMs and boot media. |

Macintosh System 1 and factory IBM BIOS compatibility require separate verification with the intended ROMs and media. Macintosh flux-level writes, serial communications and sound remain open. See the [PC/AT boot profile](pc-at.md) and [EGA profile](ega.md) for device behavior and limits. Keep proprietary ROMs and test media outside the public repository.

On the original `mac128k` profile, the guest can address its 128 KiB of RAM
throughout the first four MiB after the startup overlay clears.
See the [Macintosh RAM address map](mac128k-ram.md) for overlay addresses,
physical inspection offsets and executable qualification.

## Headless custom-board checks

Use `--machine custom --board FILE --images FILE --ticks N --timeout-ms N`.
Set `--until-us N` for a common guest deadline across runs. The
[operator guide](idea0002-operator-guide.md#custom-machine-evidence)
explains the stop reasons and capture timing.

| Option | Effect |
| --- | --- |
| `--warp-idle` | Accelerate declared polling loops. Check `warp.enabled`, `warp.jumps` and `warp.cycles` in the run report. |
| `--idle-labels FILE` | Load only the polling ranges from a dashboard labels file. |
| `--idle-range CPU:BEGIN:END` | Specify a half-open instruction address range. Repeat for different active CPU IDs. |
| `--skip-audio`, `--skip-video`, `--skip-media` | Suppress audio work, defer paired video composition, or request both. The report records `warp.skip_audio` and `warp.skip_video`. |
| `--single-steps` | Dispatch every instruction by itself. The result is the same and the run is slower. See the [operator guide](idea0002-operator-guide.md#checking-scheduling-and-video-optimizations). |
| `--video-rgb FILE` | Write consecutive headerless RGB24 samples at the board's output dimensions. Defaults to 60 Hz. |
| `--video-rgb-256` | Resample the `--video-rgb` stream to 256 × 224 using the comparison mapping. |
| `--video-from-us N` | Leave out all video samples before that guest time. See [late scenes](board-activity.md#live-and-headless-use). |
| `--compare-snes DIR` | Compare timed samples against `DIR/frames.rgb` during the run. Requires 60 Hz. |
| `--snes-range SPEC` | Compare one named frame range. Repeat for multiple segments. |
| `--snes-audio` | Compare the mixed audio against `DIR/audio.pcm`. Leave audio enabled. |
| `--snes-report FILE` | Save a separate copy of the run's `snes_comparison` object. |
| `--snes-diff-dir DIR` | Write a `768 × 224` side-by-side BMP (`[SNES \| PORT \| 4× diff]`) for each segment's worst frame and record `worst_diff_bmp`. |

Supply an active [idle profile](idle-profile.md#accelerating-polling-loops)
to enable warp. Use these controls for headless tests. A timed capture
or comparison still needs the sampled pictures even with `--skip-video`.
`--video-fps` can be used with `--evidence`, `--video-rgb` or
`--compare-snes`. Use new output paths and keep private captures outside Git.

### Live source and port

Use [dual_playthrough](machine-sdk.md#dual-playthrough) for two concurrent,
headless programs. The source adapter supplies the reference frames. The
custom board executes its own guest instructions and controller script.
Both run as fast as the host and the slower participant permit. The adapter
belongs with the source platform or game. BootHush does not execute arbitrary
commands from a cartridge, JSON suite or board definition.

For a binary-safe shell on Linux, a one-second run has this shape.

~~~sh
source-adapter --frames 60 | boothush --machine custom --board board.bhm \
  --images images.json --ticks 50000000 --until-us 1001000 --timeout-ms 30000 \
  --compare-snes - --snes-range first:0:0:60 --snes-audio --capture-seconds 2
~~~

Use the SDK on Windows to avoid text conversion by the shell and on either
host to check both exit codes under a shared timeout. Each source packet
contains **172,032** bytes of packed RGB24 at 256 by 224 followed by
**2,940** bytes of stereo S16LE PCM (735 pairs at 44.1 kHz). Include the
PCM block even when audio comparison is disabled. The first packet is
frame zero. Supply exactly `floor((60 * until_us - 1) / 1000000)` frames
and close the stream. The reader rejects missing, partial or extra data.
The producer must send diagnostics on stderr. Use separate translated
controller schedules for each machine and start at the same scene.

- `--snes-stride N` compares frames 0, N, 2N and so on from the full
  timeline. Configure the same sample interval on the producer. Both guests
  still execute the intervening frames. For N greater than one use
  `--skip-audio` and omit `--snes-audio`. `frames_compared` counts actual
  samples. Requested ranges always use the original frame numbers.
- Live ranges require equal offsets, no alternate directory and at least
  one sampled frame. With no explicit ranges the comparator covers the
  entire timeline. Overlapping ranges can share the same pixel calculations.
  Offline captures still allow arbitrary offsets.
- `--snes-audio --capture-seconds N` sets the mix buffer without writing
  frames or WAVs. Allow room for the entire comparison, up to 240 seconds.
  The live run rejects incomplete audio. For longer video checks, disable
  audio. `--snes-report` writes just the measurements.
- The pipe excludes battery files, evidence directories, raw RGB outputs
  and parallel suite cases. One comparison worker consumes an ordered queue
  of up to eight port images. The scheduler pauses when this queue fills.
  On Windows the reader uses a private high-resolution timer when the
  pipe is empty, so a coarse system timer does not pace the emulation.
  Unaligned scenes need a different input schedule or an offline comparison.
- Each segment identifies the first different port frame when present and
  the worst source and port frames by mean absolute channel error. Ties
  retain the earliest frame. `status: ok` means the measurements completed.
  Set acceptance thresholds in the game test and inspect local differences
  even when aggregate image agreement is high.

### SNES dump inspection and comparison

The standalone commands read existing captures. They require no machine
file or ROM. For a reference directory named `ref` and a raw 320 × 240
recording named `port.rgb`, run the following in a private work directory.

```sh
boothush --inspect-snes ref --hash --report inspection.json
boothush --compare-snes ref --port-frames port.rgb --port-width 320 --port-height 240 --snes-range intro:0:2:60 --report comparison.json
```

`--inspect-snes` returns `boothush.snes_dump_report.v1`. Supply a nonempty
`frames.rgb` with 172,032 bytes per frame, 256 × 224 packed RGB24 in row
order. Inspect nonblack runs with exclusive end indices, distinct peak
levels and the largest change in frame mean. Optional `audio.pcm` contains
44,100 stereo signed 16-bit little-endian sample pairs per second.
Optional trace files include `cgram.bin`, `oam.bin`, `windows.bin`,
`fixed.bin`, `bg1x.bin` through `bg4y.bin`, `log.csv` and `color.csv`.
Check the binary traces' `aligned` fields. `--hash` adds binary stream hashes.

The standalone comparator defaults to a 256 × 224 port stream. Both
comparison modes accept `--snes-range NAME:PORT_FIRST:SNES_FIRST:COUNT[@DIR]`.
Use unique names, zero-based decimal indices and positive counts. The example
pairs port frames 0–59 with reference frames 2–61. An optional directory
after `@` selects another video reference for just that segment. Omit all
ranges to compare from zero under the name `full`. A live sample at
index zero corresponds to the first timed capture, about 16.67 ms into
the run. Set the guest deadline **past** the last requested sample.

Read `segments[NAME]` in `boothush.snes_comparison.v1`. Check
`frames_compared` against `requested_frames` before evaluating the measurements.
For each reference pixel `(x,y)`, the comparator samples the port at
`(ceil(x*width/256), ceil(y*height/224))`, clamped to the image edges.
`pixel_fraction_exact` requires all three channels to match.
`pixel_fraction_after_3bit_quantization` first maps each channel `v` to
`floor((7*v+127)/255)`. Other fields report mean absolute and maximum
channel errors, PSNR in dB (99 for zero error), distinct per-frame peak
levels and the largest change between consecutive unweighted RGB means.
Successful execution imposes no similarity threshold.

For standalone audio analysis add `--port-wav MIX.wav` with a 44.1 kHz
16-bit PCM mono or stereo WAV using the standard 44-byte header.
`--snes-audio-first N` and `--snes-audio-count N` select a common audio
interval starting at frame N or spanning N frames, respectively. Defaults
use the common prefix. Both modes compare against the default directory
independently of video offsets. Each envelope value is the RMS of 735
mono samples after averaging stereo channels. Check `audio.frames` and
`audio.envelope_correlation`. Pearson correlation is reported as zero
for a constant envelope or fewer than two values.

### Parallel verification

Run `boothush --verify-suite suite.json [--jobs N] [--filter SUBSTR] [--exclude SUBSTR] [--repeat N] [--fail-fast] [--list] [--report FILE] [--junit FILE]` with a trusted JSON
file. The following case uses the files from the
[ship example](machine-player.md#try-the-example) and the repository root
as its working directory.

```json
{
  "schema_version": "boothush.verify_suite.v1",
  "jobs": 2,
  "cases": [
    {
      "name": "ship",
      "argv": ["--board", "out/player/player.bhm", "--images", "out/player/images.json",
               "--input", "out/player/buttons.json", "--ticks", "1000000",
               "--until-us", "650000", "--timeout-ms", "10000"],
      "expect": {"status": "guest_time_limit", "video": {"published_frames": 7}},
      "exit_code": 0
    }
  ]
}
```

Give each case a unique name, bounded custom-board `argv` and at least
`expect.status`. Omit the executable. `--machine custom` is implicit.
Use paths relative to the invoking process or absolute paths. Keep cases
independent. Window, controller, battery and file output options are
excluded. Objects match the listed fields recursively. An expected object
whose keys all start with `$` acts as a predicate matcher supporting
numeric bounds (`$gte`, `$lte`, `$gt`, `$lt`, `$between`, `$approx`), inequality (`$ne`),
string checks (`$contains`, `$prefix`, `$suffix`), length (`$len`),
and set membership (`$in`). Arrays
must match in length and order, and scalars exactly. `exit_code` defaults to zero.

Use 1–1,024 cases and 1–512 argument strings per case. `--jobs` overrides
the file's `jobs` (1–32). `--filter SUBSTR` runs only cases whose `name`
contains `SUBSTR`; `--exclude SUBSTR` omits cases whose `name` contains
`SUBSTR`. `--repeat N` (1–16) runs every selected case `N` times
and fails if any repeat produces a different exit code or canonical
manifest (`deterministic: true/false`). `--fail-fast` stops launching queued cases after the
first failure (reporting unstarted cases as `skipped`). `--list` prints
matched case names (`boothush.verify_list.v1`) without running them.
`--report FILE` writes the canonical report JSON (including `summary` with
`min_ms`, `median_ms`, `max_ms`, `slowest_case` and parallel `speedup`) and `--junit FILE`
writes a standard JUnit XML test report to a new file.

Both live and standalone SNES comparisons also report `p95_frame_mae`,
`p99_frame_mae` and signed `mean_channel_bias_rgb` (`[dr, dg, db]`) per segment,
accept `--min-psnr DB`, `--max-mae VAL` and `--min-audio-corr R` to enforce
native parity gates (returning exit code 1 with `thresholds.failures` on
regression), and accept `--snes-csv FILE`
to stream per-frame metrics (`segment,port_frame,snes_frame,mae,psnr_db,exact_frac,q3_frac,max_channel_err,port_peak,snes_peak`)
to a new CSV file without rewriting raw video. By default at most four workers run concurrently,
limited by available host threads and case count. Each worker needs memory
for its own board. `boothush.verify_report.v1` includes `passed` and
`failed` counts, elapsed milliseconds and per-case status, exit code,
time and errors. Exit 0 means all assertions passed, 1 means a case failed,
and 2 signals invalid suite input.

## Build and test

Use CMake 3.21 or later with a Windows C11/C++20 toolchain. Install or select Python 3 for tests. The current Windows build was verified with LLVM-MinGW and Ninja. From the source checkout with the tools on PATH:

```powershell
$build = 'out/windows'
cmake -S . -B $build -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
cmake --build $build
ctest --test-dir $build --output-on-failure
```

A headless native Linux build (GCC and GNU Make, no CMake, no Wine) is described in [Linux build](linux-build.md).

Choose a writable build directory. To build the executable without Python, add `-DBUILD_TESTING=OFF` when configuring. Default tests generate their own ROMs and disk images.

For the current Mac/286 development scope, the [active-profile twin build](active-profile-build-20261115.md) rebuilds those components and NES while retaining the identified prebuilt x64 media dependency. It is an engineering build, not a source-complete distribution build.

The PC/AT model can inject a persistent or one-shot hard-disk read failure for bounded recovery tests; see the [PC/AT guide](pc-at.md) for selection, status and limits.

- Set `BOOTHUSH_CLASSICK_ROM` to the local 64 KiB startup fixture with SHA-256 `be506ad6e41d06ebcfe11678a4f6a64ba560920b16efa7fef884794f51690005` to verify the original ROM’s diagnostic words and framebuffer checksum.
- Set `BOOTHUSH_CLASSICK_WINDOW_ROM` and `BOOTHUSH_CLASSICK_WINDOW_ROM_SHA256` for the short-collect invert-3 ClasSICK ROM with the CS09 and MWP1 v2 diagnostics. This exercises a scheduled press, release and four quadrature transitions, then checks guest motion and loss counters.
- Set `BOOTHUSH_CLASSICK_LIVE_ROM` to the 2026-11-12 anchored ClasSICK candidate with SHA-256 `faf37c6f96f8eb2ee6cf7a1e58a8b1b9538055d2fc89493c7419eeea816f6c8c`. The native mouse integration test sends messages to an invisible BootHush window and verifies the four corners, two title-bar drags, release, and a content click against the ROM's RAM diagnostics and framebuffer.
- Set `BOOTHUSH_FREEDOS_FLOPPY` to `120m/x86BOOT.img` from the [official FreeDOS 1.4 Floppy Edition](https://www.freedos.org/download/). The test verifies the boot image SHA-256, selects a language with a scheduled Enter, and checks the installer prompt.
- Set both `BOOTHUSH_CLASSICK_X64_DISK` and `BOOTHUSH_CLASSICK_X64_EFI` to enable the optional pinned ClasSICK x64 media inspection test. It validates and compares the media without running it.
- Set `BOOTHUSH_STB_UNROM` to the user-supplied, hash-pinned Super Tilt Bro beta ROM to exercise cycle-aligned controller and multi-frame capture scenarios. Its source revision is unknown; no ROM is distributed here.
- Set `BOOTHUSH_STB_MAC_PROBE` to the independently generated port controls ROM (SHA-256 `31b2666be66ac7a02d576998cb9b46aec3a91245d16679877d593748fd581fc6`) to verify keyboard delivery and VBL-indexed capture against the port's probe.
- Set `BOOTHUSH_CLASSICK_KEYBOARD_ROM` to the ClasSICK keyboard candidate (SHA-256 `b3a50ad806b589fdc02a4de579e6d72700c9107fb273d9ca73026320bebed807`) to run the guest's timeout and malformed-reply fault tests.

## Local process API

Run `boothush.exe` directly from an existing terminal. When a controller launches a child with redirected streams, use Windows `CREATE_NO_WINDOW`. Python’s `subprocess.run` accepts it as `creationflags=subprocess.CREATE_NO_WINDOW`.

```powershell
& "$build\boothush.exe" --machine mac128k --rom $rom --cycles 80000000 --timeout-ms 10000 --until 0xb08:4:1 --inspect 0xb00:28
& "$build\boothush.exe" --machine pc286 --floppy $installer --hard-disk $blankDisk --disk-out $newDisk --cycles 4000000 --timeout-ms 10000
```

Select one `--machine`. Macintosh requires a ROM and accepts a floppy. The PC accepts a system ROM with optional media, or uses built-in firmware to boot supplied media with floppy first. Both `--cycles` (1-20,000,000,000 emulated CPU cycles) and `--timeout-ms` (1-3,600,000 wall milliseconds for guest execution) are required. Cycle counts can cross the cap by the cost of one CPU step. Image loading and requested capture occur outside the guest execution timer. A process supervisor can also impose an end-to-end timeout. `--help` lists options and `--version` reports build date and time. Use `Get-FileHash` on the executable to identify exact binary bytes.

The larger run budget applies to native `mac128k` and `pc286` only; NES retains its instruction-step interface. Scheduled input offsets and `--until-pc-after` still use unsigned 32-bit values. Explicit witness ranges, capture cycles and video start retain their existing limits. Default mouse and PC witness ends follow the full run budget; default keyboard and display witness ends remain 4,000,000,000. See the [long-cycle qualification](long-cycle-budgets-20261118.md) for the exact build and demonstrated scope.

| Option | Behavior |
| --- | --- |
| `--rom PATH` | Read a 65,536-byte system ROM. PC mode maps it at the low and high BIOS ranges used during reset. |
| `--floppy PATH` | Mount read-only media. Macintosh accepts a raw 409,600-byte image or 400 KiB Disk Copy 4.2. PC accepts a raw 1,228,800-byte image. PC built-in firmware checks the boot signature and loads the selected sector at `0000:7C00`. |
| `--floppy-out NEW_PATH` | Explicitly enable private-copy floppy writes and create a snapshot only after successful execution and requested observations. The source is never edited and an existing destination is refused before execution. Mac preserves the raw/DC42 container, metadata and representable tags; PC supports built-in INT 13h writes only. See the [write qualification](floppy-writes-20261118.md). |
| `--mac-floppy-state 1` | Mac only. Add a side-effect-free stopped IWM snapshot and activity counters to JSON, labeled `modeled_iwm`. Includes no disk bytes or boot-success claim; see [floppy observations](mac-floppy.md#stopped-drive-observations). |
| `--mac-floppy-bad-checksum TRACK:SECTOR` | Mac with floppy only. Inject a persistent synthetic GCR data-checksum error for one zero-based track/sector, preserving the source image. Reports the selection and altered returned nibbles; see [checksum failures](mac-floppy.md#synthetic-sector-checksum-failures). |
| `--mac-floppy-bad-checksum-once TRACK:SECTOR` | Alter the first matching checksum nibble returned to the Mac guest so it can retry and read a healthy sector during the same boot. |
| `--until-mac-ram-steps START:LENGTH:COUNT` | Stop after matching CPU steps begin in mapped low RAM and return. Reports numeric PCs and counts. See [Mac low-RAM step counts](pc-stop-cycle.md#mac-low-ram-step-counts). |
| `--boot-drive hard-disk\|floppy` | Choose which attached drive supplies the pc286 built-in firmware boot sector. Both drives remain available to the guest. |
| `--fail-floppy-read C:H:S` | PC built-in firmware test only: fail each valid floppy INT 13h read starting at the specified cylinder, head and sector. Requires `--floppy`, and cannot be used with `--rom`. Reports the selection and injection count in JSON. See [PC/AT](pc-at.md). |
| `--fail-hard-disk-read C:H:S` | PC built-in firmware test only: fail each valid hard-disk INT 13h read starting at the specified cylinder, head and sector. Requires `--hard-disk`, and cannot be used with `--rom`. Reports the selection and injection count in JSON. See [PC/AT](pc-at.md). |
| `--fail-hard-disk-write C:H:S` | PC built-in firmware test only: fail each valid hard-disk INT 13h write starting at the specified cylinder, head and sector. Requires `--hard-disk`, and cannot be used with `--rom`. Reports the selection and injection count in JSON. See [PC/AT](pc-at.md). |
| `--hard-disk PATH` | PC only. Mount a raw 21,411,840-byte IBM type 2 disk (615 cylinders, 4 heads, 17 sectors). Guest writes go to the private in-memory copy. |
| `--disk-out PATH` | PC only. Save the resulting hard disk to a new raw image after a successful run. Use that output as `--hard-disk` to boot it on a subsequent run. |
| `--ega-rom PATH` | PC only, with a system ROM. Map a valid EGA option ROM at `0xC0000`. |
| `--until ADDRESS:WIDTH:VALUE` | Stop when 1, 2 or 4 physical memory bytes equal the value in guest byte order. |
| `--until-pc ADDRESS` | Stop at a 24-bit physical instruction address. |
| `--until-pc-after CYCLE` | With `--until-pc` or `--until-pc-sequence`, ignore earlier boundaries and begin matching at or after this absolute guest cycle. Mac/286 only; see [qualified PC stops](pc-stop-cycle.md). |
| `--until-pc-visits N` | Stop on the Nth qualifying visit to the selected PC on Mac or 286. The result includes the count and first and last matching cycles. [PC visit counting](pc-stop-cycle.md#count-visits-to-a-known-pc). |
| `--until-pc-sequence A:B:C` | Observe 1–32 PCs in order within one Mac/286 run; stop at the last and report matched cycles, or partial progress on failure. Supports `--until-pc-after`. [Ordered PC observations](pc-stop-cycle.md#observe-pcs-in-order). |
| `--until-post BYTE` | PC only. Stop when the guest writes the value to I/O port `0x80`. |
| `--inspect ADDRESS:LENGTH` | Inspect physical memory at stop, without device side effects. Repeat up to 16 times, each 1–4,096 bytes, with at most 16,384 bytes total. Overlaps and duplicates are returned in request order. One range keeps the existing `memory` object. Multiple ranges use `memory_ranges`, an array of `{address, bytes}` objects. |
| `--frame PATH` | Write a new image at stop. Macintosh emits binary PBM and PC emits binary RGB PPM. Existing files are protected. |
| `--video PATH` | Record guest framebuffer samples headlessly as an uncompressed Y4M file. See [headless capture](headless-capture.md) for GIF, MP4 and PNG conversion. |
| `--video-fps N` | Video sampling rate in guest time, 1–60 frames per second; default 10. |
| `--video-frames N` | Bound the recording to 1–3,600 frames; default 300. Guest execution continues after the cap. |
| `--video-start CYCLE` | Start sampling at an absolute guest cycle, default zero. Useful for skipping boot. |
| `--mouse-button CYCLE:STATE` | Macintosh only. Schedule button state `1` pressed or `0` released. |
| `--mouse-phase CYCLE:X:Y` | Macintosh only. Set raw two-bit quadrature phases. Bit 0 drives SCC DCD and bit 1 drives VIA PB4/PB5. Default phases are `2:2`. |
| `--mouse-motion CYCLE:DX:DY` | Macintosh only. Queue signed pixel deltas through the same paced quadrature bridge used for live input. Positive X is right and positive Y is down. Scheduled buttons join the same queue. |
| `--window-mouse CYCLE:X:Y:ACTION` | Macintosh only. Deliver a logical mouse event to an invisible owned window at a guest cycle. Actions are 0 for unpressed movement, 1 for primary press, 2 for held movement, and 3 for release. X is 0–511 and Y is 0–341. Events must be in cycle order. |
| `--live SCALE` | Open an opt-in native window at integer scale 1–4: Mac mouse and keyboard (7.8336 MHz), or 286 keyboard and EGA display (6 MHz). See [human testing](human-testing.md) for supported keys and evidence. |
| `--live-key-log PATH` | With `--live`, save accepted keyboard transitions and guest cycles to a new `BHLIVEKEY1` file. This is not a human-verification claim. |
| `--live-mouse relative` | Mac live mode only: click to capture foreground raw relative motion; F12 releases. Travel continues when the host pointer reaches the viewport boundary. `window` retains the default legacy coordinate path. |
| `--live-mouse relative-free` | Explicit unconfined relative input. The host cursor stays visible and free; no cursor confinement permission is needed. Click inside to start, F12 to stop. |
| `--live-mouse-gain PERCENT` | Relative modes only, 25-800 (default 100). Linear sensitivity before display-scale conversion. F9 halves it and F10 doubles it; the title shows the current value. |
| `--mouse-record PATH` | With `--live`, `--window-mouse`, or `--mouse-motion`, write the accepted mouse samples and their guest cycles to a new trace file. |
| `--mouse-replay PATH` | Macintosh only. Replay a recorded trace headlessly with its saved mouse timing and polarity. The recorded end cycle caps the replay. |
| `--mouse-witness PATH` | Macintosh only. Write a device trace with applied mouse pins, SCC/VIA accesses, and IRQ changes to a new file. Works with live, replay, raw phases, or no input. |
| `--mouse-witness-range FIRST:LAST` | With `--mouse-witness`, capture only the inclusive guest cycle range. The default is cycle zero through the requested cycle limit. |
| `--mouse-witness-detail 1` | With `--mouse-witness`, select the extended `BHMACMOUSE2` format with input, guard, CPU interrupt acceptance, PC context and queue information. See [correlated mouse witness](mac-mouse-witness.md). The original format remains the default. |
| `--mouse-witness-memory ADDRESS:LENGTH` | With the detailed Mac witness, add guest RAM writes overlapping the selected physical RAM offsets. This selects the `BHMACMOUSE3` format; filtered bytes, bus width, coverage and drop counts are documented in the [witness guide](mac-mouse-witness.md). |
| `--input-after ADDRESS:WIDTH:VALUE` | Start a scheduled-input timeline when this physical-memory condition first matches. Scheduled cycle numbers become offsets from the first matching instruction boundary. Zero-offset events are applied at that boundary. Requires scheduled input and works headlessly with direct input or window messages. |
| `--pc-witness PATH` | PC only. Save a bounded 286 execution witness to a new file. |
| `--fail-hard-disk-read-at C:H:S:N` | PC built-in firmware only. Fail exactly the positive Nth valid read starting at the selected CHS; see [PC/AT](pc-at.md). |
| `--fail-hard-disk-write-at C:H:S:N` | PC built-in firmware only. Fail exactly the positive Nth valid write starting at the selected CHS; see [PC/AT](pc-at.md). |
| `--fail-hard-disk-reset-at N` | PC built-in firmware only. Fail exactly the positive Nth valid fixed-disk reset; see [PC/AT](pc-at.md). |
| `--pc-witness-memory ADDRESS:LENGTH` | With `--pc-witness`, record byte bus reads and writes within the specified physical range. |
| `--pc-witness-io PORT:LENGTH` | With `--pc-witness`, record bus input and output within the specified port range. |
| `--pc-witness-cycles FIRST:LAST` | With `--pc-witness`, restrict recorded events to these inclusive cycle boundaries. |
| `--ega-font PATH` | PC only. Supply 3,584 bytes of caller-owned glyphs to enable the 80×25 EGA text snapshot described in [EGA diagnostics](ega.md). |
| `--mouse-edge-cycles N` | With `--live` or `--mouse-motion`, set the minimum interval between quadrature transitions in guest cycles. The default is 8,192. |
| `--mouse-dcd-invert MASK` | With `--live` or `--mouse-motion`, flip direction for bit 0 (X) and bit 1 (Y). The default is `0`. The anchored ClasSICK candidate uses `3`. |
| `--mouse-vbl-guard N` | With `--live` or `--mouse-motion`, leave `N` guest cycles on either side of each vertical blank before applying a transition. The default is 4,096. Use `0` to exercise unrestricted VBL timing. |
| `--key CYCLE:CODE:STATE` | Macintosh only. Queue an M0110 scan position `0x00`–`0x39`, with `1` pressed and `0` released. |
| `--scancode CYCLE:BYTE` | PC only. Queue one raw keyboard Set 2 byte. For a release, schedule `0xF0` and then the key byte. |
| `--cancel-event NAME` | Open an existing Windows event by name. Signalling it stops a run cooperatively. Ctrl+C or Ctrl+Break can also stop a run in an attached console. |

Use one stop condition at most. Numbers accept decimal or `0x` hex. The runner checks conditions at Macintosh instruction boundaries and PC CPU step boundaries, including x86 prefix steps and REP iterations. Physical memory diagnostics cover the Macintosh’s 128 KiB RAM or the PC’s conventional RAM and EGA aperture below `0xC0000`. Supply up to 1,024 input events in cycle order. They take effect at the first CPU boundary at or after the requested cycle.

The JSON includes `status`, `cycles`, and physical `pc`. Macintosh adds `vbl`. PC adds `cs`, `ip`, `halted`, and the last POST byte and exception vector when available. Optional `memory` contains the physical address and hexadecimal bytes. A bus fault reports its operation and address.

Mac-only `--mac-cpu-state 1` adds stopped D0-D7, A0-A7, PC and SR values
without stepping or reading the guest bus. A7 is the active stack pointer.
The default result is unchanged. See [register observations](mac-cpu-state.md)
for the JSON layout, native call/interrupt checks and scope limits.

Mac-only `--mac-exception-vector 1` adds a synchronous exception count, the
last vector delivered, and the vector delivered at the stopped boundary.
A direct jump to a shared exception handler leaves the boundary vector null.
See [exception observations](mac-cpu-state.md#exception-vector-at-a-stop).

To investigate a transfer into a known Mac PC, add
`--mac-transfer-origin START_CYCLE` to its PC stop. The result identifies
the last CPU step's control-flow class and recent data-read addresses.
Add `--mac-transfer-writes 1` to see which addresses the CPU wrote in the same interval.
Use `--mac-transfer-memory ADDRESS:LENGTH` to keep accesses overlapping one literal bus range.
See [Mac transfer observations](mac-cpu-state.md#reads-leading-to-a-pc-stop).

PC runs with scheduled scancodes also report `pc_keyboard_input` counts for
scheduled, accepted, rejected and pending bytes. Acceptance is into the model,
not evidence of guest consumption. See the [PC/AT guide](pc-at.md) for
rejection and early-stop behavior.

`--convert-capture INPUT --output OUTPUT` converts a headless capture to GIF, MP4 or PNG using the FFmpeg bundled next to the executable. See [headless capture](headless-capture.md) for bundle assembly and exact examples.

When video is requested, `video` in the result reports frame count, dimensions, sampling rate, actual last sampled cycle and whether a frame was omitted after the limit. The [capture guide](headless-capture.md) explains timing and output size.

| Exit code | Result |
| --- | --- |
| 0 | `condition_met`, or `cycle_limit` / live `closed` / PC `halted` with no condition requested |
| 1 | `timeout`, `cancelled`, `machine_fault`, `input_overflow`, `input_error`, or an exit before a requested condition |
| 2 | `error` in the request, image handling, or diagnostics |

If a readiness condition has not matched when the cycle limit is reached, status is `readiness_not_reached` and exit code is 1. Timeout and cancellation retain their usual statuses. With `--input-after`, `input_schedule` reports whether readiness was observed, the boundary cycle when available, the number scheduled, and the number accepted. `mouse.steps` and `mouse.pending` report delivered and pending transitions. A stop condition is evaluated independently and may stop a run before all scheduled work is accepted. `--mouse-record` supports direct relative motion as well as window input, recording absolute accepted cycles for replay. Reproduce separately scheduled keyboard input during replay. Readiness reads and all inspections are side-effect-free.

When scancodes are scheduled, the result also reports the controller output
queue at stop independently of `--pc-witness`; see [PC/AT keyboard accounting](pc-at.md).

The 286 witness begins with `BHPC286W1 STOP COUNT DROPPED` and a column header. Each row gives cycle, CS, IP, physical PC, kind, address, value and width. `step` marks a CPU step, including prefixes and REP iterations. Filtered `read`/`write` are byte bus accesses, `in`/`out` are port operations, `irq` is an acknowledged hardware interrupt vector, and `exception` is a change in the CPU's last-exception value. Repeated identical exceptions may therefore be omitted. Software interrupt instructions and firmware-shim memory operations are not separately traced. Accesses within a CPU step share the step's starting cycle and instruction location. A maximum of 65,536 events is retained and further events are counted in `DROPPED`. A cycle filter is recommended for long runs. This is emulator execution evidence, and does not establish physical-hardware timing.

## Human testing and live Mac mouse tests

Use [scripts/run_human_session.py](../scripts/run_human_session.py) for a bounded Mac or 286 session with input logs, a final screenshot, optional video, image hashes, and a human observation template. `--prepare-only` writes a hash-checked `launch.ps1` without opening a window. The [human testing guide](human-testing.md) documents both profiles, controls, limits, and qualification evidence.

For the exact local ClasSICK 0.97 fixture, automated pass criteria, and diagnostic addresses, see the [ClasSICK 0.97 Mac mouse runbook](classick-097-mouse.md).

For the anchored ClasSICK candidate, run this from a terminal with `$rom` set to your local ROM and `$trace` set to a new file path.

```powershell
& "$build\boothush.exe" --machine mac128k --rom $rom --live 2 --mouse-dcd-invert 3 --cycles 440000000 --timeout-ms 60000 --mouse-record $trace --inspect 0xb00:1024
& "$build\boothush.exe" --machine mac128k --rom $rom --mouse-replay $trace --cycles 440000000 --timeout-ms 60000 --inspect 0xb00:1024
```

Activate the BootHush window and wait for the ROM desktop. The first click on the inactive viewport activates it. Move the guest pointer using relative motion and use the displayed guest pointer to aim. Entering the viewport anchors motion at the current host position. A held primary button captures movement through release, with coordinates clamped at the viewport edges. Let the pointer finish moving before closing if the trace should include the whole action. The JSON `mouse` fields report accepted `samples`, delivered `steps`, and `pending` transitions at stop.

The text trace starts with `BHMOUSE1 EDGE_CYCLES DCD_INVERT STOP_CYCLE VBL_GUARD`. Each following line stores `CYCLE DX DY BUTTON`, with `0` for unchanged, `1` for release, and `2` for press. Reuse the same ROM, media, and any scheduled `--key` events when replaying. The run limits still apply. `--inspect` can read the ClasSICK ROM's `MWP1` state, `MLC1` loss counters, `MMD1` omissions, and `MCM1` coalescing counter. `--mouse-phase` remains available for exact pin-level experiments.

`--window-mouse` runs the normal window message handler with an invisible owned window and labels its JSON result `input_source: injected_window_messages`. This is independent of the Windows primary-button setting and uses no global mouse injection. Direct `--mouse-motion` and `--mouse-button` events are scheduled emulator input. Automated interaction with a visible `--live` window uses Windows' actual input path. A person operating a physical mouse is a separate observation. The visible window remains an explicit opt-in. Start a controller with `CREATE_NO_WINDOW` to prevent a console window, too.

The live clock is paced to 7,833,600 guest cycles per second. For a longer bounded run use, for example, `--cycles 4000000000 --timeout-ms 600000`, which allows roughly 8.5 minutes before the cycle cap. Close the window or signal `--cancel-event` to stop earlier. The original 60-second timeout remains available by requesting `--timeout-ms 60000`.

The 8,192-cycle edge spacing and ±4,096-cycle VBL guard were chosen empirically for reliable delivery to the tested ClasSICK ROM. They are input pacing controls, with no physical mouse timing measurements behind them. A zero guard and shorter edge spacing are available to expose guest timing sensitivity. The model produces Gray-code phases 0, 1, 3, 2 and uses phase bit 0 as SCC DCD and bit 1 as VIA input. It latches the first enabled SCC DCD transition until acknowledgement, retains a pending change when the acknowledged latch differs from the live level, and samples the VIA phase on the guest's read. The CPU executes whole instructions, so events land at instruction boundaries and device witness cycles reflect emulator timing. This model has not been validated against physical Macintosh timing. A phase change during an SCC pending interval can therefore expose a guest race in this simulation, without establishing physical-hardware behavior or identifying the cause of every missed movement.

Recordings reproduce accepted input at guest cycle boundaries with the same ROM, media, settings and scheduled keys. `mouse.pending` reports transitions left at stop. Detailed witnesses also report SR interrupt-mask changes; `--mouse-witness-cpu 1` adds each instruction boundary within the selected range; see the [mask probe and limits](mac-mouse-witness.md#cpu-interrupt-mask-observations). Witness headers report the number of rows dropped when the 65,536-row capacity is reached. Different ROMs, input settings, early timeouts or changed emulator builds may change results. Matching replay establishes reproduction within BootHush.

### Device trace

To see which signals the guest observed, replay the same input with a device trace over the cycle window of interest.

```powershell
& "$build\boothush.exe" --machine mac128k --rom $rom --mouse-replay $trace --cycles 440000000 --timeout-ms 10000 --mouse-witness $newWitness --mouse-witness-range 108000000:110000000
```

`BHMACMOUSE1 FIRST LAST STOP COUNT DROPPED` gives the requested range, actual stop, number of rows saved, and number dropped after the 65,536-row limit. The next line labels the columns. Rows show pin or button changes, SCC control accesses, mouse and interrupt-related VIA accesses, and CPU interrupt-level changes. `snapshot` records the initial state when the guest reaches the range. `scc_latched` and `scc_dcd` use bit 0 for X and bit 1 for Y, and `scc_pending` uses the SCC RR3 encoding. `address`, `reg`, and `value` describe the bus access on SCC/VIA rows. Device state is sampled after the event. Cycle labels use the emulator's instruction timing, with file order preserving event order within a cycle. The trace has no guest-visible side effects.

Live Mac mouse investigations can use `--live-pointer-log NEW_PATH` (human
launcher: `--pointer-log`) to retain raw, scaled guest and sampled host
movement. See [pointer observation](pointer-observation-20261117.md)
for the bounded format and its timing/coalescing limits.

The [human launch guide](human-launch-20261117.md) includes a local wrapper
that disables PowerShell telemetry and update checks before process startup.

[Board v11](idea0002-v11.md) connects a custom Dreamcast PVR2 display
and PS1 texture and geometry layer at 640x480. Use the generated lock and
matching guest images. Earlier profiles retain their display sizes.

The [board ARM execution notes](idea0002-operator-guide.md#arm-data-layouts)
cover signed packed inputs and wide intermediate products on the custom board.
