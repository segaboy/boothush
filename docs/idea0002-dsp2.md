# IDEA-0002 v6 SNES cartridge DSP-2

The 68000 bridge exposes two byte addresses for `snes.addon_dsp2`. Use
`$442000` for data (DR) and `$442001` to read status (SR). These stand for
the selects on cartridge SHVC-1B5B-01, where banks `$20–$3F` decode data at
`$8000–$BFFF` and status at `$C000–$FFFF`. The cartridge processor is
independent of the SNES sound DSP.

## Command protocol

Write `0F` to DR to start the command processor. Write each command and
all its parameters as a sequence of bytes to DR. Read its entire result
from DR before starting another command. Only the low nibble of a command
byte selects the operation. The upper nibble of each packed bitmap byte
is the left pixel. Arithmetic values use little-endian order.

| Command | Parameters after the command | Result |
|---|---|---|
| `01` | 32 packed bytes for an 8×8 tile | 32 SNES 4 bpp planar bytes |
| `03` | Color index in the low nibble | Sets the transparency key |
| `05` | Count N, then N background bytes, then N foreground bytes | N bytes, substituting the background where a foreground pixel equals the key |
| `06` | Count N and N bitmap bytes | N bytes with pixel order reversed |
| `07` | Two 32-bit integers | Four-byte sum modulo 2³² |
| `08` | Two 32-bit integers | Four-byte difference, first minus second modulo 2³² |
| `09` | Two 16-bit integers | Nominal unsigned four-byte product |
| `0F` | None | Start or synchronize at a command boundary, no output |

For a small guest probe, write `0F 03 0A 05 02 12 34 A7 8A`. The key A
selects background pixels 1 and 4, so the two DR reads should yield
`17 84`. Repeat with the key 7 and expect `A2 8A`. With the processor
already started, write `09 34 12 03 00` and expect `9C 36 00 00`.

## Evidence and limits

The synchronous model sets only RQM in SR (`$80`). It does not simulate
the NEC processor, the embedded program, busy intervals or DMA. SR reads
do not advance a packet. Valid counts are 1 through 255. A zero count,
unknown opcode, command before startup, SR write, unexpected DR read or
write while output remains increments `rejected`. An unexpected read
yields `$FF` and leaves the packet intact. These are board policies for
malformed transfers. To start another packet after an unsupported opcode,
do not send that command's payload.

`devices["snes.addon_dsp2"]` reports `data_reads`, `data_writes`,
`status_reads`, `commands` and `rejected`. The DR counters include
rejected DR accesses. The command count increases upon receipt of the
final operand or a standalone sync byte. A command count alone does not
establish that a guest consumed the result. Inspect the guest's output
bytes as well.

The model follows [Martin Korth's Fullsnes](https://problemkaputt.de/fullsnes.htm)
for register selection, RQM, operation IDs and command mirrors,
[Overload's interface tables](https://www.crazysmart.net.au/dsp/dsp2.html)
for startup and operand counts, and the [SNESdev tile description](https://snes.nesdev.org/wiki/Tiles)
for the two pairs of bitplanes. All transfer and arithmetic code is original.
Fullsnes flags a hardware multiplication bug. The model omits that quirk
and rejects `0D` scaling because the source-pixel selection rule remains
unverified. No physical DSP-2 has been tested here.

Run the original cartridge probes from a checkout with `BOOTHUSH_EXE`
pointing to the current build.

```powershell
python -B -m unittest discover -s tests -p test_idea0002_dsp2_mbc7.py -v
```
