# Board activity and offscreen capture

The custom board runner can report CPU and memory activity without sending
the guest extra input, issuing bus reads or changing the scheduler. An
optional display shows one snapshot per guest frame publication, live beside
the game on Windows and as image files on Windows and Linux.
Use the CPU lights to spot bursts of work. Use a controlled replay or an
altered input to establish what that work actually changed.

## Live and headless use

A launch command with `--play-window --dashboard` opens the instruments beside
the 4:3 game. F2 hides or restores the panel. Page Up and Page Down cycle
additional rows. F11 switches the window size. F3 cycles the
[game scanline filter](machine-player.md#display-filter). All are host controls. The
launch must opt in before the counters and display are available.

For headless capture, use a newly built executable with the v10 lock, images
and replay in the same folder. Use fresh output names.

```powershell
$run = @('--machine','custom','--board','idea0002-full-v10.lock.json',
         '--images','tideworks.images.json','--input','walkthrough.json',
         '--ticks','80000000','--until-us','5000000','--timeout-ms','90000')
& .\boothush.exe @run --evidence baseline --video-fps 5 --extended-audio
& .\boothush.exe @run --evidence observed --video-fps 5 --extended-audio `
    --activity-json activity.json --dashboard-bmp instruments.bmp --dashboard-frames panels
Get-FileHash baseline/run_manifest.json, observed/run_manifest.json
```

| Option | What it records |
| --- | --- |
| `--activity-json FILE` | Final counters for active processors and loaded, read or written banks. Works without a display or video capture. |
| `--dashboard-bmp FILE` | Headless capture of the last publication, with the 320×240 RGB game shown at 4× beside the 640×960 panel. A game frame must have been published. |
| `--dashboard-frames DIR` | The panel alone, one BMP for each video sample. Requires `--video-fps` and `--evidence`. The first sample `000001.bmp` pairs with `frames/frame_0000.ppm`. Each sample holds the latest publication, including during level loads. Before the first publication, the panel shows boot state. |
| `--dashboard-labels FILE` | Optional UTF-8 JSON object with up to 512 entries in 64 KiB. Use with any of the activity outputs, including the live panel. |
| `--long-audio` | Up to 30 seconds of 44.1 kHz stems with evidence, unchanged from the previous limit. |
| `--extended-audio` | Up to 60 seconds of stems with evidence, including the NES APU. Increases the video sample limit from 1,200 to 1,800. Select only one audio option. |
| `--capture-seconds N` | Set the recording capacity to 1 through 240 seconds for stems and video. Requires evidence. Choose this in place of either fixed audio option. The run still stops at the guest, tick or wall limit. |
| `--video-from-us N` | Begin with the video samples and their panels N microseconds after power-on, so a film of a late scene needs no pictures of what comes before. Requires `--video-fps` or `--video-rgb`, lies before `--until-us` and excludes `--compare-snes`. |

With `--video-from-us` the guest still runs from power-on, and every sample is the one that a
whole recording has at that time. The manifest gives the start as `video.from_us`, and the sample
limit counts from there. The stems begin at power-on as always, so choose a
`--capture-seconds` that reaches the end of the scene, and let the encoder skip the beginning:

```powershell
& .\boothush.exe @run --evidence late --video-fps 30 --video-from-us 2000000 --capture-seconds 5
ffmpeg -framerate 30 -i late/frames/frame_%04d.ppm -ss 2 -i $mix -shortest late.mp4
```

Disk usage can be substantial. At 30 samples per second a minute of panel BMPs
alone needs about 4.12 GiB. Check the reported dropped frames, per-stem missing
samples and stop condition before claiming full-length coverage. Captures
on Windows use the fonts available on the host. Compare guest evidence across
runs, since identical guest bytes need not produce identical GDI lettering.
On Linux the same layout is drawn with [built-in letters](../third_party/panel-fonts/README.md)
of the same widths, so equal activity gives equal files on every machine. Do
not compare panel files between the two systems byte for byte.

## Wide view

Add a `$panel` object to a labels file and set `details` to true. All other
fields in this example are optional. Pass the file with `--dashboard-labels`
and use `--play-window --dashboard` for play or the headless outputs above.

```json
{
  "$panel": {
    "details": true, "borderless": true, "title": "Board test",
    "simulation": "3do.dram_2m:0x10000:4",
    "phase": "3do.dram_2m:0x10004:1",
    "phase_names": ["Ready", "Working", "Done"]
  },
  "snes.addon_st018": {
    "system": "SNES", "name": "ST018", "role": "Projection", "priority": 3,
    "depends": "ARM60", "monitor": "3do.dram_2m:0x10010:4",
    "request": "3do.dram_2m:0x10008:4", "reply": "3do.dram_2m:0x1000c:4"
  }
}
```

The wide client fits whole 16-by-9 units. Each unit allocates 12 columns
to the 4:3 game and four columns to the panel. The optional `borderless`
flag removes the non-client frame for exact window capture. Click to focus,
press Esc to exit, F11 for the compact size or F2 for a 4:3 game alone.
The headless composite is 1920 by 1080 with 1440 game columns followed by
480 instrument columns. Panel-only frames are 480 by 1080. The display
accepts a native 320×240 or 640×480 publication. Run
`python tests/verify_dashboard.py EVIDENCE DASHBOARD.bmp [PANEL_DIR] --boothush EXE`
to compare every scaled guest pixel. The default layout stays 1920 by 960.

Page Up and Page Down cycle through the views. Set `page` to a zero-based
starting page for a capture. The number of pages depends on the active banks
and processors. The phase and performance strip remain visible on each page.

| View | Interpretation |
| --- | --- |
| Summary | A pinned overview of processors and banks with recent activity. The memory rows show cumulative address population and separate read and write indicators. |
| Guest jobs | Instance ID, modeled clock, cumulative cycles including waits and a guest-defined role and dependency. Q1 means the sampled request tag differs from its reply. Q0 means they match. ACK counts publications with a changed reply tag. The age in ms measures guest time since the last observed change. |
| Memory traffic | Read and write bytes per guest second since boot, transaction counts and the highest written offset plus one. An opaque read leaves read throughput unavailable. K and M indicate binary units. |
| Board | The lock's cpu, audio_cpu and sub_cpu roles, grouped by instance prefix. Disabled, unsupported, inactive, no cycles, awaiting reply and scheduled states describe the model. A scheduled chip can spend all its time polling. |

Use an integer `priority` from 1 to 9 on a CPU or bank label to pin it above
the automatically ranked rows. Higher priorities lead. IDs break ties
within a pin level. PS1 and Dreamcast VRAM default to priority 1. Explicit
zero allows any instance to move with activity. The thin left stripe marks
a pin. PIN counts pinned processors across the overview, ACTIVE includes
all scheduled processors with at least one qualifying event, and LIVE OFF
PAGE counts the subset of ACTIVE on other overview pages. Quiet off-page
processors contribute zero. The off-page count follows the displayed page.
The activity file reports the first overview page's row and hidden-active
counts as `first_page_cpu_rows` and `first_page_active_hidden`.

**Activity** covers the current and seven previous 125 ms guest-time buckets.
The overview first ranks changed result publications (gold CHG), then changed
reply tags (green ACK), then stores on processors with neither probe (cyan
WR). Each row shows the highest qualifying event category and its count.
An enabled command-driven GTE shows gold CMD for issued commands, using
the same priority as CHG. Its cycle counter is the synchronous portion of
the parent R3000A clock used by these commands. The job and roster pages
show ON PARENT. The activity report gives its total as `commands` and
its register transfers into COP2 as `writes`.
Repeated writes by a probed worker cannot promote it. With no qualifying
events, an unmatched request shows WAIT and an otherwise quiet probe shows
IDLE. These labels describe observed fields. They cannot measure CPU busy time.
Bank ranking uses changed byte totals over the same interval, with transaction
counts breaking ties. The ranking refreshes at most once per guest second
after first publication unless the roster grows. Counts refresh every
publication. Job, traffic and board pages always retain instance ID order.
The `panel_sample` object in an instrumented display capture records both
orders, the latest ranking time, the publication time and active and pinned counts.

For a guest with a known polling loop, add integer `idle_begin` and
`idle_end` addresses to the CPU label. The wide overview uses spare space
below the banks for modeled MHz, the share of cycles outside that loop in
the last frame and three seconds of history. See [idle-loop profiling](idle-profile.md)
for address bounds, counter meanings and sampling limits.

Set `simulation` to a monotonic guest counter with 1–4 little-endian bytes.
Use a one-byte `phase` with an optional array of names. A job's `request`
and `reply` must be equally wide 1–4 byte tags in guest memory. These
observe one outstanding request. Several replies between publications
can collapse to one change, and tag wrap can hide a change. Inspect
`pending_since_ns` in the activity file for extended waits. No deadline
or causal completion is inferred. All probes require bounded bank ranges.
When request and reply pack different payloads into the same bits, set
`tag_mask` to a nonzero integer selecting the shared phase bits. For
example, 192 selects bits 7 and 6 of a one-byte tag. In masked mode a
payload change or temporary cleared reply cannot count as a phase change
while the request remains unmatched.
See the monitor syntax below for the separate result-change probe.

Guest FPS and simulation Hz average publications and simulation counter
increments per guest second from the first publication. Frame ms is the
last guest publication interval. In live mode, Paint FPS counts distinct
published frames painted per wall second and Real Time shows elapsed guest
seconds per wall second. Both averages use the same starting publication.
Painting a frame does not verify monitor scanout. Headless replay shows
dashes for unavailable host readings.

With [paired Genesis and TurboGrafx-16 video](machine-player.md#paired-video)
the strip shows HuC6270 X and Y scroll registers, VDC and VCE byte writes
and Genesis VDP control and data word writes. Writes accumulate from boot.
The run manifest records these under `devices`. Video memory reads include
the tile, sprite and palette fetches made at publication.

The PS1 GP0 counters track accepted packet headers and completed commands.
An upload completes at its last pixel. A reset or abort cancels a partial
packet and increments `gp0_aborted`. Pending means a partially supplied
packet or upload. This synchronous device has no additional FIFO. Geometry
counts include clipped primitives, quads contribute two triangles, and
pixel totals include fills and uploads. TEX counts texture reads in bytes,
including CLUT fetches. Display, blend and mask reads are excluded from TEX.
On configurations with only PS1 and PVR2, the panel shows the latter's
accepted display-register writes and scanned pixels separately. Scanout
reads include pixels later covered by the keyed PS1 layer. Use
`visible_pixels` in the PVR2 report to count the exposed background.

On v16 boards with the PVR2 tile accelerator, the wide overview samples
cumulative GPU totals at each publication. The first line shows PVR2
triangles (TRI), pixels (PX), 16-bit texture words fetched (TEX) and visits
to nonempty tiles (TILES). Revisiting a tile adds another visit. The second
line shows completed PS1 GP0 commands, PS1 triangles and texture bytes
(TEX B). The third line keeps the 32X swap and VDP1 sprite counts. Page
past the overview for the full GP0 counters. Earlier boards retain the
original GPU strip. The CPU and memory rows share the same layout on both.

On v22 boards the [motion decoder](mdec.md) takes the first two lines while a
movie plays, and for a quarter of a second after its last square. They show
the squares decoded so far (SQUARES), the bytes of codes read (CODES IN), the
bytes of pixels written (PIXELS OUT) and the bytes that DMA sent to the PS1
GPU (TO GPU).

With `details`, `--activity-json` adds `roster`, `gpus`, `last_interval_ns`,
optional simulation and phase values, per-job sampled tags and per-bank
byte totals. The bank totals follow addressable accesses through the
footprint tracker. A repeated write increases traffic each time.
The optional `"profile": true` adds nondeterministic `host_profile` timings
for panel draws. `panel_ns` totals panel rendering and GDI flushing across
`draws`, excluding guest scaling and final presentation. Profiling itself
forces synchronization. `unique_painted` counts distinct guest publications
painted at least once through the play path. The hidden window test paints
into a private bitmap in this mode. It never shows a window or opens a
sound device. The deterministic run manifest excludes all panel metrics.

## Optional controller

`--gamepad` requires `--play-window` and uses Windows XInput 1.4 slot zero.
Only a focused foreground game window polls a real controller. Focus loss
or disconnection clears controller state. Keyboard bindings keep working
independently. The hidden window test uses synthetic state and excludes
the XInput loader at compile time.

| Controller | Guest keyboard equivalent |
| --- | --- |
| Right and left triggers | W and S |
| Left stick horizontal or D-pad left and right | A and D |
| D-pad up and down | W and S |
| Shoulder buttons | Left and right arrows |
| A and B | F and Space |
| Start and Back | E and R |
| X and Y, from v22 on | Shift and B |
| Right and left stick pressed, from v22 on | C and Q |

The thresholds convert the left stick and triggers to digital buttons.
Boards up to v20 give their guest nothing else, and their play port and
replay format stay as they were. From v21 on the guest can also read how far
the left stick and the triggers go. See
[analog controls](aica.md#analog-controls). A v22 guest can make the gamepad
[shake](mdec.md#motors-of-a-gamepad).

## Reading the meters

The labels file keys are locked instance IDs. These entries are examples
for one guest program. A different guest may use the same bank for another
purpose.

```json
{
  "gameboy.cpu_lr35902": {
    "system": "Game Boy", "name": "LR35902", "role": "Sentry charge",
    "monitor": "gameboy.wram_8k:0x81:1"
  },
  "gameboy.wram_8k": {"system": "Game Boy", "name": "Work RAM"}
}
```

Cyan CPU indicators count store transactions issued through normal and
accelerated memory paths, including device ports. A failed bus write can
count as an attempt. Polling reads do not light these indicators. Repeated
stores, stack pushes and unchanged replies still count. The CPU's modeled
frequency and elapsed cycles include waiting and polling. Neither measures
useful CPU utilization.

A gold indicator instead counts publications on which the selected bytes
changed. The probe compares a bank range with its previous sample, starting
from the loaded and overlaid state. Use `BANK:OFFSET:LENGTH` with decimal or
hex numbers and 1–4,096 bytes inside the usable range. Choose a result field
to exclude protocol sequence numbers. In the example the charge byte can stay
zero while the Game Boy processes a steady stream of polling requests.
Changes that cancel within a frame are invisible. On shared memory this
measures the field, regardless of which writer updated it. The JSON preserves
the raw CPU store count separately. The chart uses eight 125 ms guest-time
buckets, sampled at publication boundaries.

## Memory accounting

`boothush.board_activity.v1` distinguishes the following quantities.

| Report field | Unit and interpretation |
| --- | --- |
| `capacity_bytes` | Capacity in the locked model. |
| `usable_bytes` | Guest-accessible backing size after constraints. The percentage and meter use this denominator. |
| `loaded_bytes` | Distinct addresses supplied by images or overlays, including padding and zeros. |
| `unique_written_bytes` | Distinct byte addresses written during execution, including zero stores and rewrites of loaded bytes. |
| `populated_bytes` | Union of loaded and written addresses. Overlapping ranges contribute once. This measures cumulative population. There is no allocator or liveness inference. |
| `read_end_exclusive`, `write_end_exclusive` | Highest observed byte offset plus one, or zero when absent. An opaque cartridge read without a physical offset makes the read endpoint null. These fields do not enter the usage meter. |
| `reads`, `writes` | Cumulative transaction counts, including instruction fetches. A multi-byte transfer may count once. Device units include GPU pixels, S-DSP BRR blocks, address words and echo words. |

The two bitmaps consume two bits per usable byte, allocated lazily by bank.
The runner's 512 MiB aggregate limit bounds their payload at 128 MiB plus
rounding to 64-byte address blocks. The older one-bit-per-16-byte map remains
separate. No bitmap is allocated for a bank merely read. Physical addressing
is resolved before counting, so aliases and repeated stores have one footprint.
The PS1 GPU tracks texture access, scanout and pixel writes. SPC700 and S-DSP
traffic share the same ARAM footprint. The legacy run manifest includes
SPC700 access totals only, while the activity report adds the S-DSP.
Host inspections and panel drawing leave the counters alone.

## Regression evidence

`tests/test_board_activity.cpp` covers overlap, zero writes, boundary cases,
probe changes, ARAM echo, GPU uploads and display reads. The Python test
`tests/test_board_activity.py` boots a small original ARM guest on the v10
lock. It verifies rejection of invalid probes and existing outputs, compares
the complete manifest, trace and sampled pixels with observation off and on,
and checks counts, BMP dimensions and every guest pixel beside the panel. Run
it through the normal `boothush` CTest target. The C++ test is the separate
`board_activity` target. `tests/test_panel_gdi.cpp` checks the drawing that
stands in for GDI on Linux.

A Relay check on the two-stage package from commit `25c16a4` produced 147
publications at a 5,050,000 µs stop. The Game Boy made 222 stores but its charge byte
changed at just 16 publications. PS1 VRAM saw 242,368 distinct bytes written
despite a write endpoint of 1,039,884. With one video sample per second and
extended audio, both instrumented and plain runs produced the same manifest
SHA-256 `2cf06f6e867c528bc54e5f3c1109f6827a7b50b25567c0db8391b839bc00c6ae`.
The replay used `relay.json` with the Relay boot overlay
`3do.dram_2m:0x1013c:01000000`, 80,000,000 ticks, a 90,000 ms timeout, and
`--inspect-bank 3do.dram_2m:0x10000:156`. This checks modeled execution. Wall-clock
pacing and physical chip accuracy require separate tests.

An extended capture of the same package with `walkthrough.json`,
`--coalesce-polls --until-us 31600000 --ticks 400000000 --timeout-ms 200000`
and `--extended-audio` retained 1,393,560 mix samples. All 36 sources reported
zero dropped samples. The peak before clamping was 20,544 and zero samples
exceeded the signed 16-bit range.
