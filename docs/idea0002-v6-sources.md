# IDEA-0002 v6 research notes

The [proposed inventory](idea0002-missing-addons-inventory.md) contains **44 groups**. Several combine a controller, external memory and a peripheral. Others describe alternative revisions of the same product. Counting those groups as distinct chips, supported configurations or live execution results would overstate coverage.

This review covers period commercial hardware. Manufacturer manuals establish the interface or board named in each manual. Photographs identify components on the photographed specimen. Community descriptions provide testable hypotheses where primary documentation is missing. The BootHush guest tests below check the models. This review involved no physical measurements or firmware extraction. Earlier locks retain their original identities.

## Reproduce the combined diagnostic

Run from the repository root using a fresh directory and a BootHush executable built with custom board support. Substitute your executable path as needed.

```powershell
python ports/quake-idea0002/build_v6_diagnostics.py --out-dir out/v6-probe/guest --boothush out/idea0002-audit-v6/boothush.exe --evidence out/v6-probe/evidence
```

The [builder](../ports/quake-idea0002/build_v6_diagnostics.py) creates original images bound to the v6 lock and starts a 300,000-tick BootHush run with a ten-second emulator timeout. Read `run_manifest.json` in the evidence directory. The three masters are a 68000, a 6502C and a CP1610. [The regression](../tests/test_idea0002_v6_all_addons.py) checks cold replay, one changed first byte per direct RAM bank, synthetic tilt changes and two independent audio mutes.

- The 68000 latches the MBC7 tilt sample. Its X low byte selects MMC3 PRG page 2 or 5. The guest copies the page tag through OBC1, reverses its nibbles with DSP-2 and sets the seconds digit of the Sharp clock to 2 or 5. The first 22 work RAM bytes contain the four intermediate values, a 14-byte clock read and the completion marker `V6OK`.
- The guest separately reads the first byte of each of 13 direct RAM windows in address order, adds one modulo 256, writes the last byte and reads it back through MMC3 PRG RAM into 68000 work RAM offset `$100`. The direct apertures exercise storage only. Donor-specific disk, mapper and persistence behavior requires separate tests.
- Four active stems come from the Atari 7800 TIA and cartridge POKEY and the Intellivision base and ECS PSGs. A silent file for an inactive source carries no participation evidence. No one listened as part of this check. The synthetic inputs and storage transfers do not qualify a game or demonstrate hardware accuracy.

## Interfaces with concrete test vectors

### SNES OBC1 and its SRAM

Nintendo's [SHVC-2E3M PCB sheet](https://www.crazysmart.net.au/kindred/files/pcbs.pdf#page=29) shows U3, a 64 Kbit (8 KiB) SRAM, and U4, the OBC1. The SRAM window appears at `$6000–$7FFF` in banks `$00–$3F`, `$70–$71` and `$80–$BF`. [Retail board photographs](https://snescentral.com/pcbboards.php?chip=SHVC-2E3M-01) and the [OBC1 package record](https://snescentral.com/chips.php?chiptype=OBC1) corroborate the board identity. A custom board can expose one local window without reproducing the full cartridge decoder.

The register behavior below comes from Martin Korth's [Fullsnes, “SNES Cart OBC1 (OBJ Controller)”](https://patrickjohnston.org/ASM/ROM%20data/snestek.htm). That secondary reference marks several aspects uncertain. Addresses here use the SNES window.

| Port | Proposed observable behavior |
|---|---|
| `$7FF5` bit 0 | Select base `$7C00` with 0 or `$7800` with 1. Both workspaces share U3. |
| `$7FF6` | Select object index `i` from 0 through 127. |
| `$7FF0–$7FF3` | Read or write the byte at `base + 4*i + port - $7FF0`. |
| `$7FF4` write | Replace two bits starting at `2*(i & 3)` in `base + $200 + floor(i/4)`. Preserve the other six bits. |

For an independent check, start with `$A5` at `$7E00` and base `$7C00`. Writing 3 for object 1 must give `$AD` at the direct SRAM address. Object 127 uses `$7DFF` for lane 3 and bits 6–7 of `$7E1F`. Switching base moves those addresses to `$79FF` and `$7A1F`. Check both regions after switching back. Test packed writes through direct SRAM reads. A full-byte read at `$7FF4` is provisional. The effect of `$7FF7`, high index bits, SRAM gating, prefetch timing and battery retention needs separate evidence. These accesses prepare object data in cartridge RAM. They do not establish transfer to the PPU or sprite rendering.

### Game Boy MBC3 and clock

