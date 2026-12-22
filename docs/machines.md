# BootHush machine files

A **.bhm** is a UTF-8 JSON object describing one virtual mainboard.
The current version is `boothush.machine.v1`. Programs and persistent data
travel separately. The CLI and the [C host API](board-api.md) resolve the
same files at open time. No emulator recompilation is needed to change a
combination of existing parts.

## Contract for a board editor

1. Let the user pick a trusted reference lock. Run
   `boothush --board-catalog boards/idea0002-full-v17.lock.json`.
   Parse stdout as `boothush.catalog_view.v1`. Retain `lock_sha256` as
   the inventory fingerprint. Do not use the hash of the prettified file.
2. Group `instances` by `donor_id`, using `donors[].name` for labels.
   Keep board helpers in a separate group. Use `instance_id` as the value
   behind a checkbox. Read `role`, `model`, `backend_kind`, `requires`,
   `clock_hz`, `bus_width_bits`, `endianness` and the memory capacities
   from the result. Fields vary by device. Distinguish subfunctions and
   the parent chip. A boot candidate needs `programmable`, `implemented`
   and an enabled socket. A registered backend may implement only a subset.
3. Generate a document conforming to the [JSON Schema](boothush.machine.v1.schema.json).
   Keep the base path relative to that file when possible. Validate a
   temporary sibling with `boothush --board-validate FILE.bhm`. The
   [Python SDK](machine-sdk.md) handles these steps and refuses overwrites.
4. Display `summary.auto_added`, `summary.address_maps`, `summary.player_io`,
   `summary.supported_instance_ids`, `summary.unsupported_instance_ids`
   and the effective `lock_sha256`. Explain extra chips and disconnected
   parts. Return code 2 means the user must correct the request. Show
   `error_code`, `error`, `dependency_chain` and `remedies` where present.
5. For an exported build, use
   `boothush --board-resolve FILE.bhm --output FILE.lock.json`.
   The result is a self-contained `boothush.board_lock.v1` using the
   existing canonical SHA-256 rules. Pass the lock or the machine as
   `--machine custom --board FILE --images images.json --ticks 50000 --timeout-ms 10000`.
   Use `--strict-full` when every installed entry needs a backend.
   The resolved board hash must equal `board_lock_sha256` in the image
   manifest. A successful resolution verifies structure and connectivity.
   Check actual guest work separately with bank reads, counters and captures.

For example, this document selects two parts and adds a virtual display and
controller on an unused port. Place it alongside the base lock.

```json
{
  "schema_version": "boothush.machine.v1",
  "base": "idea0002-full-v17.lock.json",
  "base_sha256": "ccd62e0b46571c147eb3a003a2752845d5a98f9e26393ccba72623d0a9082c54",
  "board_id": "example.ship",
  "hardware": ["atari7800.cpu_6502c", "dreamcast.main_ram_16m"],
  "player": {
    "cpu": "atari7800.cpu_6502c",
    "memory": "dreamcast.main_ram_16m",
    "offset": 65536,
    "port": 24576
  }
}
```

## Fields

