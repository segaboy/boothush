# IDEA-0002 Operator Guide

## Guest-only regression

Use a fresh output directory. With LLVM-MinGW Clang, Ninja, Python and CMake on PATH,
run the following from the checkout.

```powershell
cmake -S . -B out/idea0002-audit-v6 -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DBOOTHUSH_GUEST_ONLY=ON
cmake --build out/idea0002-audit-v6 -j 5
ctest --test-dir out/idea0002-audit-v6 --output-on-failure -j 4
```

The default build retains the three historical host references. The guest-only
suite excludes these and adds a preflight to reject a stale host WAD helper.
See [Linux build](linux-build.md) for the GNU Make equivalent.

## Custom machine evidence

The manifest lists all loaded segments in order in `guest_image_segments`.
The legacy per-bank hash refers to the last image. A segment's optional `sha256`
pins the source bytes. Keep the loaded segments, replay hash and ordered
`applied_overlays` together when comparing runs. An overlay modifies the
emulated bank before reset. Source files stay unchanged.

The CLI rejects unknown mute targets, invalid pin values and out-of-bank probes.
Use up to 128 overlays and 128 inspections per run, 1 through 4,096 bytes per
inspection. Resident bank storage is limited to 512 MiB. Use a new evidence
directory per run. An output error invalidates the run, including partial files.

Timed video samples start at frame 1. The target for sample n is
`ceil(n * 1000000000 / fps)` ns. Each record gives requested and observed
guest nanoseconds and the PPM name and hash. This samples the compositor at
a scheduler boundary. It does not imply synchronized donor VBLs. Check
`video.dropped_frames` after the 1,200-frame retention limit and inspect the
audio stem source, expected, dropped and padded sample counts. A zero final
clip count alone says nothing about the accuracy of the synthesis.

An address window for a cartridge math unit or console DSP may explicitly set
`register_layout` to `master-endian-v1` for register access in master byte
order. Legacy windows retain their existing lane conventions. Memory banks
remain byte-addressable storage. Wait states are expressed in master cycles.
CPU instructions and device interfaces model subsets of the physical parts.

## CLI Reference

```powershell
# Resolve a selection into a canonical SHA-256 locked board definition
& $bh --board-resolve boards\idea0002-full-v1.selection.json --output out\new.lock.json

# Validate a locked board and inspect resolved-vs-supported backend counts
& $bh --board-validate boards\idea0002-full-v1.lock.json --report out\validation.json

# Run a guest image manifest on a locked board with scheduled input and full evidence capture
& $bh --machine custom --board boards\idea0002-full-v1.lock.json `
  --images out\guest\images.json --input out\replay.json `
  --ticks 120000 --timeout-ms 20000 --evidence out\run_a `
  --inspect-bank genesis.work_ram_64k:0:84

# Causal falsification controls
# 1) Single-source audio mute (identical CPU/bus trace, muted source stem peak = 0):
& $bh --machine custom ... --mute-audio snes.dsp_sdsp --evidence out\run_mute_sdsp
# 2) Controlled memory byte overlay (e.g. flip 1 bit in Area A PVS in Dreamcast SDRAM Bank 1):
& $bh --machine custom ... --overlay dreamcast.main_ram_16m:0x10000:01 --evidence out\run_1bit
# 3) Strict full-board gate (exits 1 with missing_backend while unimplemented devices remain):
& $bh --machine custom ... --strict-full
```

## Exit Codes

- `0`: Clean bounded completion (`resolved`, `valid`, or `tick_limit`).
- `1`: Guest/runtime failure (`bus_fault`, `cpu_fault`, `timeout`, `missing_backend`).
- `2`: Invalid configuration, hash mismatch (`lock_hash_mismatch` / `board_lock_sha256 mismatch`), bad reset vector, truncated image, or refusal to overwrite an existing output/evidence path.

## Reproducible End-to-End Driver & Verifier

```powershell
$bh = 'C:\Repos\boothush\out\idea0002-final\boothush.exe'
$ev = 'C:\Repos\boothush\out\idea0002-verify-' + [guid]::NewGuid().ToString('N').Substring(0,8)
python scripts\verify_idea0002.py --exe $bh --output $ev
```

The driver builds the guest images fresh from source, executes cold-boot repeat runs, Area A control, 1-bit PVS overlay, and single-source audio mutes, reconciles the participation ledger against the immutable 166-instance lock denominator, and writes `verified_ledger.json` and `verification_report.json` under `$ev`.
