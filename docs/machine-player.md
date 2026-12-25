# Player input and video for custom boards

Use the optional `player` field to give a custom board a small byte-addressed
input and display port. A guest can poll a controller and publish a frame
without a native GPU, audio processor, BIOS or operating system. The CLI runs
headlessly by default. The [C host API](board-api.md) supports a console shell
that owns its own display, input mapping and pacing.

## Try the example

From the checkout, substitute your executable path and choose a fresh output
directory. The [Python example](../examples/player.py) uses the
[SDK](machine-sdk.md) to build a board with an Atari 7800 CPU and 16 MiB of
Dreamcast RAM. Its original 6502 guest draws a ship into banked RAM. Python
prepares a star field and the guest image. BootHush executes the movement,
color change and frame publication.

```powershell
python -B examples/player.py out/idea0002-audit-v6/boothush.exe out/player
```

The script writes `player.bhm`, `ship.bin`, `images.json`, `buttons.json` and
the evidence directory `run`. In 650 ms of guest time, the ship moves right,
then up while tinted, then stops. The guest publishes seven frames. The
10 Hz capture in `run/frames` samples six of them. The final image is
`run/frame.ppm`. The replay does not open a window.

To play on Windows, explicitly request the window. Move with WASD, hold
Space to change color and press Escape to close. Add `--gamepad` to opt in to
XInput. The example is silent. The [v21 board](aica.md#analog-controls) also
gives its ARM60 the stick and the triggers in fine steps. The
[v22 board](mdec.md#four-more-buttons) adds a hand brake, look back, camera
and display button, and the gamepad's motors.

```powershell
out/idea0002-audit-v6/boothush.exe --machine custom --board out/player/player.bhm --images out/player/images.json --ticks 200000000 --timeout-ms 120000 --play-window
```

## Guest contract

Add this field to a machine with the listed CPU and memory installed.
The CPU needs a free four-byte range at the port address. It also needs
a way to draw into the chosen physical memory, possibly through banked
windows. Another guest processor can draw there too.

```json
{
  "player": {
    "cpu": "atari7800.cpu_6502c",
    "memory": "dreamcast.main_ram_16m",
    "offset": 16384,
    "port": 24576
  }
}
```

The resolved lock records this in `guest_abi.player_io` and maps
`board.player_io` at the specified CPU address. Load an image that activates
this CPU. Ports use byte transactions regardless of the CPU's native byte
order.

| Address | Operation | Result |
|---|---|---|
| Port + 0 | Read | Sample the current buttons and return bits 0–7. |
| Port + 1 | Read | Return bits 8–9 in the bottom two bits. |
| Port + 0 | Write in paired video mode | Set the TurboGrafx-16 input gain from 0 to 255. |
| Port + 1 | Write in paired video mode | Set the Genesis input gain from 0 to 255. |
| Port + 2 | Write any byte | Snapshot the entire frame and publish it immediately. |
| Port + 3 | Read in paired video mode | Return the low byte of a 60 Hz guest-time counter. Access faults in the default mode. |
| Port + 3 | Write in paired video mode | Set persistent video mixer controls. Zero disables addition and the final fade. |

Read low then high to get one coherent state. The high read consumes the
latched high byte even if input changed between instructions. A high read
without a pending low read takes a fresh sample. A new low read always
starts a new poll. Unsupported directions and widths fault.

| Bit value | Action | Window key | XInput |
|---:|---|---|---|
| 1 | Forward | W or Up | D-pad up or right trigger |
| 2 | Back | S or Down | D-pad down or left trigger |
| 4 | Left | A | D-pad left or left stick left |
| 8 | Right | D | D-pad right or left stick right |
| 16 | Turn left | Left arrow | Left shoulder |
| 32 | Turn right | Right arrow | Right shoulder |
| 64 | Use | E | Start |
| 128 | Fire | F or left Ctrl | A |
| 256 | Restart | R | Back |
| 512 | Jump | Space | B |

A guest decides how to interpret each bit. For example, this replay holds
right and jump, then releases both after 100 ms.

```json
{
  "events": [
    {"time_ns": 0, "device_id": "board.player_io", "pin": "buttons", "value": 520},
    {"time_ns": 100000000, "device_id": "board.player_io", "pin": "buttons", "value": 0}
  ]
}
```

Pass the file with `--input`. The existing logical name
`board.play_controls` also works for replay. Values replace the complete
mask. Events take effect before the first scheduled instruction at or after
the requested time, in file order for ties. Delivery does not imply a guest
read. `input_accounting.controls_reads` counts register bytes read, and
`trace.jsonl` records changes for each byte independently. The window uses
live messages and preserves taps between polls. Window and replay modes are
mutually exclusive.

## Paired video

In a [v18 Genesis and TurboGrafx-16 machine](machines.md#genesis-and-turbografx-16),
set `player.video` to `"pce_genesis"`. A byte write to port + 2 snapshots
both video systems at once. The player expands the 256x224 image to 320x240
RGB24 by nearest neighbor. The usual 76,800-byte writable player range
must still fit, but scanout reads video memory directly. The guest can
reuse that player range for other data.

Read port + 3 to pace the guest. It returns `floor(guest_ns * 60 / 1000000000)`
modulo 256. For a 30 Hz target, wait until the unsigned byte difference
from the previous tick is at least two. Poll often enough to detect wrap.
The counter runs independently of publication and host painting.

Byte writes to the same port adjust the board's output mixer. Bit 6 adds
each nontransparent Genesis texel to the layer underneath with saturation
at 255. Clear it for ordinary replacement. The low six bits fade the result
toward black, or toward white if bit 7 is set. The range runs from zero
for an unchanged result through 63 for a solid field. A write never
alters the counter. This mixer belongs to the custom board.

Each input has a separate gain that defaults to 255. A write to +0 or
+1 persists until another write or reset and has no effect on button reads.
For every channel the mixer rounds `DAC * gain / 255` to the nearest integer
before blending. The two nine-bit palettes retain their normal encodings.
Pen zero still exposes the background. With ordinary replacement an opaque
texel at zero gain stays black, so use addition for a dissolve.

For example, to bring up the VCE background behind a fading VDP picture,
write these bytes once per guest tick, after setting up the tile maps.
The guest owns the duration and can hold either endpoint.

```c
void crossfade(volatile unsigned char *port, unsigned char t) {
    port[0] = t;
    port[1] = 255 - t;
    port[3] = 64;
    port[2] = 1;
}
```

Restore both gains to 255 and +3 to zero for ordinary composition.
The change is in the paired board mixer. It needs no extra inventory
entry, RAM, host frame history or new lock. Older builds reject writes
to +0 and +1. Other video modes retain their existing access rules.

Set Genesis VDP register 11 bits 0 and 1 to 3 for per-line Plane A scroll.
Register 13 bits 0 through 5 give the table base in 1024-byte steps.
Each row consumes the first big-endian word of a four-byte pair. The low
nine bits displace pixels rightward around a 512-pixel plane. Other modes
retain the fixed position. This models a snapshot of the line table.

| Layer, back to front | How to program it |
| --- | --- |
| HuC6270 background | Select a VDC register at +0 and write low then high bytes at +2 and +3. Registers 0 and 1 set VRAM write and read word addresses. Register 2 transfers data. Registers 7 and 8 scroll in pixels. Register 9 defaults to a 64x64 tile map. |
| HuC6260 background colors | Write the palette index at VCE +2/+3 and color at +4/+5, low byte first. A high data byte advances the index through 512 entries. Colors use nine bits in `GGGRRRBBB` order. Color zero comes from entry zero across background palettes. |
| Genesis sprites | Set VDP register 5 to the sprite table base divided by 512. The linked list starts at entry zero, supports up to 80 entries and uses column-major tiles with flips. Add 128 to each screen coordinate. |
| Genesis Plane A | Use the VDP's 64-cell row stride and register 2 base. Color index zero on either Genesis layer reveals the layer below. Plane A always appears above sprites. |

Keep 64 KiB of VRAM on each side and 128 bytes of Genesis CRAM. The
default PCE background table begins at zero and occupies 8 KiB. Each
little-endian word holds the palette in bits 15–12 and tile number in
bits 11–0. The first free 8x8 planar 4bpp tile is 256. Swap the bytes of
table words when writing through a big-endian 68000 word window.

This path models frame snapshots. It omits PCE sprites, DMA, raster
interrupts, dot timing and per-scanline sprite limits. Check
`video.source_format` for `PCE_VDC_GENESIS_VDP` and inspect the
[video counters](board-activity.md#wide-view) during a run.

### Paired raster tables

The paired board can sample one or two tile maps with an independent
origin on every display line. The guest supplies all offsets and palette
changes. This optional mixer uses the two existing VRAM banks and color
ports. It adds no interrupts, timing simulation or host-side animation.
It is a BootHush board feature. Neither donor console implements it alone.

Write one byte to offset +6 of the HuC6260 window. The board decodes
this unused address without changing the VCE palette pointer.

| Value | Behind the normal Genesis sprites and Plane A |
| --- | --- |
| `0x00` or reset | Standard VDC background and palette |
| `0xa1` | VDC with a line table and 15-bit colors |
| `0xa3` | Same VDC layer plus Genesis Plane B with its own line table and half addition |

Write the following VRAM data before publishing through player port +2.
All addresses are **byte offsets** within the named bank. Use little-endian
words in PCE VRAM and big-endian words in Genesis VRAM.

| Address | Contents |
| --- | --- |
| PCE `0x0000` | 32×32 BAT. Cells select the usual 4bpp planar tiles. |
| Genesis `(VDP register 4 & 7) << 13` | 32×32 Plane B. Each cell selects an 11-bit packed tile with horizontal and vertical flips in bits 11 and 12. |
| PCE `0xf7fe` | Low byte is the first visible row. High byte is the first excluded row. A zero high byte disables clipping. Clipped rows have a black background. |
| Both `0xf800 + 2*y` | For display row `y` from 0 through 223, the low byte gives source X at the left edge and the high byte gives source Y. Each layer reads its own table. |

Coordinates are absolute. X wraps at 256 and Y stays constant along a
row. For example, a stationary layer uses `y << 8` on each row. The
guest can replace any row with a different source row or horizontal
offset. VDC scroll registers and tile palette selection do not apply to
these two backgrounds while the table mode is active. Keep table storage
clear of tile and sprite data.

For each nonzero pen, write both color ports at the same index. Both
retain their ordinary channel layouts. Each output channel uses
`((high & 7) << 2) | (low & 3)`.

| Input | Palette index | High three bits | Low two bits | Pen zero |
| --- | --- | --- | --- | --- |
| VDC | 1–15 | VCE | CRAM | Black |
| Plane B | 17–31 | CRAM | VCE | Transparent |

For a nontransparent B pixel, the mixer computes `(VDC + B) >> 1` per
five-bit channel. It then expands each channel with `(v << 3) | (v >> 2)`
and applies the common gain. With unequal input gains it expands and
scales each layer independently before averaging the eight-bit channels.
Plane A and ordinary sprites continue to use CRAM colors. Reserve CRAM
banks 2 and 3 for them in dual mode. Set offset +6 to zero and restore
the regular palettes when leaving the mode.

### Paired sprite colors

The paired board can combine two nine-bit palette entries for each
opaque Genesis sprite pixel. This mixer extension operates independently
of the raster tables. Plane A, sprite priority and transparency are
unchanged. Both video processors retain their standard tile and palette
formats. Guests provide the additional palette data and any shading.

Write a byte to offset +7 of the HuC6260 window to select the mode.
The write preserves the VCE palette pointer. In each Genesis sprite
attribute table entry, set bit 15 of the Y word to opt in and use bits
11 through 9 to select a palette slot. Bits 8 through 0 still give
the Y coordinate. Sprites with bit 15 clear keep their ordinary colors.

| Mode | Effect on marked sprites |
| --- | --- |
| `0xb1` | RGB555. Discard each six-bit channel's low bit and expand with `(v << 3) \| (v >> 2)`. |
| `0xb2` | RGB666. Apply the per-pixel tone, then expand with `(v << 2) \| (v >> 4)`. |
| Other values or reset | Normal Genesis CRAM colors for all sprites |

In mode `0xb2`, setting bit 14 of a marked sprite's Y word selects
RGB555 for just that sprite and skips its tone reads. Two entries can
then display the same tile in both precisions side by side.

For nonzero pen `p`, let `i = 16 * slot + p`. Form each six-bit
channel from `8 * high + low`. Use the standard Genesis BBB/GGG/RRR
and VCE GGG/RRR/BBB encodings.

| Slot | High three bits | Low three bits |
| --- | --- | --- |
| 0 through 3 | Genesis CRAM entry `16 * attribute_palette + p` | VCE entry `256 + i` |
| 4 through 7 | VCE entry `384 + i` | VCE entry `256 + i` |

In RGB666 mode, store each 8x8 tile's tones in 16 bytes of PCE VRAM
at byte offset `0xa100 + 16 * tile`. Each row has two bytes, four
pixels per byte, most significant pair first. The first pixel starts
in bits 7 and 6 of the first byte. The tone follows the source tile
and its flips. Values 0, 1, 2 and 3 respectively add 0, -3, -1 and +2
to all three channels, clamped to 0 through 63 before expansion.
Clear unused tones to zero. Only Genesis tiles 0 through 1375 have
tone storage. Tiles above 1375 use neutral tones. The last byte is
`0xf6ff`, below the raster table window. The resulting pixel takes
the normal VDP gain before composition and fading.

### Foreground stencils

In paired sprite mode (`0xb1` or `0xb2`), set bits 15 and 12 of a
Genesis sprite's Y word to let the scrolled HuC6270 background hide
parts of it. Clear bit 12 for an unobstructed sprite. Plane A still
appears above both. The stencil follows the background through horizontal
and vertical scroll and wrap. Flipping a sprite leaves the stencil in place.
Disabling the VDC background or selecting a raster table disables masking.

Reserve these byte ranges in PCE VRAM when using this mixer extension.

| Byte offset | Contents |
| --- | --- |
| `0x9400 + tile - 256` | One stencil ID per VDC background tile from 256 through 1279. Other tiles leave sprites visible. |
| `0x9800 + 8 * id + row` | Eight rows per ID from 0 through 255. Row 0 is the top. Bit 7 is the leftmost pixel. A set bit suppresses that sprite pixel. |

Multiple tiles can share a stencil. For example, clear ID 0's eight bytes
and assign it to tiles with no occlusion. The tables occupy `0x9400`
through `0x9fff`, so keep ordinary pattern data out of VDC tile slots
1184 through 1279 while using stencils. This is a paired board feature,
independent of the donor chips' native sprite priority rules.

## Display filter

Custom play windows and headless dashboard BMPs accept `--scanlines off`,
`--scanlines soft` or `--scanlines strong`. BootHush defaults to off. F3
cycles the setting during play. The window title shows the active mode.
For play windows, paired-video dashboard captures, or captures opting into
`--scanlines`, the final setting and raster dimensions are recorded in
`presentation`. The API, raw PPM files and audio samples remain unchanged.
The right-hand instrument panel uses its own unfiltered pixels.

For paired video, the 320x240 publication repeats some of the original
256x224 samples. The presenter picks the first exact copy of each sample
before resizing. This works with earlier recordings too. The 4:3 display
uses a 7:6 pixel aspect ratio. A pixel that crosses a boundary takes a
weighted contribution from both sides. CRT modes soften the boundaries
and vary brightness once per original line, reducing contrast as the
window approaches two output pixels per line. Other custom boards retain
their normal nearest-neighbor display when the filter is off.

Use `boothush --board-present DIR --height 1080 --scanlines soft` to send
a complete video series to a binary pipe. Add `--still` for the final
`frame.ppm` only. DIR must contain run_manifest.json and the matching
PPM files. The renderer checks each input hash. It accepts 320x240 or
640x480 publications and heights from 240 through 4320 divisible by three.
Output is a headerless 4:3 BGR0 byte stream. For 1080p use 1440x1080.
For 720p use 960x720. Read the rate from `video.capture_fps`.

Example for a 30 fps recording, using Python to preserve binary pipes on
Windows and Linux. Replace the executable and directory paths as needed.

```python
import subprocess

with subprocess.Popen(["boothush", "--board-present", "run", "--height", "1080",
                       "--scanlines", "soft"], stdout=subprocess.PIPE) as source:
    try:
        subprocess.run(["ffmpeg", "-n", "-f", "rawvideo", "-pixel_format", "bgr0",
                        "-video_size", "1440x1080", "-framerate", "30", "-i", "pipe:0",
                        "-i", "run/mix.wav", "-pix_fmt", "yuv420p", "-shortest",
                        "game.mp4"], stdin=source.stdout, check=True)
    finally:
        source.stdout.close()
    if source.wait():
        raise RuntimeError("invalid or incomplete capture")
```

## Frame layout and limits

In the default RGB332 mode the buffer occupies 76,800 contiguous bytes in the physical bank, starting
at `offset`. Byte `offset + 320*y + x` is the pixel at column x and row y
from the upper left. Each row is exactly 320 bytes. Bits 7–5 are red, 4–2 are
green and 1–0 are blue. Channels expand to RGB24 using integer division,
`floor(channel * 255 / maximum)`, with maxima 7, 7 and 3.

The guest may overwrite the surface immediately after publishing.
`--evidence DIR --video-fps 30` samples the previous completed publication
before the instruction at the sampling boundary. Before publication, timed
samples are black and the C API returns `BH_BOARD_NO_FRAME`.
`video.samples[].publication`, `video.published_frames` and
`video.last_publish_ns` distinguish snapshots, repeated frames and missed
intermediate publications. A headless `--check-stream` run accepts this
port without audio, or any board with clocked audio. It excludes evidence
output. A silent run with no publications only shows that the runner exited.

This is a synthetic single-player bridge. It does not model a donor's video
timing or controller protocol. It has no vblank interrupt, scanout delay,
automatic frame throttle or analog axes. The guest controls the publication
rate. Use a CPU with modeled byte loads and stores. A simultaneous ARM play
controller mapping, an inaccessible port or a surface extending beyond
usable memory fails validation. The existing ARM display path remains
available to boards using its original contract.

[Headless tests](../tests/test_machine_player.py) cover the example, replay
across a two-byte poll, post-publication writes, invalid inputs and bad lock
files. With `BOOTHUSH_BOARD_LIBRARY` set to the shared library, they also
compare the final RGB24 frame from three C host steps to the entire CLI
replay's final image, byte for byte. These checks do not establish live
controller behavior or physical hardware fidelity.
