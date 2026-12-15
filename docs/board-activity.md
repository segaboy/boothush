# Board activity and offscreen capture

The custom board runner can report CPU and memory activity without sending
the guest extra input, issuing bus reads or changing the scheduler. An
optional Windows display shows one snapshot per guest frame publication.
Use the CPU lights to spot bursts of work. Use a controlled replay or an
altered input to establish what that work actually changed.

## Live and headless use

A launch command with `--play-window --dashboard` opens the instruments beside
the 4:3 game. F2 hides or restores the panel. Page Up and Page Down cycle
additional rows. F11 switches the window size. All are host controls. The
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
| `--dashboard-bmp FILE` | Headless Windows capture of the last publication, with the 320×240 RGB game shown at 4× beside the 640×960 panel. A game frame must have been published. |
| `--dashboard-frames DIR` | Windows panel only. Requires `--video-fps` and `--evidence`. The first sample `000001.bmp` pairs with `frames/frame_0000.ppm`. Each sample holds the latest publication, including during level loads. Before the first publication, the panel shows boot state. |
| `--dashboard-labels FILE` | Optional UTF-8 JSON object with up to 512 entries in 64 KiB. Use with any of the activity outputs, including the live panel. |
| `--long-audio` | Up to 30 seconds of 44.1 kHz stems with evidence, unchanged from the previous limit. |
| `--extended-audio` | Up to 60 seconds of stems with evidence, including the NES APU. Increases the video sample limit from 1,200 to 1,800. Select only one audio option. |

Disk usage can be substantial. At 30 samples per second a minute of panel BMPs
alone needs about 4.12 GiB. Check the reported dropped frames, per-stem missing
samples and stop condition before claiming full-length coverage. Captures
use the Windows fonts available on the host. Compare guest evidence across
runs, since identical guest bytes need not produce identical GDI lettering.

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
and checks counts and Windows BMP dimensions. Run it through the normal
`boothush` CTest target. The C++ test is the separate `board_activity` target.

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
