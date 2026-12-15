# IDEA-0002 Operator Guide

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