Nintendo's [Game Boy Programming Manual, chapter 8, sections 3.1–3.5, printed pages 216–220](https://files.nekoblog.org/uploads/pdf/39999184-GameBoy-Programming-Manual.pdf#page=216) describes the registers and 32.768 kHz external crystal. The [DMG-KGDU board records](https://gbhwdb.gekkio.fi/cartridges/DMG-KGDU.html) give production examples. The controller supports up to 2 MiB ROM and 32 KiB RAM. The number of connected ROM address lines is a board choice.

| Write range | Result |
|---|---|
| `$0000–$1FFF` | `$0A` enables RAM and clock access. Start with the gate closed. |
| `$2000–$3FFF` | Select a 16 KiB bank, `$01–$7F`, at `$4000–$7FFF`. Zero selects bank 1. The lower window stays on bank 0. |
| `$4000–$5FFF` | Map an 8 KiB RAM bank (`$00–$03`) or a clock register (`$08–$0C`) at `$A000–$BFFF`. Clock registers hold seconds, minutes, hours, day low and day high, in order. |
| `$6000–$7FFF` | A 0 to 1 transition snapshots all five clock registers. Reads retain this snapshot until the next latch. Live counters continue while running. |

Day high has the ninth day bit at bit 0, halt at bit 6 and sticky carry at bit 7. Set day 511 at 23:59:59 and latch. Advance one guest second. Verify the old snapshot, latch again and check day zero, midnight and carry. Verify carry survives another second until explicitly cleared. Hold halt across a time advance and confirm the counters stay fixed. Check RAM bank isolation and gate closure independently.

The manual specifies a four-cycle delay between consecutive latch or counter accesses and leaves factory clock values undefined. Initialize all counters explicitly. A zero epoch, elapsed modeled guest time, fixed-size ROM mirroring, the disabled bus value and a policy for invalid writes are model choices. A deterministic replay cannot demonstrate hardware bus timing, battery-backed persistence or oscillator drift.

### Sharp S-RTC

