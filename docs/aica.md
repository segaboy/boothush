# V21 sample player, stereo and analog controls

[All chips v21](../boards/all-chips-v21.bhm) pins
`ab7f217b2fad943873d32202bd4355d7640b356b879c5e22062555b732f71f42`.
The [generator](../scripts/generate_idea0002_v21.py) verifies the frozen v20
inputs and keeps their 255 entries. It replaces the test oscillator behind
`dreamcast.aica_dsp` with a sample player, mixes the board's sound in stereo
and adds a stick and two triggers to the ARM60's controls. The former 64-byte
window at ARM7 `0x801000` and the 68000 port `0x480e00` are gone. All other
wiring stays. V20 images still select the v20 lock. Rebuild images to opt
into v21.

## Sample player

The chip has the register layout of the Yamaha AICA: 64 channels of 128
bytes, then the common registers at `0x2800`. Each 16-bit register sits in
the lower half of a 32-bit word. Samples lie in `dreamcast.audio_ram_2m`,
which the [media drive](media-drive.md) can fill while the game runs.

| Processor | Registers | Sound memory | Width in bytes |
| --- | --- | --- | --- |
| `dreamcast.aica_arm7` | `0x00800000` | `0x00000000` | 1, 2 or 4 |
| `3do.cpu_arm60` | `0x1b200000` | `0x1b000000` | 1, 2 or 4 |
| `dreamcast.cpu_sh4` | `0x00700000` | `0x00800000` | 4 |

`guest_abi.aica_bases` holds these addresses. Channel `n` starts at
`registers + 0x80 * n`.

| Offset | Bits | Meaning |
| --- | --- | --- |
| `0x00` | 15, 14 | Key command for all channels, and the key of this one |
| | 9, 8:7, 6:0 | Loop, format, address bits 22:16 |
| `0x04` | 15:0 | Address bits 15:0, in bytes |
| `0x08`, `0x0c` | 15:0 | Loop start and loop end, in samples |
| `0x10` | 15:11, 10:6, 4:0 | Second decay, first decay, attack rate |
| `0x14` | 14, 13:10, 9:5, 4:0 | Loop start ends the attack, key scaling (15 is off), decay level, release rate |
| `0x18` | 14:11, 9:0 | Signed octave, and the fraction `f` of `2^octave * (1 + f/1024)` |
| `0x24` | 11:8, 4:0 | Level and pan. `0x0f` is right only, `0x1f` left only |
| `0x28` | 15:8, 5 | Attenuation in 0.375 dB steps, filter off |

Formats are 0 for signed 16-bit, 1 for signed 8-bit, 2 for Yamaha's 4-bit
ADPCM and 3 for ADPCM whose decoder keeps running over the loop. Level and
pan move in 3 dB steps, and level 0 is silent.

| Offset | Access | Meaning |
| --- | --- | --- |
| `0x2800` | read, write | Bit 15 is mono, bits 3:0 the volume in 3 dB steps |
| `0x280c` | read, write | Bits 13:8 choose the channel for the next two registers |
| `0x2810` | read | Loop end passed (15), envelope phase (14:13), attenuation (12:0) |
| `0x2814` | read | Position in samples |
| `0x2890`, `0x2894`, `0x2898` | read, write | Three timers: count (7:0), one step in `2^p` samples (10:8) |
| `0x28a0` | read | Timer overflow (6, 7, 8) and sample clock (10) |
| `0x28a4` | write | Clear those bits |

To play a sound, set its registers and write its first register last, with
bits 15 and 14. One key command starts and stops all channels in the same
sample. A channel plays the samples before its loop end and then returns to
the loop start. Without a loop it stops there and drops its key bit. An
attack rate of 31 starts at full level. Writes to level, pan and pitch act at
the next sample, so a mixer changes volume in small steps to avoid clicks.

### Clock

The chip advances with the processor that names it in
`paired_audio_id: "dreamcast.aica_dsp"`, as other extra processors do with
their sound devices. The ARM7 is the usual choice. Its clock of 45,158,400 Hz
gives 1,024 cycles for each sample. The guest can read positions and timers,
so the chip also runs with `--skip-audio` and through idle warps. Every
calculation uses integers, and a run gives the same samples on each host.

An idle ARM7 can execute `SWI` as a standby operation. Set `standby_cycles`
to 1024 to wake once for each sample.

### Limits

Between two samples the chip interpolates linearly. Envelope rates follow
the published times of the slowest rates, 8.1 s for an attack and 118.2 s for
a decay, and double every four steps. Neither has been compared with a
recording of the hardware. The filter must be off or neutral when a channel
starts. LFO, noise, effect DSP, MIDI and interrupts are not modelled. A guest
that asks for one of them stops with `invalid_register_access` and the
reason, instead of playing a wrong sound. Poll `0x28a0` in place of an
interrupt.

`devices["dreamcast.aica_dsp"]` in the run report counts register writes, key
starts, samples read, the most channels at once and clipped samples. The
trace holds one `aica_keys` entry for each key command.

## Stereo

`output_contracts.audio.channels` is 2. `mix.wav` and the sample player's
stem have a left and a right channel, and the report says so in
`audio.channels` and in the stem's `channels`. All other stems stay mono and
go to both sides, with the same arithmetic as on the older boards. `samples`
counts sample periods, not values. The live window, the desktop player and
the [C interface](board-api.md#observation-and-backpressure) carry
interleaved pairs, left first. Older boards keep their mono output unchanged.

## Analog controls

The ARM60 reads a stick and two triggers in one word at `0x0500000c`,
`guest_abi.arm60_play_axes`, behind its buttons and its clock.

| Bits | Meaning |
| --- | --- |
| 7:0 | Stick to the right, signed, -127 to 127 |
| 15:8 | Stick up, signed, -127 to 127 |
| 23:16 | Left trigger, 0 to 255 |
| 31:24 | Right trigger, 0 to 255 |

At rest the word is zero, and a guest can fall back to the buttons. The window
fills it from XInput with `--gamepad`. A stick or trigger that leaves its dead
zone starts at one, so gentle moves stay possible. Replays use the pin `axes`:

```json
{"time_ns": 500000000, "device_id": "board.play_controls", "pin": "axes", "value": 4278190209}
```

Library hosts call `bh_board_set_axes` with `BH_BOARD_AXES(x, y, left, right)`.
It returns `BH_BOARD_UNSUPPORTED` on a board without this port.

Run `python -B tests/test_aica.py` and `python -B tests/test_play_axes.py` with
`BOOTHUSH_EXE` set, and the native test `board_aica`.
