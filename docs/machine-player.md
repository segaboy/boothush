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
XInput. The example is silent.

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
| Port + 2 | Write any byte | Snapshot the entire frame and publish it immediately. |
| Port + 3 | Reserved | Access faults. |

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

## Frame layout and limits

The buffer occupies 76,800 contiguous bytes in the physical bank, starting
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
