# IDEA-0002 Custom Board Hardware Specification (`idea0002-full-v1`)

The specification below describes v1. [V6](idea0002-v6-sources.md) has a
36-source sound bus. [V7](idea0002-music.md) preserves that catalog and
adds two byte-wide command latches at 68000 addresses 0x4000B0 and
0x4000B4. These route score messages to the existing Neo Geo and NGPC Z80s.
See the [generated v7 contract](../boards/idea0002-full-v7.generated.json).

## Overview & Locked Identity

- **Board ID**: `idea0002-full-v1`
- **Canonical Lock File**: [idea0002-full-v1.lock.json](../boards/idea0002-full-v1.lock.json)
- **Canonical Lock SHA-256**: `20dbc5d44fc59fcf8d2c3e05024cebdb939fa7b1f751b1b3b51e0c708ce24a2c`
- **Catalog**: [catalog.json](../boards/catalog.json) (26 donor assemblies: mainstream home consoles from Atari 2600 through Sega Dreamcast, distinct Sega CD and 32X expansion silicon, and mainstream LCD handhelds through WonderSwan Color; Vectrex, Tiger-style LCDs, Jaguar CD, and cartridge coprocessors explicitly documented in `selection_policy`).
- **Generated Guest Contract**: [idea0002-full-v1.generated.h](../boards/idea0002-full-v1.generated.h), [idea0002-full-v1.generated.json](../boards/idea0002-full-v1.generated.json)
- **Implementation & Participation Ledger**: [idea0002-full-v1.ledger.json](../boards/idea0002-full-v1.ledger.json) (166 immutable hardware instances; 79 implemented backends including all 63 physical memory banks, 5 programmable CPUs, 3 audio blocks, 3 display functions, and 6 support helpers; 87 unimplemented backends; 11 logical memory banks flagged `physical_layout_resolved: false`).

## Active Multi-Clock Execution Topology (Gates B–D)

Multi-master scheduling uses exact `__uint128_t` rational timestamps (`cycles / clock_hz`) with deterministic tie-breaking and zero clock drift.

| Master / Device | Clock (Hz) | Bus Width / Endian | Implemented Backend | Local / Modeled Role |
|---|---|---|---|---|
| `genesis.cpu_m68000` (Boot CPU) | 7,670,454 | 16-bit Big | Independent Moira adapter (`m68000_moira`) | Boot coordinator, 6507 latch consumer, Quake PVS/R_MarkLeaves worker, VDP/SPC700 dispatcher |
| `atari2600.cpu_6507` | 1,193,182 | 8-bit Little (13-bit addr) | `Cpu6502` (`cpu_6507`) | RIOT SWCHA sampler, RIOT RAM state/seq, cartridge output latch, timed TIA HUD & ratchet audio |
| `snes.cpu_spc700` | 1,024,000 | 8-bit Little | `Spc700Cpu` (`snes_spc700`) | 64 KiB ARAM sound driver, opposite-direction CPUIO0..3 handshake, S-DSP voice/echo control |
| `nes.cpu_2a03` | 1,789,773 | 8-bit Little | `Cpu6502` (`cpu_6502`) | Verified on `fixture-nes-dreamcast-16m` 11-bit banked SDRAM execution |
| `genesis.vdp_315_5313` | 13,423,294 | 16-bit Big | `GenesisVdp` | 320×224 Plane A 4bpp tiles (64 KiB VRAM) + 9-bit BGR CRAM (128 B) |
| `atari2600.tia_co10444` / `tia_audio` | 3,579,545 / 31,400 | 8-bit | `Atari2600Tia` | Real `WSYNC` 16-line HUD scanlines + poly4/5/9 audio synth (44.1 kHz stem) |
| `snes.dsp_sdsp` | 32,000 | 8-bit | `SnesDsp` | 8-voice BRR sample decoder + ARAM echo ring (44.1 kHz stem) |

## Provisional 68000 Address Map (Departures from Stock Genesis Documented)

| Inclusive Range | Target / Helper | Widths / Lane / Waits | Notes |
|---|---|---|---|
| `0x000000–0x01FFFF` | `genesis.boot_rom_128k` via `board.addr_decoder_m68k` | 1/2/4 B, RO, Exec, 0 waits | Custom board boot ROM + 8-byte reset vectors (`init_sp`, `init_pc`). Writes fault (`write_to_readonly`). |
| `0x100000–0x10FFFF` | `genesis.work_ram_64k` via `board.addr_decoder_m68k` | 1/2/4 B, RWX, 0 waits | Single physical 64 KiB backing store (stock Genesis maps at `0xFF0000`). |
| `0x200000–0x20FFFF` | `dreamcast.main_ram_16m` via `board.bank_sel_m68k_xfer` | 1/2/4 B, RW, 2 waits | 64 KiB banked window into 256 pages of Dreamcast 16 MiB SDRAM; bank reg at `0x400010`. |
| `0x300001,3,5,7` | `snes.cpu_spc700` via `board.bridge_m68k_to_spc700` | 1 B odd lane ONLY, RW, 4 waits | Odd byte lanes map to CPUIO0..3. Even lane or word/long accesses fault before side effects. |
| `0x400001,3,5` | `board.bridge_2600_to_m68k` | 1 B odd lane ONLY, RW, 2 waits | `+1` data, `+3` status (`ready | (seq<<4)`), `+5` ack for 6507 cartridge-side latch (`$0F80/$0F81`). |
| `0x400010–0x400011` | `board.bank_sel_m68k_xfer` | 1/2 B, RW, 1 wait | Transfer bank index selector (`0..255`). |
| `0xC00000–0xC00007` | `genesis.vdp_315_5313` | 2/4 B, RW, 1 wait | Data (`+0/+2` mirror) and Control (`+4/+6` mirror) ports. |

## Output Contracts

- **Compositor (`board.display_compositor`)**: Lossless 320×240 RGB24 PPM (`frame.ppm`) combining Genesis VDP rows `0..223` and horizontally doubled timed Atari 2600 TIA HUD rows `224..239`, plus per-layer `frame_vdp_layer.ppm` and `frame_tia_layer.ppm`.
- **Audio Mixer (`board.audio_mixer`)**: Synchronized lossless 44.1 kHz 16-bit mono WAV stems (`stem_atari2600_tia_audio.wav`, `stem_snes_dsp_sdsp.wav`) and integer-saturated `mix.wav`, with single-source `--mute-audio` preserving identical CPU/bus traces.