The [SHVC-LJ3R PCB sheet](https://www.crazysmart.net.au/kindred/files/pcbs.pdf#page=48) describes the cartridge aperture and the [SHVC-LJ3R-01 specimen](https://snescentral.com/pcbboards.php?chip=SHVC-LJ3R-01) shows U5. [Fullsnes, “SNES Cart S-RTC”](https://patrickjohnston.org/ASM/ROM%20data/snestek.htm) reports the nibble stream for setting and reading the time. Hardware reads use `$2800` and writes use `$2801`. The custom board's corresponding 68000 byte ports are `$442010` and `$442011`.

1. Send `E 4 D E 0`, twelve date and time nibbles, then `D`. Seconds, minutes, hours and day each take two decimal digits, units first. Use one hexadecimal month, two decimal year digits (units first) and a century nibble of 9 for 19xx or A for 20xx.
2. Read the availability marker `F`, then twelve time and date digits followed by the weekday. A new marker starts the next snapshot. For example, `9 5 9 5 3 2 8 2 2 0 0 A` sets 23:59:59 on Monday 28 February 2000. Reading the first marker before midnight and the digits afterwards must preserve that snapshot in BootHush. The next snapshot one second later gives Tuesday 29 February.

The exact control meanings, weekday numbering and transfer timing remain uncertain. [The model](../src/board_srtc.h) uses the low nibble, treats `E 4` as a reset to 2000-01-01 midnight, stages a date with `E 0` and begins reading with `D`. Sunday is 0. Elapsed whole guest seconds advance a Gregorian date within a repeating 1900–2099 range. There is no host time, battery persistence, open-bus simulation or alarm. Reads outside a transfer return zero. Invalid dates, interrupted writes and unknown commands increment `invalid_writes` and preserve the previous time. The marker captures all digits together. These are deterministic model choices pending hardware verification.

### SNES cartridge DSP-2

Overload's [DSP-2 interface tables](https://www.crazysmart.net.au/dsp/dsp2.html) document SHVC-1B5B-01 data at `$8000–$BFFF` and status at `$C000–$FFFF` within banks `$20–$3F`. The host sees the high status byte, including the RQM transfer request. This is independent of the console's audio S-DSP. Only register descriptions and command signatures inform this reference. No third-party implementation or embedded program is included.

An independent check for command `$01` follows the [SNES 4 bpp tile format](https://snes.nesdev.org/wiki/Tiles). For eight identical rows of packed pixels `01 23 45 67`, the low bit planes give eight pairs of `55 33` and the upper planes give eight pairs of `0F 00`. [Fullsnes, DSP2 commands](https://patrickjohnston.org/ASM/ROM%20data/snestek.htm) also records transparency (`$03/$05`), reverse (`$06`), arithmetic (`$07–$09`), scale (`$0D`) and resynchronization (`$0F`). It flags a multiply bug. Generic multiplication, a chosen resampling filter and a ready flag alone leave the exact quirk, scale rounding and transfer latency unverified.

### Nintendo TKROM and Sharp-style MMC3

The [TxROM board list](https://www.nesdev.org/wiki/TKROM) allows a configuration with 256 KiB PRG ROM, 128 KiB CHR ROM and 8 KiB PRG RAM. The 2 KiB CIRAM belongs to the console. [MMC3](https://www.nesdev.org/wiki/MMC3) and [mapper 004 variants](https://www.nesdev.org/wiki/Submapper) describe an important distinction. On Sharp-style controllers, loading a zero latch on a qualified rising PPU A12 edge can assert the enabled interrupt. NEC-style zero reload behavior differs.

For a test, load zero, request reload, enable interrupts, hold A12 low across three M2 falling edges and raise it. Check assertion and acknowledge it. Try a shorter low period and verify rejection. The [custom board model](../src/board_mmc3.h) samples explicit guest accesses with a fixed nominal M2 phase. Its counter and pending flag at local offsets `$4001` and `$4000` are diagnostics. This does not exercise automatic PPU fetches, CPU interrupt dispatch or the standalone NES profile.

## Tier 1 checklist corrections

[Wikipedia's List of Super NES enhancement chips](https://en.wikipedia.org/wiki/List_of_Super_NES_enhancement_chips) is a discovery checklist. Its headings mix chips, revisions and peripheral subsystems. The proposed inventory misses entries and conflates others, so a claim of full coverage is premature.

| Family | Evidence and implications |
|---|---|
| Super FX | [Cartridge package records](https://snescentral.com/chips.php?chiptype=SuperFX) distinguish MARIO CHIP 1, GSU-1, GSU-2 and GSU-2-SP1. Assigning the first chip's approximately 10.74 MHz operation to every GSU-1 loses the later speed option. Document the selected revision and clock mode. |
| DSP and SETA | Track DSP-1, -1A and -1B revisions. DSP-2, -3 and -4 share a NEC µPD77C25 family with different embedded programs. The [resonator report](https://forums.nesdev.org/viewtopic.php?p=120320) supports investigating 7.6 MHz before fixing 8 MHz. [Fullsnes](https://patrickjohnston.org/ASM/ROM%20data/snestek.htm) identifies ST010 and ST011 as D96050CW-012 and -013. Test each command protocol separately. A math result alone cannot qualify the embedded program, handshake or timing. |
| Clocks | [Sharp S-RTC](https://snescentral.com/article.php?id=0966) uses the nibble interface at `$2800/$2801` described by Fullsnes. [SPC7110 notes](https://wiki.superfamicom.org/spc7110) describe the optional RTC-4513 path through `$4840–$4842`. [SPC7110 package records](https://snescentral.com/chips.php?chiptype=SPC7110) identify Seiko Epson, correcting the earlier Sharp attribution. |
| Super Game Boy | The checklist's Sharp processor entry concerns the Game Boy subsystem. [SGB](https://gbhwdb.gekkio.fi/consoles/sgb/gekkio-2.html) and [SGB2](https://gbhwdb.gekkio.fi/consoles/sgb2/gekkio-1.html) board records separate the Sharp CPU from the NEC ICD2-R bridge. Record each part and the donor clock. |
| BS-X and Nintendo Power | [BS-X board photos](https://superfamicom.org/blog/2010/04/internals-of-a-bs-x-cartridge/) and [register notes](https://wiki.superfamicom.org/bs-x-mmio) distinguish 512 KiB PSRAM, 32 KiB SRAM, memory controller and removable pack. Receiver behavior requires independent evidence. [MX15001](https://snescentral.com/chips.php?chiptype=MX15001) is a separate Nintendo Power controller. Keep its mapping operations distinct from flash programming. |
| Modems | The inventory omits the commercial XBAND. Fullsnes identifies U4 on the US board as Rockwell RC2324DPL. The checklist's heading and prose disagree about the Rockwell number. The Zilog Z8523310VSC entry concerns the BT GameCart trial. Hold that candidate outside the commercial set pending retail evidence. |

## Tier 2 cartridge and expansion checks

| Platform | What the evidence supports |
|---|---|
| Famicom Disk System | Separate [RP2C33 audio](https://www.nesdev.org/wiki/FDS_audio), the [RAM adapter's 32 KiB PRG and 8 KiB CHR storage](https://www.nesdev.org/wiki/RAM_cartridge), disk transport and boot ROM. |
| Famicom voice and mapper | [Expansion audio inventory](https://www.nesdev.org/wiki/List_of_games_with_expansion_audio) distinguishes Jaleco µPD7756C boards from Bandai's Mitsubishi M50805 example. Check JF-13 and SS88006 wiring separately. [MMC3 notes](https://www.nesdev.org/wiki/MMC3) require 8 KiB PRG banks, 1/2 KiB CHR banks and qualified PPU A12 edges. Exercise short pulses, three falling M2 edges low, reload at zero and silicon variants before claiming scanline IRQ timing. |
| Atari | [Atari parts list](https://www.atarimania.com/documents/Atari_Service_Wholesale_Price_List.pdf#page=6) gives POKEY `C012294` with a zero. Verify the cart decoder separately. [Kevin Horton's bankswitching notes](https://device.report/m/fc1b536a5cae3c2b583a231900fbfa468c865557c2d27a4b9656309f7a017986) describe CBS FA's 256 bytes written at `$1000–$10FF` and read at `$1100–$11FF` with three ROM selects at `$1FF8–$1FFA`. Starpath's 6 KiB and loader use a different write protocol. |
| Intellivision | [Mattel Intellivoice schematic, figure 5](https://markfixesstuff.com/wp-content/uploads/2026/11/Mattel-Intellivoice-Service-Manual-1979.pdf#page=11) separates U2 SPB640 from U3 SP0256. Test FIFO and speech separately. The [ECS](https://wiki.intellivision.us/index.php/Entertainment_Computer_System) adds AY-3-8917 at word addresses `$00F0–$00FF` including peripheral I/O. |
| Odyssey² and Videopac | [The Voice teardown](https://hardwaresecrets.com/inside-the-magnavox-odyssey2/6/) shows SP0256-019 and external SPR-128-003. The [C7420 study, figure 3](https://publications.sba-research.org/publications/Paper%20ipres%202011.pdf#page=4) covers the G7400 platform. Confirm donor, clock and host latches before assigning it to an NTSC Odyssey². |
| PC Engine | The [HuC memory map](https://github-wiki-see.page/m/pce-devel/huc/wiki/Memory-Map) gives 64 KiB CD work RAM plus 192 KiB for the Super System Card, 256 KiB total. Keep ADPCM memory separate. Street Fighter II' uses writes at physical `$001FF0–$001FF3` to bank `$080000–$0FFFFF` while keeping the lower 512 KiB fixed. Populous needs independent RAM size and decode evidence. |
| Genesis | [Lock-On behavior](https://plutiedev.com/lockon) uses `$A130F1` bit 0 to enable a mirrored 256 KiB patch ROM. [315-5779](https://gendev.spritesmind.net/mirrors/www.nepereny.com/misc2/games/genesis_super_street_fighter_2.htm) appears on a different board. Confirm a Lock-On package before assigning this part number. |
| Coleco | The [ADAM Technical Reference Manual](https://www.colecovisionadam.com/Coleco/adam/Documents/Manual/Coleco_ADAM_Technical_Reference_Manual.pdf#page=16) describes eight 64K × 1 devices, totaling 64 KiB, and port `$7F` mapping. Distinguish built-in memory from optional expansion and account separately for the I/O processors. |

## Tier 3 memory, CD and peripheral checks

- [Sega VMU documentation](https://dreamcast.wiki/wiki/images/a/ab/VMU.pdf#page=170) covers LC8670, 128 KiB flash, LCD storage and timer output. [PocketStation notes](https://psx-spx.consoledev.net/pocketstation/) describe an ARM7TDMI with selectable clocks, 2 KiB RAM and 128 KiB flash. Each accessory needs separate CPU and host-interface evidence.
- Sega identifies [HSS-0150 and HSS-0167](https://www.sega.jp/fb/segahard/ss/ram.html) as 1 and 4 MB RAM cartridges respectively. [HSS-0111](https://www.sega.jp/fb/segahard/ss/memory.html) is 4 Mbit (512 KiB) backup memory. The [Saturn PAL service manual, section 7](https://gamingdoc.org/wp-content/uploads/2021/03/sega_service_manual_-_sega_saturn_pal_-_no._013-1_june_1995.pdf#page=12) puts an SH-1 on the CD board. An additional processor on an optional MPEG board needs separate proof.
- The [C-Cube CL450 manual](https://www.3dodev.com/_media/documentation/manuals/cl450_mpeg_video_decoder_users_manual.pdf) documents the chip. Check the [specific 3DO module revision](https://archive3do.com/vcd-modules/) before assigning it. [Jaguar CD hardware notes](https://asterick.github.io/jag-docs/cdrom/hardware.html) describe the Butch interface and I²S path to Jerry. Cinepak acceleration remains unsubstantiated.
- Nintendo's [64DD figure 2-2-1](https://ultra64.ca/files/documentation/nintendo/Nintendo_64_Intro_to_the_N64.pdf#page=242) identifies a 4 MiB mask ROM containing IPL, fonts and wave data. Exclude the proposed 4 MiB writable disk buffer until independently documented. Nintendo's [VRU guidance](https://ultra64.ca/files/documentation/online-manuals/man/pro-man/pro26/26-08.html) describes vocabulary-based recognition. A scripted word tests input handling only.
- Neo Geo [SMA](https://wiki.neogeodev.org/index.php/NEO-SMA), [PVC](https://wiki.neogeodev.org/index.php/NEO-PVC), [CMC](https://wiki.neogeodev.org/index.php/NEO-CMC) and [PCM2](https://wiki.neogeodev.org/index.php/NEO-PCM2) have distinct functions. Identify CMC42 versus CMC50 and PCM2 revision before assigning graphics, program or sample behavior to a board.

## Tier 4 handheld checks beyond MBC3

- The [Kirby board record](https://gbhwdb.gekkio.fi/cartridges/CGB-KTNE-0/endrift-1.html) shows MBC7, ADXL202JQC and LC56 EEPROM. Avoid assuming ADXL202E across revisions. [HuC3 boards](https://gbhwdb.gekkio.fi/cartridges/huc3.html) need per-board validation of infrared, timekeeping and buzzer wiring. [Tamagotchi hardware](https://gbhwdb.gekkio.fi/cartridges/DMG-AOMJ-0/3615retro-1.html) separates TAMA5, TAMA6 and TC8521AM.
- Mitsubishi's [preliminary M64282FP data sheet](https://gbdev.gg8.se/files/docs/misc/M64282FP.pdf) distinguishes a 128 × 128 sensor array from 128 × 123 listed resolution. Establish usable rows, controller processing and output format before comparing images.
- [Bandai 2003](https://ws.nesdev.org/wiki/Bandai_2003) may connect an external S-3511A clock via ports `$CA/$CB`. [KARNAK](https://ws.nesdev.org/wiki/KARNAK) belongs to the Pocket Challenge V2 context. Verify the donor choice and timer and ADPCM interfaces independently.

## Checking unresolved base-board memory

Logical bytes visible to software and the capacity of all physical packages can differ. For a future lock, record the board revision, component designators, package organization and address decode before resolving a physical layout.

- [Intellivision model 2609](https://history.blueskyrangers.com/hardware/2609.html) lists a 256 × 8 scratchpad separate from the RA-3-9600. The [mapped scratchpad](https://wiki.intellivision.us/index.php?title=Memory_Map) spans only `$0100–$01EF`.
- The [Panasonic FZ-1 C/E manual, section 1-4 and parts list](https://markfixesstuff.com/wp-content/uploads/2026/11/Panasonic-3DO-FZ-1-Service-Manual.pdf#page=6) shows four 4 Mbit DRAMs (2 MiB) and four 2 Mbit VRAMs (1 MiB). The parts list and memory schematic give IC310/311/330/331 for DRAM and IC300/301/320/321 for VRAM. Use the parts list for designators because the block diagram labels differ.
- [Sega's VDP1 manual, figure 1.1](https://antime.kapsi.fi/sega/files/ST-013-R3-061694.pdf#page=17) separates 4 Mbit VRAM from two 2 Mbit framebuffers. A [Japanese Saturn VA1 teardown](https://retrostuff.org/2024/12/30/sega-titan-video-st-v-at-home/) identifies IC11, one HM5241605TT-17, for VDP1 VRAM. VDP2 placement on VA1 still needs confirmation.
- The [Mega-CD Model 1 service manual](https://consolemods.org/wiki/images/7/7d/Model_1_Mega-CD_Service_Manual.pdf#page=38) identifies program RAM IC5–IC8 and word RAM IC11–IC12 on an export board. Confirm the chosen regional donor before carrying this layout over. [Neo Geo VRAM notes](https://wiki.neogeodev.org/index.php/RAM_chip) also indicate revision-dependent integration. Exact AES3-4 and Neo Geo Pocket Color layouts remain open here.
