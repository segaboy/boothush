# IDEA-0002 Missing Commercial Add-On & Enhancement Chip Inventory (Target: `idea0002-full-v6`)

> **Policy**: **Official period commercial silicon only** — no homebrew/aftermarket expansions (e.g., no SNES MSU-1, no ColecoVision Super Game Module).

Already implemented & live-proven in `idea0002-full-v5` (24 add-on chips/modules):
- **Genesis**: `genesis.addon_svp` (SSP1601), `genesis.svp_dram_128k`
- **SNES**: `snes.addon_superfx` (GSU-2), `snes.superfx_ram_64k`, `snes.addon_dsp1` (DSP-1B), `snes.addon_cx4`, `snes.addon_sa1`, `snes.sa1_iram_2k`, `snes.addon_sdd1`, `snes.addon_st018` (ARMv3), `snes.st018_ram_16k`, `snes.addon_spc7110`
- **NES**: `nes.addon_vrc6`, `nes.addon_vrc7` (YM2413 OPLL), `nes.addon_sunsoft5b` (YM2149F), `nes.addon_n163`, `nes.addon_mmc5`, `nes.mmc5_exram_1k`
- **Atari 2600**: `atari2600.addon_dpc` (Pitfall II), `atari2600.addon_sara_ram_128b`
- **Master System**: `sms.addon_ym2413` (FM Sound Unit)
- **Expansion RAM Carts**: `n64.addon_expansion_rdram_4m`, `saturn.addon_ram_cart_4m`, `pce.addon_arcade_ram_2m`

---

## Tier 1 — Remaining Official Super NES Enhancement Chips (12 commercial chips/modules)

Completes **100%** of Wikipedia's *List of Super NES enhancement chips*:

1. **Super FX GSU-1 (MARIO CHIP 1)** — Argonaut 16-bit RISC @ 10.74 MHz (*Star Fox*, *Stunt Race FX*)
2. **NEC DSP-2** — µPD77C25 @ 8 MHz (*Dungeon Master* bitmap-to-planar conversion & scaling)
3. **NEC DSP-3** — µPD77C25 @ 8 MHz (*SD Gundam GX* bitstream decompression & 2D matrix)
4. **NEC DSP-4** — µPD77C25 @ 8 MHz (*Top Gear 3000* track perspective projection)
5. **SETA ST010** — NEC µPD96050 @ 10 MHz (*F1 ROC II* racing physics & opponent AI)
6. **SETA ST011** — NEC µPD96050 @ 15 MHz (*Hayazashi Nidan Morita Shogi* AI)
7. **Toshiba OBC1** — Object Buffer Controller 1 (*Metal Combat: Falcon's Revenge* OAM sprite helper)
8. **Sharp S-RTC** — Real-Time Clock (*Daikaijuu Monogatari II*)
9. **Epson RTC-4513** — Companion Real-Time Clock paired with SPC7110 (*Tengai Makyou Zero*)
10. **Sharp ICD2** — *Super Game Boy 1/2* SNES↔DMG bridge ASIC
11. **BS-X Satellaview MCC + 512 KiB PSRAM** — Memory & Clock Controller + broadcast download PSRAM
12. **MegaChips MX15001TFC** — *Nintendo Power* SF Memory Cassette flash memory controller

---

## Tier 2 — Classic Commercial Expansion Audio, Speech, RAM & Coprocessors (14 items)

1. **NES / Famicom Disk System — Ricoh RP2C33 + 32 KiB PRG-RAM** (64-step wavetable + phase-modulation synth + 32 KiB RAM)
2. **NES / Famicom — NEC µPD7756C ADPCM Speech** (*Jaleco JF-13 / SS88006* & *Bandai* voice carts)
3. **NES / Famicom — Nintendo MMC3 (TxROM)** (hardware scanline IRQ + PRG/CHR bank controller)
4. **Atari 7800 — On-Cartridge POKEY (CO12294)** (*Ballblazer*, *Commando*)
5. **Atari 2600 — Starpath Supercharger (6 KiB RAM + loader ASIC)** (*Escape from the Mindmaster*, *Dragonstomper*)
6. **Atari 2600 — CBS RAM Plus (256 B FA)** (*Tunnel Runner*, *Mountain King*)
7. **Intellivision — Intellivoice (GI SP0256-012 Narrator + SPB640 FIFO)** (*Space Spartans*, *B-17 Bomber*)
8. **Intellivision — ECS (GI AY-3-8917 2nd PSG + 2 KiB RAM)** (doubles Intellivision to 6 tone channels)
9. **Odyssey 2 — "The Voice" (GI SP0256-019)** (*Killer Bees*, *K.C.'s Krazy Chase*)
10. **Odyssey 2 — C7420 Home Computer Module (Z80A @ 3.58 MHz + 16 KiB RAM)**
11. **PC Engine — CD-ROM² Oki MSM5205 ADPCM + 256 KiB Super System Card RAM** (*Castlevania: Rondo of Blood*)
12. **PC Engine — Street Fighter II' HuCard Mapper + Populous 32 KiB HuCard RAM**
13. **Sega Genesis — Sonic & Knuckles Lock-On Mapper (315-5779)**
14. **ColecoVision — Official Expansion Module #3 ADAM (64 KiB RAM + Motorola 6801 I/O MCUs)**

---

## Tier 3 — 32/64-Bit CD, MPEG, Protection & Smart-Memory-Card Coprocessors (11 items)

1. **Dreamcast — VMU (Sanyo LC8670 8-bit CPU + 128 KiB Flash + 48×32 LCD + Tone Buzzer)**
2. **PlayStation 1 — PocketStation (ARM7T 32-bit CPU @ 7.99 MHz + 2 KiB SRAM + 128 KiB Flash)**
3. **Sega Saturn — MPEG / Video CD Card (Hitachi SH-1 + MPEG-1 Video/Audio Decoder)**
4. **Sega Saturn — 1 MiB RAM Cart (HSS-0150) & 512 KiB Backup RAM Cart**
5. **3DO — Full-Motion Video (FMV) Cartridge (C-Cube CL450 MPEG-1 Decoder)**
6. **Atari Jaguar — Jaguar CD "Butch" ASIC** (CD interface + Cinepak helper)
7. **Nintendo 64 — 64DD (LEO ASIC + RTC + 4 MiB Disk Buffer)**
8. **Nintendo 64 — Voice Recognition Unit (VRU)**
9. **Neo Geo — NEO-SMA** (P-ROM decryption & banking ASIC, *KOF '99*)
10. **Neo Geo — NEO-PVC** (P-ROM decryption & banking ASIC, *Metal Slug 5*)
11. **Neo Geo — NEO-CMC & NEO-PCM2** (C/S-ROM & V-ROM audio banking/decryption ASICs)

---

## Tier 4 — Commercial Handheld Cartridge Enhancement, RTC & Sensor Chips (7 items)

1. **Game Boy / GBC — MBC3 + Real-Time Clock (RTC)** (*Pokémon Gold/Silver/Crystal*)
2. **Game Boy / GBC — MBC7 + ADXL202E 2-Axis Accelerometer + 256 B EEPROM** (*Kirby Tilt 'n' Tumble*)
3. **Game Boy / GBC — Hudson HuC3 (RTC + Infrared + Cartridge Buzzer)** (*Robopon*)
4. **Game Boy / GBC — Bandai TAMA5 (RTC + MCU)** (*Tamagotchi 3*)
5. **Game Boy / GBC — Pocket Camera (Mitsubishi M64282FP 128×128 CMOS Sensor + MAC-GBD)**
6. **WonderSwan Color — Bandai 2003 Mapper + Seiko S-3511A RTC**
7. **WonderSwan / Pocket Challenge V2 — Benesse KARNAK ADPCM Mapper**