| Field | Meaning |
| --- | --- |
| `schema_version`, `base`, `hardware` | Required. Supply a reference lock path and either a unique list of instance IDs or the literal string `"all"`. A base must be a lock, preventing machine-file recursion. |
| `base_sha256` | Optional lowercase canonical digest. The SDK pins this by default. A changed base then fails until deliberately accepted. |
| `donors` | Add every installed component from these donor IDs. Use `hardware: []` for donor-only requests. With `"all"` the donor list must be absent or empty. |
| `board_id` | Optional 1–96 characters from ASCII letters, digits, dot, underscore and hyphen. Defaults to `custom` on a subset. |
| `console` | Optional identity for grouping games under a named console. Include both `id` and `name`. See [console identity](#console-identity). |
| `boot_cpu` | Explicit installed processor ID. A single requested CPU is inferred. Use an explicit boot CPU for a multi-processor board. The full board defaults to its original boot socket. |
| `memory` | List of `{"id":"…","bytes":65536}` entries. Each RAM or ROM bank can be sized once, between one byte and 128 MiB. A cap reduces usable bytes. An expansion changes modeled capacity and marks physical layout unresolved. |
| `wiring` | `auto` by default. `explicit` keeps chip dependencies and uses only the supplied windows and optional player port. |
| `windows` | CPU address windows described below. A custom CPU/target pair replaces the inherited windows and route for that pair. Supply each desired alias explicitly. |
| `player` | Optional [input and display port](machine-player.md) with a CPU, writable memory, byte offset and port address. Omit `video` for RGB332 or select `"pce_genesis"` for paired video. |

Unknown keys, duplicate JSON keys, duplicate IDs within a list, disabled or
unknown selections, and fractional numeric fields are rejected. Use JSON
integers in decimal. Lists have at most 1,024 entries, except widths which
take at most three. Keep the sum of usable stores within 512 MiB. Machine
and manifest files are trusted developer inputs and can reference local
files. Do not expose arbitrary path selection to untrusted clients.

### Console identity

For a family of games, add a top-level field such as
`"console": {"id": "org.example.starboard", "name": "Starboard"}`.
Use the same stable ID across the family. You can change the display name
without rebuilding the guest images.

- `id` takes 1–128 lowercase ASCII letters, digits, periods, underscores
  or hyphens. Start with a letter or digit. Avoid consecutive periods
  and a trailing period. Both are invalid.
- `name` takes 1–128 Unicode code points in UTF-8. Include at least one
  non-whitespace character. C0 and C1 control codes and DEL are invalid.

`--board-validate` returns this object as `summary.console` when present.
The resolved hardware lock excludes it, so adding, changing or removing
the console identity leaves `lock_sha256` unchanged, including for
`"hardware": "all"`. Continue to use the lock hash for image compatibility.

## Wiring rules

The resolver closes the chip dependencies, adds reference executable stores
for selected processors in automatic mode, then retains applicable routes,
address decoders and windows. It checks the result with the same validator
used for locked boards. A selected device can remain unconnected if the
inventory has no matching route. Use manual windows for new connections.
The bus never translates one chip's instruction set or device protocol
into another. Declare the intended protocol in the guest.

- A single selected foreign writable bank on a 6502-family boot socket
  replaces its ordinary executable RAM aperture. A dependency such as SNES
  work RAM can remain installed without an aperture. The first 16 KiB or
  less is directly mapped at zero. Larger banks use 16 KiB pages at
  `$8000`, selected at `$7ff0`. The NES retains its PRG ROM at `$8000`
  and pages 4 KiB at `$6000`, or 2 KiB at `$7000` if the former range
  conflicts with an inherited device. Page zero aliases the fixed store.
- Selected Genesis FM and PSG ports on a 6502 boot CPU default to
  `$7f00–$7f03` and `$7f11`. Declare the clock owner using
  `extra_audio_ids` on the guest image as in [the examples](../examples/machine_guests.py).
  For the NES use the `nes.boot_rom_32k` image. The native APU, if installed,
  is implicit. A competing clock owner or missing writable byte port fails
  to load. The existing Genesis Z80 and 68000 paths remain available.
- V10–v17 graphics and local coprocessor contracts require specific fixed
  sockets. Selecting a device such as PowerVR2 automatically brings in its
  coupled processor and display group. Review the added parts. The generic
  player port cannot coexist with the original ARM controller mapping.
- Auto wiring shortens a simple direct aperture at offset zero for a
  smaller bank. Larger capacity does not widen an existing address bus.
  Supply additional windows for expanded space. Fixed cartridge sizes,
  alias masks, reset vectors and display buffer requirements still apply.

### PC Engine waveforms

For `pce.psg_huc6280`, select a channel from 0 through 5 at port offset
`$00`. Write `$40` then `$00` to `$04` to silence the voice and rewind its
write address. Write 32 unsigned samples to `$06`. Each write stores the
low five bits and advances the address modulo 32. Set the 12-bit period at
`$02` (low byte) and `$03` (high nibble). Write `$80` plus the level (0 to
31) to `$04` to play the loop. Select a different channel to load a second
instrument. The [guest audio test](../tests/test_machine_audio.py) checks
the output of both channels in the WAV capture and playback stream.

This model uses mono output, linear levels and the existing approximate
pitch clock. Waveform writes require both playback and direct-data mode
off. Direct sample playback, stereo balance, noise and LFO are outside
this model. Channels with no uploaded samples retain their original
diagnostic tone. Other donors using `wavetable_psg` keep their own behavior.

### Explicit examples

This configuration keeps 2 MiB of Dreamcast RAM on the Atari CPU,
maps 4 KiB of it at reset, then pages the bank in 8 KiB increments
through a second aperture. Both CPU addresses can refer to the same bytes.

```json
{
  "schema_version": "boothush.machine.v1",
  "base": "idea0002-full-v17.lock.json",
  "hardware": ["atari7800.cpu_6502c", "dreamcast.main_ram_16m"],
  "memory": [{"id":"dreamcast.main_ram_16m","bytes":2097152}],
  "wiring": "explicit",
  "windows": [
    {"cpu":"atari7800.cpu_6502c","target":"dreamcast.main_ram_16m","base":0,"size":4096,"access":"rwx"},
    {"cpu":"atari7800.cpu_6502c","target":"dreamcast.main_ram_16m","base":16384,"size":8192,"selector":8192,"wait":2}
  ]
}
```

| Window field | Contract |
| --- | --- |
| `cpu`, `target` | Required installed master and endpoint IDs. Share a physical bank by mapping it from multiple CPUs. |
| `base`, `size` | Required starting byte address and positive byte length. Use unsigned 32-bit quantities. Keep ranges inside the CPU's address space. Overlap is rejected per master. |
| `offset` | Byte offset into memory, default zero. Non-memory registers cannot be shifted with this field. |
| `access` | `r`, `w`, `rw` (default), `rx` or `rwx`. ROM cannot be writable. Cover the boot vector with executable memory. |
| `widths` | Unique subset of 1, 2 and 4 byte transfers, default `[1]`. A device and CPU must also support the requested operations. |
| `wait` | Extra modeled wait states, default zero, maximum 65,535. |
| `selector` | Address of a separate two-byte, master-endian page register. After `offset`, usable storage must divide into 1–65,536 whole pages of `size` bytes. Selection starts at zero. An access to an invalid page faults. |

See [mips-16bit.bhm](../boards/mips-16bit.bhm) for five shared memory
windows and [all-chips.bhm](../boards/all-chips.bhm) for a lossless
reference selection. Selecting `"all"` without overrides returns the exact
base lock. Existing `boothush.selection.v1` catalog builds remain supported
by `--board-resolve`.

## Genesis and TurboGrafx-16

Use the [v18 lock](../boards/idea0002-full-v18.lock.json) for the HuC6270
and HuC6260 models. To verify the checked-in catalog, selection, lock and
generated files from a source checkout, run this after building BootHush.

```powershell
$bh = 'out/windows/boothush.exe'
python -B scripts/generate_idea0002_v18.py --boothush $bh --check
```

To create a fresh set instead, replace `--check` with `--out-dir out/v18`.
The generator reads v17 and refuses to overwrite differing files. Existing
v17 machines keep their original fingerprints.

Save this as `paired.bhm` beside the v18 lock. Both complete donors are
selected. The 68000 can load TurboGrafx-16 VRAM at `$220000`, set colors at
`$230000` and drive the Genesis VDP at its inherited `$c00000` port. The
HuC6280 controls scrolling at `$e000`. Both processors see the same VRAM.

```json
{
  "schema_version": "boothush.machine.v1",
  "base": "idea0002-full-v18.lock.json",
  "base_sha256": "4cd8e3703e81e8580cb5f8945a550abac7e1365384e48f4f65a961bc67b88b6e",
  "hardware": [],
  "donors": ["genesis", "pce"],
  "boot_cpu": "genesis.cpu_m68000",
  "windows": [
    {"cpu":"genesis.cpu_m68000","target":"pce.vram_64k","base":2228224,"size":65536,"widths":[1,2,4]},
    {"cpu":"genesis.cpu_m68000","target":"pce.vce_huc6260","base":2293760,"size":8},
    {"cpu":"pce.cpu_huc6280","target":"pce.vdc_huc6270","base":57344,"size":4}
  ],
  "player": {
    "cpu": "genesis.cpu_m68000", "memory": "genesis.svp_dram_128k",
    "offset": 0, "port": 5242880, "video": "pce_genesis"
  }
}
```

Run `& $bh --board-validate boards/paired.bhm` if using the checkout's
`boards` folder. Bind your guest images to the resulting board hash. See
[paired video](machine-player.md#paired-video) for the register and timing
contract. Selecting both donors alone leaves the default player mode intact.

## Two boards named v18

Two boards were developed in parallel as `idea0002-full-v18`. Both are
frozen, and their lock hashes tell them apart.

| Files | Lock hash | Adds to v17 |
| --- | --- | --- |
| [`boards/idea0002-full-v18.*`](../boards/idea0002-full-v18.lock.json) | `4cd8e370...` | TurboGrafx-16 video |
| [`boards/raster-v18/`](../boards/raster-v18/idea0002-full-v18.lock.json) | `3ffda29e...` | 25 raster and DMA devices |

V19 extends the raster board and does not include the TurboGrafx-16 video
mode. A machine always names its base by path and hash, so neither board
can stand in for the other.

## Selecting the raster board

[All chips v18 raster](../boards/raster-v18/all-chips-v18.bhm) adds 50 register
apertures and 76 routes. Start with `raster-v18/idea0002-full-v18.lock.json` for
these functions, or with `idea0002-full-v19.lock.json` for the
[auxiliary buses](auxiliary.md) as well.
The existing `all-chips.bhm` remains pinned to v17. Use the
[raster register guide](raster.md) for the per-device formats. Automatic
selection adds the local RAM and the shared display group. An instance
can be registered without executing commands in a particular program.
Existing guests continue to require their original lock hashes.

## Growing the inventory

The file format has no enumeration of donors, chips or CPU generations.
A generator must refresh its inventory when the base hash changes. Keep
the current lock for released software and create a new version of the
reference lock when adding a device. A project can then opt in by changing
the base, reviewing wiring, and rebuilding its image manifest. A future
486 would need a CPU adapter, reset and bus behavior, an image loader,
scheduler integration and instruction tests before it could be advertised
as executable. A JSON entry alone supplies none of that behavior.

The [validation tests](../tests/test_machine_validation.py) exercise a
new donor using an existing memory backend, explicit wiring, dependency
and hash failures, memory limits and a non-Genesis 68000 reset. The
[example tests](../tests/test_machine_examples.py) exercise actual guest
communication. These are tests of the BootHush models, without claims of
cycle accuracy or electrical compatibility between physical chips.
