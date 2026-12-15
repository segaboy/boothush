#!/usr/bin/env python3
"""Generate the IDEA-0002 hardware catalog, full-board selection, and conformance fixtures."""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BOARDS = ROOT / "boards"
FIXTURES = BOARDS / "fixtures"


def inst(
    instance_id,
    parent_id,
    model,
    revision,
    role,
    clock_hz=0,
    bus_width_bits=8,
    endianness="little",
    backend_kind="unimplemented",
    hardware_reference="",
    requires=None,
    is_subfunction=False,
    capacity_bytes=None,
    physical_layout_resolved=True,
    physical_chip_count=1,
    toolchain_contract=None,
    reset_vector_address=None,
    requires_writable_ram=False,
    alternate_interfaces=None,
    fidelity_notes="",
):
    obj = {
        "instance_id": instance_id,
        "parent_id": parent_id,
        "model": model,
        "revision": revision,
        "role": role,
        "clock_hz": clock_hz,
        "bus_width_bits": bus_width_bits,
        "endianness": endianness,
        "backend_kind": backend_kind,
        "hardware_reference": hardware_reference,
        "requires": list(requires or []),
        "is_subfunction": is_subfunction,
        "timing_model": "instruction_boundary" if role in ("cpu", "audio_cpu", "sub_cpu") else "bus_clocked",
        "fidelity_notes": fidelity_notes,
    }
    if capacity_bytes is not None:
        obj["capacity_bytes"] = capacity_bytes
        obj["usable_bytes"] = capacity_bytes
        obj["physical_layout_resolved"] = physical_layout_resolved
        obj["physical_chip_count"] = physical_chip_count if physical_layout_resolved else None
    if toolchain_contract is not None:
        obj["toolchain_contract"] = toolchain_contract
    if reset_vector_address is not None:
        obj["reset_vector_address"] = reset_vector_address
    if requires_writable_ram:
        obj["requires_writable_ram"] = True
    if alternate_interfaces:
        obj["alternate_interfaces"] = alternate_interfaces
    return obj


def build_catalog():
    donors = [
        # 1. Atari 2600
        {
            "donor_id": "atari2600",
            "name": "Atari 2600 (VCS)",
            "category": "home_console",
            "reference_revision": "NTSC Light Sixer (C010433 Rev 14)",
            "region": "NTSC",
            "citations": [
                "Stella Programmer's Guide (Steve Wright, Atari, 1979)",
                "MOS 6532 RIOT Datasheet",
                "Atari 2600 Field Service Manual schematics",
            ],
            "instances": [
                inst("atari2600.cpu_6507", "atari2600", "MOS 6507", "C010745", "cpu",
                     clock_hz=1193182, bus_width_bits=8, endianness="little", backend_kind="cpu_6507",
                     hardware_reference="MOS 6507 (13-bit address bus, 8 KiB addressable)",
                     toolchain_contract="boothush-asm6502-v1", reset_vector_address=0x1FFC,
                     requires=["atari2600.riot_ram_128b"], requires_writable_ram=True,
                     fidelity_notes="Instruction-boundary 6502 core with 13-bit address mask."),
                inst("atari2600.riot_6532", "atari2600", "MOS 6532 RIOT", "C010750", "io",
                     clock_hz=1193182, bus_width_bits=8, endianness="little", backend_kind="atari2600_riot",
                     hardware_reference="MOS 6532 I/O ports SWCHA/SWCHB and interval timer"),
                inst("atari2600.riot_ram_128b", "atari2600.riot_6532", "MOS 6532 Internal SRAM", "C010750", "memory",
                     clock_hz=1193182, bus_width_bits=8, endianness="little", backend_kind="memory_bank",
                     hardware_reference="On-chip 128 B SRAM in MOS 6532 RIOT",
                     is_subfunction=True, capacity_bytes=128, physical_layout_resolved=True, physical_chip_count=1),
                inst("atari2600.tia_co10444", "atari2600", "Atari TIA", "CO10444D", "video",
                     clock_hz=3579545, bus_width_bits=8, endianness="little", backend_kind="atari2600_tia_video",
                     hardware_reference="CO10444 Television Interface Adaptor (video scanout)"),
                inst("atari2600.tia_audio", "atari2600.tia_co10444", "Atari TIA Audio", "CO10444D", "audio",
                     clock_hz=31400, bus_width_bits=8, endianness="little", backend_kind="atari2600_tia_audio",
                     hardware_reference="TIA dual polynomial tone/noise channels AUDC0/1 AUDF0/1 AUDV0/1",
                     is_subfunction=True, requires=["atari2600.tia_co10444"]),
                inst("atari2600.boot_rom_4k", "atari2600", "Cartridge Program ROM", "4 KiB 2600 ROM", "rom",
                     clock_hz=1193182, bus_width_bits=8, endianness="little", backend_kind="memory_rom",
                     hardware_reference="Standard 4 KiB Atari 2600 cartridge ROM ($1000-$1FFF)",
                     capacity_bytes=4096, physical_layout_resolved=True, physical_chip_count=1),
            ],
        },
        # 2. Atari 5200
        {
            "donor_id": "atari5200",
            "name": "Atari 5200",
            "category": "home_console",
            "reference_revision": "4-Port Rev B (CA019725)",
            "region": "NTSC",
            "citations": ["Atari 5200 Field Service Manual", "Altirra Hardware Reference Manual"],
            "instances": [
                inst("atari5200.cpu_6502c", "atari5200", "MOS 6502C SALLY", "C014806", "cpu",
                     clock_hz=1789773, bus_width_bits=8, endianness="little",
                     hardware_reference="6502C with HALT line for ANTIC DMA"),
                inst("atari5200.antic", "atari5200", "Atari ANTIC", "C012296", "video",
                     clock_hz=1789773, bus_width_bits=8, endianness="little",
                     hardware_reference="Display-list DMA video controller"),
                inst("atari5200.gtia", "atari5200", "Atari GTIA", "C014805", "video",
                     clock_hz=3579545, bus_width_bits=8, endianness="little",
                     hardware_reference="Color/player-missile graphics generator", requires=["atari5200.antic"]),
                inst("atari5200.pokey", "atari5200", "Atari POKEY", "C012294", "audio",
                     clock_hz=1789773, bus_width_bits=8, endianness="little",
                     hardware_reference="4-channel audio, keypad/potentiometer I/O, RNG"),
                inst("atari5200.ram_16k", "atari5200", "Main DRAM", "8x 4116 16Kx1", "memory",
                     bus_width_bits=8, capacity_bytes=16384, physical_layout_resolved=True, physical_chip_count=8,
                     backend_kind="memory_bank", hardware_reference="16 KiB system DRAM"),
            ],
        },
        # 3. Atari 7800
        {
            "donor_id": "atari7800",
            "name": "Atari 7800 ProSystem",
            "category": "home_console",
            "reference_revision": "NTSC C025233",
            "region": "NTSC",
            "citations": ["Atari 7800 Software Guide", "Atari 7800 Schematic C025233"],
            "instances": [
                inst("atari7800.cpu_6502c", "atari7800", "MOS 6502C SALLY", "C014806", "cpu",
                     clock_hz=1789773, bus_width_bits=8, endianness="little",
                     hardware_reference="Dual-speed 1.79/1.19 MHz 6502C"),
                inst("atari7800.maria", "atari7800", "Atari MARIA", "C025359", "video",
                     clock_hz=7159090, bus_width_bits=8, endianness="little",
                     hardware_reference="Display-list sprite/object graphics processor"),
                inst("atari7800.tia_audio", "atari7800", "Atari TIA Audio (7800 instance)", "CO10444", "audio",
                     clock_hz=31400, bus_width_bits=8, endianness="little",
                     hardware_reference="Dedicated 7800 board TIA audio chip"),
                inst("atari7800.sram_4k", "atari7800", "Work SRAM", "2x 6116 2Kx8", "memory",
                     bus_width_bits=8, capacity_bytes=4096, physical_layout_resolved=True, physical_chip_count=2,
                     backend_kind="memory_bank", hardware_reference="4 KiB main SRAM"),
            ],
        },
        # 4. Atari Jaguar
        {
            "donor_id": "jaguar",
            "name": "Atari Jaguar",
            "category": "home_console",
            "reference_revision": "NTSC Rev M (700700-3)",
            "region": "NTSC",
            "citations": ["Atari Jaguar Technical Reference Manual Rev 8"],
            "instances": [
                inst("jaguar.cpu_m68000", "jaguar", "Motorola MC68000", "MC68000FN12", "cpu",
                     clock_hz=13295000, bus_width_bits=16, endianness="big",
                     backend_kind="m68000_moira", toolchain_contract="boothush-asm68k-v1",
                     reset_vector_address=0x000000,
                     hardware_reference="Host control 68000 on Jaguar 64-bit bus"),
                inst("jaguar.tom_asic", "jaguar", "Atari Tom ASIC", "700700-1", "gpu",
                     clock_hz=26590906, bus_width_bits=64, endianness="big",
                     hardware_reference="Tom: 32-bit RISC GPU + Object Processor + Blitter + DRAM controller"),
                inst("jaguar.tom_gpu", "jaguar.tom_asic", "Tom RISC GPU", "700700-1", "sub_cpu",
                     clock_hz=26590906, bus_width_bits=32, endianness="big", is_subfunction=True,
                     requires=["jaguar.tom_asic", "jaguar.tom_local_ram_4k"],
                     hardware_reference="32-bit RISC GPU inside Tom"),
                inst("jaguar.tom_local_ram_4k", "jaguar.tom_asic", "Tom GPU Local SRAM", "700700-1", "scratchpad",
                     clock_hz=26590906, bus_width_bits=32, endianness="big", is_subfunction=True,
                     capacity_bytes=4096, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="4 KiB on-chip GPU SRAM"),
                inst("jaguar.jerry_asic", "jaguar", "Atari Jerry ASIC", "700701-1", "audio_dsp",
                     clock_hz=26590906, bus_width_bits=32, endianness="big",
                     requires=["jaguar.jerry_local_ram_8k"],
                     hardware_reference="Jerry: 32-bit RISC Audio DSP + I2S DAC + Joypad I/O"),
                inst("jaguar.jerry_local_ram_8k", "jaguar.jerry_asic", "Jerry DSP Local SRAM", "700701-1", "scratchpad",
                     clock_hz=26590906, bus_width_bits=32, endianness="big", is_subfunction=True,
                     capacity_bytes=8192, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="8 KiB on-chip DSP SRAM"),
                inst("jaguar.dram_2m", "jaguar", "Main FPM DRAM", "4x 512Kx16 DRAM", "memory",
                     bus_width_bits=64, endianness="big", capacity_bytes=2097152,
                     physical_layout_resolved=True, physical_chip_count=4, backend_kind="memory_bank",
                     hardware_reference="2 MiB 64-bit wide unified FPM DRAM"),
            ],
        },
        # 5. Magnavox Odyssey 2
        {
            "donor_id": "odyssey2",
            "name": "Magnavox Odyssey 2 (Videopac G7000)",
            "category": "home_console",
            "reference_revision": "NTSC Rev B",
            "region": "NTSC",
            "citations": ["Intel 8048 User Manual", "Intel 8244/8245 VDC Technical Notes"],
            "instances": [
                inst("odyssey2.cpu_8048", "odyssey2", "Intel 8048 MCU", "P8048H", "cpu",
                     clock_hz=1790000, bus_width_bits=8, endianness="little",
                     hardware_reference="8-bit MCS-48 microcontroller with 64B RAM / 1KiB ROM"),
                inst("odyssey2.vdc_8244", "odyssey2", "Intel 8244 VDC", "P8244", "video",
                     clock_hz=3579545, bus_width_bits=8, endianness="little",
                     hardware_reference="Video Display Controller (character/grid/4 sprites)"),
                inst("odyssey2.vdc_sound", "odyssey2.vdc_8244", "Intel 8244 Shift-Register Audio", "P8244", "audio",
                     clock_hz=3933, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["odyssey2.vdc_8244"], hardware_reference="24-bit shift register sound in 8244"),
                inst("odyssey2.ram_ext_128b", "odyssey2", "External SRAM", "Intel 8111/6810", "memory",
                     bus_width_bits=8, capacity_bytes=128, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="128 B external RAM"),
            ],
        },
        # 6. Mattel Intellivision
        {
            "donor_id": "intellivision",
            "name": "Mattel Intellivision",
            "category": "home_console",
            "reference_revision": "Model 2609 (NTSC)",
            "region": "NTSC",
            "citations": ["Your Friend The Exec / IntelliWiki Hardware Docs", "GI CP1610 & AY-3-8914 Datasheets"],
            "instances": [
                inst("intellivision.cpu_cp1610", "intellivision", "GI CP1610", "CP1610", "cpu",
                     clock_hz=894886, bus_width_bits=16, endianness="big",
                     hardware_reference="16-bit CPU (10-bit decles)"),
                inst("intellivision.stic_8900", "intellivision", "GI AY-3-8900 STIC", "AY-3-8900-1", "video",
                     clock_hz=3579545, bus_width_bits=16, endianness="big",
                     hardware_reference="Standard Television Interface Chip"),
                inst("intellivision.psg_8914", "intellivision", "GI AY-3-8914 PSG", "AY-3-8914", "audio",
                     clock_hz=894886, bus_width_bits=8, endianness="little",
                     hardware_reference="3-voice tone + noise PSG and hand-controller I/O"),
                inst("intellivision.ram_scratch_240b", "intellivision", "Scratchpad SRAM", "RA-3-9600/3539", "memory",
                     bus_width_bits=8, capacity_bytes=240, physical_layout_resolved=False,
                     backend_kind="memory_bank", hardware_reference="240 B 8-bit scratchpad RAM (logical capacity)"),
                inst("intellivision.gram_512b", "intellivision", "Graphics RAM (GRAM)", "GIC GRAM", "vram",
                     bus_width_bits=8, capacity_bytes=512, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="512 B programmable character GRAM"),
            ],
        },
        # 7. ColecoVision
        {
            "donor_id": "colecovision",
            "name": "ColecoVision",
            "category": "home_console",
            "reference_revision": "NTSC Rev D",
            "region": "NTSC",
            "citations": ["ColecoVision Technical Reference", "TMS9918A/9928A & SN76489 Datasheets"],
            "instances": [
                inst("colecovision.cpu_z80a", "colecovision", "Zilog Z80A", "Z8400A", "cpu",
                     clock_hz=3579545, bus_width_bits=8, endianness="little",
                     hardware_reference="3.58 MHz Z80A"),
                inst("colecovision.vdp_tms9928a", "colecovision", "TI TMS9928A VDP", "TMS9928ANL", "video",
                     clock_hz=10738635, bus_width_bits=8, endianness="little",
                     requires=["colecovision.vram_16k"], hardware_reference="256x192 tile/sprite VDP"),
                inst("colecovision.psg_sn76489", "colecovision", "TI SN76489AN PSG", "SN76489AN", "audio",
                     clock_hz=3579545, bus_width_bits=8, endianness="little",
                     hardware_reference="3 square + 1 noise PSG"),
                inst("colecovision.ram_1k", "colecovision", "Main SRAM", "2x 2114 1Kx4", "memory",
                     bus_width_bits=8, capacity_bytes=1024, physical_layout_resolved=True, physical_chip_count=2,
                     backend_kind="memory_bank", hardware_reference="1 KiB work SRAM"),
                inst("colecovision.vram_16k", "colecovision", "Video DRAM", "8x 4116 16Kx1", "vram",
                     bus_width_bits=8, capacity_bytes=16384, physical_layout_resolved=True, physical_chip_count=8,
                     backend_kind="memory_bank", hardware_reference="16 KiB VDP DRAM"),
            ],
        },
        # 8. NES / Famicom
        {
            "donor_id": "nes",
            "name": "Nintendo Entertainment System (NES / Famicom)",
            "category": "home_console",
            "reference_revision": "NTSC NES-CPU-07",
            "region": "NTSC",
            "citations": ["NESdev Wiki: CPU, PPU, APU, NES-CPU-07 schematics"],
            "instances": [
                inst("nes.cpu_2a03", "nes", "Ricoh RP2A03G CPU", "RP2A03G", "cpu",
                     clock_hz=1789773, bus_width_bits=8, endianness="little", backend_kind="cpu_6502",
                     toolchain_contract="boothush-asm6502-v1", reset_vector_address=0xFFFC,
                     requires_writable_ram=True,
                     hardware_reference="6502 core without decimal mode (1.789773 MHz)"),
                inst("nes.apu_2a03", "nes.cpu_2a03", "Ricoh RP2A03G APU", "RP2A03G", "audio",
                     clock_hz=1789773, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["nes.cpu_2a03"],
                     hardware_reference="2 pulse, 1 triangle, 1 noise, 1 DMC audio unit"),
                inst("nes.ppu_2c02", "nes", "Ricoh RP2C02G PPU", "RP2C02G", "video",
                     clock_hz=5369318, bus_width_bits=8, endianness="little",
                     requires=["nes.vram_2k"], hardware_reference="256x240 tile/sprite PPU"),
                inst("nes.ram_2k", "nes", "CPU Work SRAM", "LH5116-10 (2Kx8)", "memory",
                     bus_width_bits=8, capacity_bytes=2048, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="2 KiB internal work SRAM"),
                inst("nes.vram_2k", "nes", "PPU Nametable SRAM", "LH5116-10 (2Kx8)", "vram",
                     bus_width_bits=8, capacity_bytes=2048, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="2 KiB nametable SRAM"),
                inst("nes.boot_rom_32k", "nes", "NES PRG ROM", "32 KiB NROM-256", "rom",
                     bus_width_bits=8, capacity_bytes=32768, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_rom", hardware_reference="32 KiB PRG-ROM ($8000-$FFFF)"),
            ],
        },
        # 9. Sega Master System
        {
            "donor_id": "sms",
            "name": "Sega Master System / Mark III",
            "category": "home_console",
            "reference_revision": "NTSC Model 3010 (VA1)",
            "region": "NTSC",
            "citations": ["SMS Power! Hardware Documentation", "Sega 315-5124 VDP Manual"],
            "instances": [
                inst("sms.cpu_z80a", "sms", "Zilog Z80A", "Z8400A", "cpu",
                     clock_hz=3579545, bus_width_bits=8, endianness="little",
                     hardware_reference="3.58 MHz Z80A"),
                inst("sms.vdp_315_5124", "sms", "Sega 315-5124 VDP", "315-5124", "video",
                     clock_hz=10738635, bus_width_bits=8, endianness="little",
                     requires=["sms.vram_16k"], hardware_reference="256x192 Mode 4 VDP"),
                inst("sms.psg_sn76489", "sms.vdp_315_5124", "Sega PSG (integrated in 315-5124)", "315-5124", "audio",
                     clock_hz=3579545, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["sms.vdp_315_5124"], hardware_reference="3 square + 1 noise PSG"),
                inst("sms.ram_8k", "sms", "Work SRAM", "6264 8Kx8", "memory",
                     bus_width_bits=8, capacity_bytes=8192, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="8 KiB work SRAM"),
                inst("sms.vram_16k", "sms", "Video DRAM", "2x 4416 16Kx4", "vram",
                     bus_width_bits=8, capacity_bytes=16384, physical_layout_resolved=True, physical_chip_count=2,
                     backend_kind="memory_bank", hardware_reference="16 KiB VDP DRAM"),
            ],
        },
        # 10. PC Engine / TurboGrafx-16
        {
            "donor_id": "pce",
            "name": "PC Engine / TurboGrafx-16",
            "category": "home_console",
            "reference_revision": "NTSC White PCE (HuC6280A)",
            "region": "NTSC",
            "citations": ["Hudson HuC6280/HuC6270/HuC6260 Hardware Manuals"],
            "instances": [
                inst("pce.cpu_huc6280", "pce", "Hudson HuC6280", "HuC6280A", "cpu",
                     clock_hz=7159090, bus_width_bits=8, endianness="little",
                     hardware_reference="65C02-derived 7.16 MHz CPU with MMU"),
                inst("pce.psg_huc6280", "pce.cpu_huc6280", "HuC6280 6-ch Wavetable PSG", "HuC6280A", "audio",
                     clock_hz=3579545, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["pce.cpu_huc6280"], hardware_reference="6-channel 32-sample wavetable audio"),
                inst("pce.vdc_huc6270", "pce", "Hudson HuC6270 VDC", "HuC6270", "video",
                     clock_hz=7159090, bus_width_bits=16, endianness="little",
                     requires=["pce.vram_64k", "pce.vce_huc6260"], hardware_reference="Tile/sprite VDC"),
                inst("pce.vce_huc6260", "pce", "Hudson HuC6260 VCE", "HuC6260", "video",
                     clock_hz=21477270, bus_width_bits=16, endianness="little",
                     hardware_reference="Video Color Encoder + 512-entry 9-bit palette"),
                inst("pce.ram_8k", "pce", "Work SRAM", "6264 8Kx8", "memory",
                     bus_width_bits=8, capacity_bytes=8192, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="8 KiB work SRAM"),
                inst("pce.vram_64k", "pce", "Video SRAM", "2x 32Kx8 SRAM", "vram",
                     bus_width_bits=16, capacity_bytes=65536, physical_layout_resolved=True, physical_chip_count=2,
                     backend_kind="memory_bank", hardware_reference="64 KiB VDC VRAM"),
            ],
        },
        # 11. Sega Genesis / Mega Drive
        {
            "donor_id": "genesis",
            "name": "Sega Genesis / Mega Drive",
            "category": "home_console",
            "reference_revision": "NTSC Model 1 VA6 (IC BD M5 USA VA6)",
            "region": "NTSC",
            "citations": ["Sega Genesis Software Manual", "Sega 315-5313 VDP Documentation", "Yamaha YM2612 Manual"],
            "instances": [
                inst("genesis.cpu_m68000", "genesis", "Motorola MC68000", "MC68000P8", "cpu",
                     clock_hz=7670454, bus_width_bits=16, endianness="big", backend_kind="m68000_moira",
                     toolchain_contract="boothush-asm68k-v1", reset_vector_address=0x000000,
                     requires_writable_ram=True,
                     hardware_reference="7.67 MHz Motorola 68000 (53.693175 MHz / 7)",
                     fidelity_notes="Moira 68000 core, instruction-boundary timing (MOIRA_PRECISE_TIMING=false)."),
                inst("genesis.cpu_z80a", "genesis", "Zilog Z80A Sound CPU", "Z8400A", "audio_cpu",
                     clock_hz=3579545, bus_width_bits=8, endianness="little",
                     requires=["genesis.z80_sram_8k"],
                     hardware_reference="3.58 MHz Z80A sound/compatibility coprocessor"),
                inst("genesis.vdp_315_5313", "genesis", "Sega 315-5313 VDP", "315-5313", "video",
                     clock_hz=13423294, bus_width_bits=16, endianness="big", backend_kind="genesis_vdp",
                     requires=["genesis.vram_64k", "genesis.cram_128b"],
                     hardware_reference="320x224 Plane A/B/Window/Sprite VDP with 64 KiB VRAM and 128 B CRAM"),
                inst("genesis.psg_sn76489", "genesis.vdp_315_5313", "Genesis PSG (in 315-5313)", "315-5313", "audio",
                     clock_hz=3579545, bus_width_bits=8, endianness="big", is_subfunction=True,
                     requires=["genesis.vdp_315_5313"], hardware_reference="Integrated TI SN76489-compatible PSG"),
                inst("genesis.fm_ym2612", "genesis", "Yamaha YM2612 OPN2", "YM2612", "audio",
                     clock_hz=7670454, bus_width_bits=8, endianness="big",
                     hardware_reference="6-channel 4-operator FM + Ch6 8-bit DAC"),
                inst("genesis.boot_rom_128k", "genesis", "Board Boot ROM", "128 KiB 68000 Boot ROM", "rom",
                     bus_width_bits=16, endianness="big", capacity_bytes=131072,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_rom",
                     hardware_reference="Read-only 68000 boot/reset image (0x000000-0x01FFFF)"),
                inst("genesis.work_ram_64k", "genesis", "Main Work PSRAM", "2x HM65256B (32Kx8)", "memory",
                     bus_width_bits=16, endianness="big", capacity_bytes=65536,
                     physical_layout_resolved=True, physical_chip_count=2, backend_kind="memory_bank",
                     hardware_reference="64 KiB 16-bit interleaved main work RAM"),
                inst("genesis.vram_64k", "genesis", "VDP VRAM", "2x D41264C (64Kx4)", "vram",
                     bus_width_bits=16, endianness="big", capacity_bytes=65536,
                     physical_layout_resolved=True, physical_chip_count=2, backend_kind="memory_bank",
                     hardware_reference="64 KiB dual-port video RAM"),
                inst("genesis.cram_128b", "genesis.vdp_315_5313", "VDP CRAM Palette", "315-5313", "vram",
                     bus_width_bits=16, endianness="big", is_subfunction=True, capacity_bytes=128,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="64x 9-bit color entries on-chip in 315-5313"),
                inst("genesis.z80_sram_8k", "genesis", "Z80 Sound SRAM", "6264 8Kx8", "sound_ram",
                     bus_width_bits=8, endianness="little", capacity_bytes=8192,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="8 KiB Z80 local sound SRAM"),
            ],
        },
        # 12. SNES / Super Famicom
        {
            "donor_id": "snes",
            "name": "Super Nintendo / Super Famicom",
            "category": "home_console",
            "reference_revision": "NTSC SHVC-CPU-01",
            "region": "NTSC",
            "citations": [
                "SNES Development Manual (Nintendo)",
                "anomie/snesmusic SPC700 Documentation (https://www.snesmusic.org/files/spc700_documentation.html)",
                "fullsnes hardware reference",
            ],
            "instances": [
                inst("snes.cpu_5a22", "snes", "Ricoh 5A22 (65C816)", "S-CPU A", "cpu",
                     clock_hz=3579545, bus_width_bits=8, endianness="little",
                     requires=["snes.wram_128k"],
                     hardware_reference="16-bit 65C816 with DMA/HDMA controller"),
                inst("snes.ppu1_5c77", "snes", "Nintendo S-PPU1", "S-PPU1 5C77", "video",
                     clock_hz=5369318, bus_width_bits=16, endianness="little",
                     requires=["snes.vram_64k", "snes.ppu2_5c78"], hardware_reference="Tile/Mode7/Sprite renderer"),
                inst("snes.ppu2_5c78", "snes", "Nintendo S-PPU2", "S-PPU2 5C78", "video",
                     clock_hz=5369318, bus_width_bits=16, endianness="little",
                     hardware_reference="Color math/windowing + 512B CGRAM"),
                inst("snes.cpu_spc700", "snes", "Sony SPC700 Audio CPU", "S-SMP", "audio_cpu",
                     clock_hz=1024000, bus_width_bits=8, endianness="little", backend_kind="snes_spc700",
                     toolchain_contract="boothush-asmspc700-v1", reset_vector_address=0xFFFE,
                     requires=["snes.aram_64k"],
                     hardware_reference="1.024 MHz Sony S-SMP with 4 bidirectional CPUIO ports ($F4-$F7)",
                     fidelity_notes="Standalone BootHush SPC700 interpreter; opposite-direction host/SPC port latches."),
                inst("snes.dsp_sdsp", "snes", "Sony S-DSP", "S-DSP A", "audio_dsp",
                     clock_hz=32000, bus_width_bits=8, endianness="little", backend_kind="snes_sdsp",
                     requires=["snes.cpu_spc700", "snes.aram_64k"],
                     hardware_reference="8-voice 32 kHz BRR/PCM sample synthesizer with FIR echo"),
                inst("snes.wram_128k", "snes", "Work DRAM", "1x 128Kx8 PSRAM", "memory",
                     bus_width_bits=8, capacity_bytes=131072, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="128 KiB WRAM"),
                inst("snes.vram_64k", "snes", "Video SRAM", "2x 32Kx8 SRAM", "vram",
                     bus_width_bits=16, capacity_bytes=65536, physical_layout_resolved=True, physical_chip_count=2,
                     backend_kind="memory_bank", hardware_reference="64 KiB PPU VRAM"),
                inst("snes.aram_64k", "snes", "Sound ARAM", "2x 32Kx8 PSRAM", "sound_ram",
                     bus_width_bits=8, capacity_bytes=65536, physical_layout_resolved=True, physical_chip_count=2,
                     backend_kind="memory_bank", hardware_reference="64 KiB S-SMP / S-DSP dedicated audio RAM"),
            ],
        },
        # 13. Sega CD (Expansion silicon & memory only; base Genesis reconciled once)
        {
            "donor_id": "segacd",
            "name": "Sega CD / Mega-CD (Expansion)",
            "category": "expansion",
            "reference_revision": "NTSC Model 1 (distinct expansion silicon only)",
            "region": "NTSC",
            "citations": ["Sega Mega-CD Hardware Manual"],
            "instances": [
                inst("segacd.cpu_m68000_sub", "segacd", "Motorola MC68000 Sub-CPU", "MC68000P12", "sub_cpu",
                     clock_hz=12500000, bus_width_bits=16, endianness="big",
                     requires=["segacd.prg_ram_512k"],
                     hardware_reference="12.5 MHz Sega CD Sub-CPU (distinct physical 68000 package)"),
                inst("segacd.asic_315_5548", "segacd", "Sega 315-5548 Gate Array", "315-5548", "gpu",
                     clock_hz=12500000, bus_width_bits=16, endianness="big",
                     requires=["segacd.word_ram_256k"], hardware_reference="Affine scaling/rotation ASIC"),
                inst("segacd.pcm_rf5c164", "segacd", "Ricoh RF5C164 PCM", "RF5C164", "audio",
                     clock_hz=12500000, bus_width_bits=8, endianness="little",
                     requires=["segacd.pcm_ram_64k"], hardware_reference="8-channel 8-bit PCM synthesizer"),
                inst("segacd.prg_ram_512k", "segacd", "Sub-CPU Program DRAM", "4x 128Kx8", "memory",
                     bus_width_bits=16, endianness="big", capacity_bytes=524288,
                     physical_layout_resolved=False, backend_kind="memory_bank",
                     hardware_reference="512 KiB Program RAM (logical capacity)"),
                inst("segacd.word_ram_256k", "segacd", "Word DRAM", "2x 128Kx8", "memory",
                     bus_width_bits=16, endianness="big", capacity_bytes=262144,
                     physical_layout_resolved=False, backend_kind="memory_bank",
                     hardware_reference="256 KiB shared Word RAM (logical capacity)"),
                inst("segacd.pcm_ram_64k", "segacd", "PCM Wave SRAM", "2x 32Kx8", "sound_ram",
                     bus_width_bits=8, capacity_bytes=65536, physical_layout_resolved=True, physical_chip_count=2,
                     backend_kind="memory_bank", hardware_reference="64 KiB RF5C164 wave memory"),
            ],
        },
        # 14. Sega 32X (Expansion silicon & memory only; dual SH-2 + two distinct 128 KiB framebuffers)
        {
            "donor_id": "sega32x",
            "name": "Sega 32X (Expansion)",
            "category": "expansion",
            "reference_revision": "NTSC MK-84000 (Sega 32X Hardware Manual Rev 1994)",
            "region": "NTSC",
            "citations": ["Sega 32X Hardware Manual (1994), sections 2 and 3"],
            "instances": [
                inst("sega32x.cpu_sh2_master", "sega32x", "Hitachi SH-2 Master", "HD6417095", "sub_cpu",
                     clock_hz=23011361, bus_width_bits=32, endianness="big",
                     requires=["sega32x.sdram_256k"],
                     hardware_reference="23.01 MHz SH-2 Master CPU (physical package #1)"),
                inst("sega32x.cpu_sh2_slave", "sega32x", "Hitachi SH-2 Slave", "HD6417095", "sub_cpu",
                     clock_hz=23011361, bus_width_bits=32, endianness="big",
                     requires=["sega32x.sdram_256k"],
                     hardware_reference="23.01 MHz SH-2 Slave CPU (physical package #2)"),
                inst("sega32x.vdp_315_5781", "sega32x", "Sega 32X VDP", "315-5781", "video",
                     clock_hz=23011361, bus_width_bits=16, endianness="big",
                     requires=["sega32x.fb_dram_0_128k", "sega32x.fb_dram_1_128k"],
                     hardware_reference="32X SuperVDP with dual swapped 128 KiB framebuffers"),
                inst("sega32x.pwm_audio", "sega32x.vdp_315_5781", "32X Stereo PWM Audio", "315-5781", "audio",
                     clock_hz=23011361, bus_width_bits=16, endianness="big", is_subfunction=True,
                     requires=["sega32x.vdp_315_5781"], hardware_reference="2-channel PWM FIFO audio in 32X"),
                inst("sega32x.sdram_256k", "sega32x", "32X Work SDRAM", "256 KiB SDRAM", "memory",
                     bus_width_bits=16, endianness="big", capacity_bytes=262144,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="256 KiB 32X work SDRAM"),
                inst("sega32x.fb_dram_0_128k", "sega32x", "32X Display Store Bank 0", "128 KiB DRAM", "vram",
                     bus_width_bits=16, endianness="big", capacity_bytes=131072,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="128 KiB Framebuffer Bank 0 (131,072 bytes exact)"),
                inst("sega32x.fb_dram_1_128k", "sega32x", "32X Display Store Bank 1", "128 KiB DRAM", "vram",
                     bus_width_bits=16, endianness="big", capacity_bytes=131072,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="128 KiB Framebuffer Bank 1 (131,072 bytes exact)"),
            ],
        },
        # 15. Neo Geo AES
        {
            "donor_id": "neogeo",
            "name": "SNK Neo Geo AES",
            "category": "home_console",
            "reference_revision": "NEO-AES3-4 (NTSC)",
            "region": "NTSC",
            "citations": ["NeoGeo Development Wiki", "Yamaha YM2610 Manual"],
            "instances": [
                inst("neogeo.cpu_m68000", "neogeo", "Motorola MC68000", "MC68000P12", "cpu",
                     clock_hz=12000000, bus_width_bits=16, endianness="big",
                     requires=["neogeo.work_ram_64k"], hardware_reference="12 MHz MC68000"),
                inst("neogeo.cpu_z80a", "neogeo", "Zilog Z80A Sound CPU", "Z8400A", "audio_cpu",
                     clock_hz=4000000, bus_width_bits=8, endianness="little",
                     requires=["neogeo.z80_ram_2k"], hardware_reference="4 MHz Z80A sound controller"),
                inst("neogeo.lspc2_video", "neogeo", "SNK LSPC2-A2 Video", "LSPC2-A2", "video",
                     clock_hz=24000000, bus_width_bits=16, endianness="big",
                     requires=["neogeo.vram_68k"], hardware_reference="Sprite/fix-layer video controller"),
                inst("neogeo.fm_ym2610", "neogeo", "Yamaha YM2610 OPNB", "YM2610", "audio",
                     clock_hz=8000000, bus_width_bits=8, endianness="little",
                     hardware_reference="4-ch FM + 3-ch SSG + 6-ch ADPCM-A + 1-ch ADPCM-B"),
                inst("neogeo.work_ram_64k", "neogeo", "Main Work SRAM", "2x 32Kx8", "memory",
                     bus_width_bits=16, endianness="big", capacity_bytes=65536,
                     physical_layout_resolved=True, physical_chip_count=2, backend_kind="memory_bank",
                     hardware_reference="64 KiB 68000 work SRAM"),
                inst("neogeo.vram_68k", "neogeo", "Video SRAM (64K slow + 4K fast)", "LSPC VRAM", "vram",
                     bus_width_bits=16, endianness="big", capacity_bytes=69632,
                     physical_layout_resolved=False, backend_kind="memory_bank",
                     hardware_reference="64 KiB slow + 4 KiB fast VRAM (logical combined bank)"),
                inst("neogeo.z80_ram_2k", "neogeo", "Z80 Sound SRAM", "6116 2Kx8", "sound_ram",
                     bus_width_bits=8, capacity_bytes=2048, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="2 KiB Z80 SRAM"),
            ],
        },
        # 16. Panasonic 3DO
        {
            "donor_id": "3do",
            "name": "Panasonic 3DO FZ-1",
            "category": "home_console",
            "reference_revision": "FZ-1 (NTSC)",
            "region": "NTSC",
            "citations": ["3DO Portfolio Hardware Reference"],
            "instances": [
                inst("3do.cpu_arm60", "3do", "ARM60 CPU", "ARM60", "cpu",
                     clock_hz=12500000, bus_width_bits=32, endianness="big",
                     requires=["3do.dram_2m"], hardware_reference="12.5 MHz 32-bit ARM60"),
                inst("3do.madam", "3do", "3DO MADAM ASIC", "MADAM", "gpu",
                     clock_hz=25000000, bus_width_bits=32, endianness="big",
                     requires=["3do.vram_1m"], hardware_reference="Cel engine + matrix math + DMA"),
                inst("3do.clio_dspp", "3do", "3DO CLIO / DSPP Audio", "CLIO", "audio_dsp",
                     clock_hz=25000000, bus_width_bits=16, endianness="big",
                     hardware_reference="CLIO I/O + 16-bit programmable DSPP audio processor"),
                inst("3do.dram_2m", "3do", "Main DRAM", "2 MiB DRAM", "memory",
                     bus_width_bits=32, endianness="big", capacity_bytes=2097152,
                     physical_layout_resolved=False, backend_kind="memory_bank",
                     hardware_reference="2 MiB main DRAM (logical capacity)"),
                inst("3do.vram_1m", "3do", "Video RAM", "1 MiB VRAM", "vram",
                     bus_width_bits=32, endianness="big", capacity_bytes=1048576,
                     physical_layout_resolved=False, backend_kind="memory_bank",
                     hardware_reference="1 MiB dual-port VRAM (logical capacity)"),
            ],
        },
        # 17. Sega Saturn
        {
            "donor_id": "saturn",
            "name": "Sega Saturn",
            "category": "home_console",
            "reference_revision": "NTSC VA1",
            "region": "NTSC",
            "citations": ["Sega Saturn Hardware Manuals (SH-2, SCU, VDP1, VDP2, SCSP)"],
            "instances": [
                inst("saturn.cpu_sh2_master", "saturn", "Hitachi SH-2 Master", "HD6417604", "cpu",
                     clock_hz=28636360, bus_width_bits=32, endianness="big",
                     requires=["saturn.work_ram_high_1m"],
                     hardware_reference="28.64 MHz SH-2 Master (physical package #1)"),
                inst("saturn.cpu_sh2_slave", "saturn", "Hitachi SH-2 Slave", "HD6417604", "sub_cpu",
                     clock_hz=28636360, bus_width_bits=32, endianness="big",
                     requires=["saturn.work_ram_high_1m"],
                     hardware_reference="28.64 MHz SH-2 Slave (physical package #2)"),
                inst("saturn.scu", "saturn", "Sega SCU + DSP", "315-5687", "helper",
                     clock_hz=14318180, bus_width_bits=32, endianness="big",
                     hardware_reference="System Control Unit DMA + 32-bit fixed-point DSP"),
                inst("saturn.vdp1", "saturn", "Sega VDP1", "315-5689", "gpu",
                     clock_hz=28636360, bus_width_bits=16, endianness="big",
                     requires=["saturn.vdp1_vram_512k"], hardware_reference="Sprite/textured quad GPU"),
                inst("saturn.vdp2", "saturn", "Sega VDP2", "315-5690", "video",
                     clock_hz=28636360, bus_width_bits=16, endianness="big",
                     requires=["saturn.vdp2_vram_512k"], hardware_reference="Background/rotation/priority compositor"),
                inst("saturn.cpu_m68ec000", "saturn", "Motorola MC68EC000 Sound CPU", "MC68EC000", "audio_cpu",
                     clock_hz=11289600, bus_width_bits=16, endianness="big",
                     requires=["saturn.sound_ram_512k"], hardware_reference="11.3 MHz 68EC000 sound CPU"),
                inst("saturn.scsp_fh1", "saturn", "Yamaha SCSP (FH1)", "YMF292-F", "audio_dsp",
                     clock_hz=22579200, bus_width_bits=16, endianness="big",
                     requires=["saturn.sound_ram_512k"], hardware_reference="32-channel PCM/FM + 128-step DSP"),
                inst("saturn.work_ram_high_1m", "saturn", "Saturn Work RAM High", "1 MiB SDRAM", "memory",
                     bus_width_bits=32, endianness="big", capacity_bytes=1048576,
                     physical_layout_resolved=True, physical_chip_count=2, backend_kind="memory_bank",
                     hardware_reference="1 MiB fast Work RAM High"),
                inst("saturn.work_ram_low_1m", "saturn", "Saturn Work RAM Low", "1 MiB DRAM", "memory",
                     bus_width_bits=16, endianness="big", capacity_bytes=1048576,
                     physical_layout_resolved=True, physical_chip_count=2, backend_kind="memory_bank",
                     hardware_reference="1 MiB slower Work RAM Low"),
                inst("saturn.vdp1_vram_512k", "saturn", "VDP1 Command/Texture VRAM", "512 KiB VRAM", "vram",
                     bus_width_bits=16, endianness="big", capacity_bytes=524288,
                     physical_layout_resolved=False, backend_kind="memory_bank",
                     hardware_reference="512 KiB VDP1 VRAM (logical capacity)"),
                inst("saturn.vdp2_vram_512k", "saturn", "VDP2 Background VRAM", "512 KiB VRAM", "vram",
                     bus_width_bits=16, endianness="big", capacity_bytes=524288,
                     physical_layout_resolved=False, backend_kind="memory_bank",
                     hardware_reference="512 KiB VDP2 VRAM (logical capacity)"),
                inst("saturn.sound_ram_512k", "saturn", "SCSP Sound DRAM", "512 KiB DRAM", "sound_ram",
                     bus_width_bits=16, endianness="big", capacity_bytes=524288,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="512 KiB SCSP audio DRAM"),
            ],
        },
        # 18. Sony PlayStation
        {
            "donor_id": "ps1",
            "name": "Sony PlayStation (PS1)",
            "category": "home_console",
            "reference_revision": "NTSC PU-8 (SCPH-1001)",
            "region": "NTSC",
            "citations": ["nocash PSX-SPX Hardware Specification"],
            "instances": [
                inst("ps1.cpu_r3000a", "ps1", "LSI CW33300 (MIPS R3000A)", "CXD8530CQ", "cpu",
                     clock_hz=33868800, bus_width_bits=32, endianness="little",
                     requires_writable_ram=True,
                     hardware_reference="33.87 MHz MIPS R3000A with on-chip GTE (COP2) & MDEC"),
                inst("ps1.gte_cop2", "ps1.cpu_r3000a", "PlayStation GTE (COP2)", "CXD8530CQ", "sub_cpu",
                     clock_hz=33868800, bus_width_bits=32, endianness="little", is_subfunction=True,
                     requires=["ps1.cpu_r3000a"], hardware_reference="Geometry Transform Engine vector coprocessor"),
                inst("ps1.gpu", "ps1", "Sony PlayStation GPU", "CXD8561BQ", "gpu",
                     clock_hz=53693175, bus_width_bits=16, endianness="little",
                     requires=["ps1.vram_1m"], hardware_reference="2D/3D rasterizer GPU"),
                inst("ps1.spu", "ps1", "Sony SPU", "CXD2922Q", "audio_dsp",
                     clock_hz=44100, bus_width_bits=16, endianness="little",
                     requires=["ps1.spu_ram_512k"], hardware_reference="24-voice ADPCM + hardware reverb SPU"),
                inst("ps1.main_ram_2m", "ps1", "Main EDO DRAM", "4x 512Kx8", "memory",
                     bus_width_bits=32, endianness="little", capacity_bytes=2097152,
                     physical_layout_resolved=True, physical_chip_count=4, backend_kind="memory_bank",
                     hardware_reference="2 MiB main EDO DRAM"),
                inst("ps1.vram_1m", "ps1", "GPU VRAM", "1 MiB VRAM", "vram",
                     bus_width_bits=16, endianness="little", capacity_bytes=1048576,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="1 MiB 1024x512x16-bit framebuffer/texture VRAM"),
                inst("ps1.spu_ram_512k", "ps1", "SPU Sound DRAM", "512 KiB DRAM", "sound_ram",
                     bus_width_bits=16, endianness="little", capacity_bytes=524288,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="512 KiB SPU audio DRAM"),
            ],
        },
        # 19. Nintendo 64
        {
            "donor_id": "n64",
            "name": "Nintendo 64",
            "category": "home_console",
            "reference_revision": "NTSC NUS-CPU-04",
            "region": "NTSC",
            "citations": ["Nintendo 64 Programming Manual", "n64brew Wiki"],
            "instances": [
                inst("n64.cpu_vr4300", "n64", "NEC VR4300", "NUS-CPU-4300", "cpu",
                     clock_hz=93750000, bus_width_bits=64, endianness="big",
                     requires=["n64.rdram_4m"], hardware_reference="93.75 MHz MIPS III CPU"),
                inst("n64.rsp", "n64", "SGI Reality Signal Processor (RSP)", "RCP-NUS", "sub_cpu",
                     clock_hz=62500000, bus_width_bits=32, endianness="big",
                     requires=["n64.rsp_dmem_4k", "n64.rsp_imem_4k"],
                     hardware_reference="128-bit SIMD vector processor inside RCP"),
                inst("n64.rdp", "n64", "SGI Reality Display Processor (RDP)", "RCP-NUS", "gpu",
                     clock_hz=62500000, bus_width_bits=64, endianness="big",
                     requires=["n64.rsp"],
                     alternate_interfaces=[{"name": "direct_rdp", "waives": "n64.rsp"}],
                     hardware_reference="Z-buffered textured rasterizer inside RCP"),
                inst("n64.vi", "n64", "RCP Video Interface (VI)", "RCP-NUS", "video",
                     clock_hz=48681812, bus_width_bits=32, endianness="big",
                     hardware_reference="Scanout + anti-aliasing filter interface"),
                inst("n64.ai", "n64", "RCP Audio Interface (AI)", "RCP-NUS", "audio",
                     clock_hz=48681812, bus_width_bits=32, endianness="big",
                     hardware_reference="16-bit stereo DMA audio DAC interface"),
                inst("n64.rsp_imem_4k", "n64.rsp", "RSP IMEM", "RCP-NUS", "scratchpad",
                     bus_width_bits=32, endianness="big", is_subfunction=True, capacity_bytes=4096,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="4 KiB RSP microcode instruction SRAM"),
                inst("n64.rsp_dmem_4k", "n64.rsp", "RSP DMEM", "RCP-NUS", "scratchpad",
                     bus_width_bits=32, endianness="big", is_subfunction=True, capacity_bytes=4096,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="4 KiB RSP vector data SRAM"),
                inst("n64.rdram_4m", "n64", "Rambus RDRAM", "2x 2 MiB RDRAM", "memory",
                     bus_width_bits=32, endianness="big", capacity_bytes=4194304,
                     physical_layout_resolved=True, physical_chip_count=2, backend_kind="memory_bank",
                     hardware_reference="4 MiB stock RDRAM (expandable to 8 MiB)"),
            ],
        },
        # 20. Sega Dreamcast
        {
            "donor_id": "dreamcast",
            "name": "Sega Dreamcast",
            "category": "home_console",
            "reference_revision": "NTSC VA1 (837-13792)",
            "region": "NTSC",
            "citations": [
                "KallistiOS Dreamcast hardware diagram (kernel/arch/dreamcast/hardware/asic.c)",
                "Hitachi SH-4 Hardware Manual",
            ],
            "instances": [
                inst("dreamcast.cpu_sh4", "dreamcast", "Hitachi SH-4", "HD6417750", "cpu",
                     clock_hz=200000000, bus_width_bits=64, endianness="little",
                     requires=["dreamcast.main_ram_16m"],
                     hardware_reference="200 MHz SH-4 with 128-bit vector FPU (intended primary Quake engine CPU)"),
                inst("dreamcast.pvr2_clx2", "dreamcast", "NEC/VideoLogic PowerVR2 CLX2", "Holly", "gpu",
                     clock_hz=100000000, bus_width_bits=64, endianness="little",
                     requires=["dreamcast.vram_8m"], hardware_reference="Tile-based deferred renderer GPU"),
                inst("dreamcast.aica_arm7", "dreamcast", "Yamaha AICA ARM7DI", "315-6232", "audio_cpu",
                     clock_hz=45158400, bus_width_bits=32, endianness="little",
                     requires=["dreamcast.audio_ram_2m"], hardware_reference="ARM7DI sound controller"),
                inst("dreamcast.aica_dsp", "dreamcast.aica_arm7", "Yamaha AICA 64-ch DSP", "315-6232", "audio_dsp",
                     clock_hz=44100, bus_width_bits=16, endianness="little", is_subfunction=True,
                     requires=["dreamcast.aica_arm7", "dreamcast.audio_ram_2m"],
                     hardware_reference="64-channel ADPCM/PCM + 128-step audio DSP"),
                inst("dreamcast.main_ram_16m", "dreamcast", "Dreamcast Main SDRAM", "2x 8 MiB SDRAM", "memory",
                     bus_width_bits=64, endianness="little", capacity_bytes=16777216,
                     physical_layout_resolved=True, physical_chip_count=2, backend_kind="memory_bank",
                     hardware_reference="16 MiB main SDRAM pool"),
                inst("dreamcast.vram_8m", "dreamcast", "Dreamcast Graphics SDRAM", "4x 2 MiB SDRAM", "vram",
                     bus_width_bits=64, endianness="little", capacity_bytes=8388608,
                     physical_layout_resolved=True, physical_chip_count=4, backend_kind="memory_bank",
                     hardware_reference="8 MiB PowerVR2 texture/framebuffer SDRAM pool"),
                inst("dreamcast.audio_ram_2m", "dreamcast", "Dreamcast Audio SDRAM", "1x 2 MiB SDRAM", "sound_ram",
                     bus_width_bits=16, endianness="little", capacity_bytes=2097152,
                     physical_layout_resolved=True, physical_chip_count=1, backend_kind="memory_bank",
                     hardware_reference="2 MiB AICA audio SDRAM pool"),
            ],
        },
        # 21. Nintendo Game Boy (DMG)
        {
            "donor_id": "gameboy",
            "name": "Nintendo Game Boy (DMG)",
            "category": "handheld",
            "reference_revision": "DMG-CPU-06",
            "region": "Worldwide",
            "citations": ["Pan Docs Game Boy Technical Reference"],
            "instances": [
                inst("gameboy.cpu_lr35902", "gameboy", "Sharp LR35902 CPU", "DMG-CPU B", "cpu",
                     clock_hz=4194304, bus_width_bits=8, endianness="little",
                     requires=["gameboy.wram_8k"], hardware_reference="SM83-core 4.19 MHz handheld CPU"),
                inst("gameboy.ppu_dmg", "gameboy.cpu_lr35902", "DMG LCD PPU", "DMG-CPU B", "video",
                     clock_hz=4194304, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["gameboy.vram_8k"], hardware_reference="160x144 4-shade LCD scanout"),
                inst("gameboy.apu_dmg", "gameboy.cpu_lr35902", "DMG 4-ch APU", "DMG-CPU B", "audio",
                     clock_hz=4194304, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["gameboy.cpu_lr35902"], hardware_reference="2 pulse, 1 4-bit wave, 1 noise"),
                inst("gameboy.wram_8k", "gameboy", "Work SRAM", "LH5264N", "memory",
                     bus_width_bits=8, capacity_bytes=8192, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="8 KiB work SRAM"),
                inst("gameboy.vram_8k", "gameboy", "Video SRAM", "LH5264N", "vram",
                     bus_width_bits=8, capacity_bytes=8192, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="8 KiB tile/map VRAM"),
            ],
        },
        # 22. Nintendo Game Boy Color
        {
            "donor_id": "gbc",
            "name": "Nintendo Game Boy Color",
            "category": "handheld",
            "reference_revision": "CGB-CPU-04",
            "region": "Worldwide",
            "citations": ["Pan Docs CGB Technical Reference"],
            "instances": [
                inst("gbc.cpu_cgb", "gbc", "Sharp LR35902-CGB CPU", "CPU CGB B", "cpu",
                     clock_hz=8388608, bus_width_bits=8, endianness="little",
                     requires=["gbc.wram_32k"], hardware_reference="Dual-speed 4.19/8.39 MHz SM83"),
                inst("gbc.ppu_cgb", "gbc.cpu_cgb", "CGB Color LCD PPU", "CPU CGB B", "video",
                     clock_hz=4194304, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["gbc.vram_16k"], hardware_reference="160x144 15-bit RGB LCD controller"),
                inst("gbc.apu_cgb", "gbc.cpu_cgb", "CGB 4-ch APU", "CPU CGB B", "audio",
                     clock_hz=4194304, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["gbc.cpu_cgb"], hardware_reference="CGB 4-channel stereo APU"),
                inst("gbc.wram_32k", "gbc", "Work SRAM", "32 KiB SRAM", "memory",
                     bus_width_bits=8, capacity_bytes=32768, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="32 KiB banked work SRAM"),
                inst("gbc.vram_16k", "gbc", "Video SRAM", "16 KiB on-die SRAM", "vram",
                     bus_width_bits=8, capacity_bytes=16384, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="16 KiB dual-bank VRAM"),
            ],
        },
        # 23. Sega Game Gear
        {
            "donor_id": "gamegear",
            "name": "Sega Game Gear",
            "category": "handheld",
            "reference_revision": "VA1 (837-7719-01)",
            "region": "Worldwide",
            "citations": ["SMS Power! Game Gear Hardware Reference"],
            "instances": [
                inst("gamegear.cpu_z80a", "gamegear", "Zilog Z80A", "315-5378", "cpu",
                     clock_hz=3579545, bus_width_bits=8, endianness="little",
                     requires=["gamegear.ram_8k"], hardware_reference="3.58 MHz Z80A"),
                inst("gamegear.vdp_lcd", "gamegear", "Game Gear VDP/LCD", "315-5378", "video",
                     clock_hz=10738635, bus_width_bits=8, endianness="little",
                     requires=["gamegear.vram_16k"], hardware_reference="160x144 12-bit color backlit LCD VDP"),
                inst("gamegear.psg_stereo", "gamegear.vdp_lcd", "Game Gear Stereo PSG", "315-5378", "audio",
                     clock_hz=3579545, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["gamegear.vdp_lcd"], hardware_reference="Stereo-panned SN76489 PSG"),
                inst("gamegear.ram_8k", "gamegear", "Work SRAM", "6264 8Kx8", "memory",
                     bus_width_bits=8, capacity_bytes=8192, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="8 KiB work SRAM"),
                inst("gamegear.vram_16k", "gamegear", "Video SRAM", "16 KiB SRAM", "vram",
                     bus_width_bits=8, capacity_bytes=16384, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="16 KiB VDP SRAM"),
            ],
        },
        # 24. Atari Lynx
        {
            "donor_id": "lynx",
            "name": "Atari Lynx",
            "category": "handheld",
            "reference_revision": "Lynx II (C104471)",
            "region": "Worldwide",
            "citations": ["Atari Lynx Epyx Hardware Specification"],
            "instances": [
                inst("lynx.mikey_cpu", "lynx", "Mikey 65SC02 CPU", "C104471", "cpu",
                     clock_hz=4000000, bus_width_bits=8, endianness="little",
                     requires=["lynx.dram_64k"], hardware_reference="4 MHz 65SC02 inside Mikey ASIC"),
                inst("lynx.mikey_audio", "lynx.mikey_cpu", "Mikey 4-ch Stereo Audio", "C104471", "audio",
                     clock_hz=1000000, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["lynx.mikey_cpu"], hardware_reference="4-ch LFSR/PCM stereo synthesizer"),
                inst("lynx.suzy_blitter", "lynx", "Suzy Sprite/Math Blitter", "C104470", "gpu",
                     clock_hz=16000000, bus_width_bits=8, endianness="little",
                     requires=["lynx.dram_64k"], hardware_reference="Hardware scaling/tilt sprite engine + 16x16 math"),
                inst("lynx.dram_64k", "lynx", "Main DRAM", "2x 64Kx4 DRAM", "memory",
                     bus_width_bits=8, capacity_bytes=65536, physical_layout_resolved=True, physical_chip_count=2,
                     backend_kind="memory_bank", hardware_reference="64 KiB unified DRAM"),
            ],
        },
        # 25. Neo Geo Pocket Color
        {
            "donor_id": "ngpc",
            "name": "SNK Neo Geo Pocket Color",
            "category": "handheld",
            "reference_revision": "NEOP-A1 (1999)",
            "region": "Worldwide",
            "citations": ["Toshiba TLCS-900/H Manual", "NGPC Hardware Specification"],
            "instances": [
                inst("ngpc.cpu_tlcs900h", "ngpc", "Toshiba TLCS-900/H", "TMP95C061", "cpu",
                     clock_hz=6144000, bus_width_bits=16, endianness="little",
                     requires=["ngpc.ram_12k"], hardware_reference="6.144 MHz 16-bit CPU"),
                inst("ngpc.cpu_z80a", "ngpc", "Zilog Z80A Sound CPU", "Z80A", "audio_cpu",
                     clock_hz=3072000, bus_width_bits=8, endianness="little",
                     requires=["ngpc.z80_ram_4k"], hardware_reference="3.072 MHz Z80 sound controller"),
                inst("ngpc.k2ge_video", "ngpc", "SNK K2GE Color LCD", "K2GE", "video",
                     clock_hz=6144000, bus_width_bits=16, endianness="little",
                     requires=["ngpc.vram_16k"], hardware_reference="160x152 12-bit color LCD"),
                inst("ngpc.t6w28_psg", "ngpc", "Toshiba T6W28 Stereo PSG", "T6W28", "audio",
                     clock_hz=3072000, bus_width_bits=8, endianness="little",
                     hardware_reference="Dual-channel stereo SN76489 derivative + 2x 8-bit DAC"),
                inst("ngpc.ram_12k", "ngpc", "Main SRAM", "12 KiB SRAM", "memory",
                     bus_width_bits=16, capacity_bytes=12288, physical_layout_resolved=False,
                     backend_kind="memory_bank", hardware_reference="12 KiB main RAM (logical capacity)"),
                inst("ngpc.z80_ram_4k", "ngpc", "Z80 Shared SRAM", "4 KiB SRAM", "sound_ram",
                     bus_width_bits=8, capacity_bytes=4096, physical_layout_resolved=False,
                     backend_kind="memory_bank", hardware_reference="4 KiB Z80 shared RAM"),
                inst("ngpc.vram_16k", "ngpc", "K2GE Video SRAM", "16 KiB VRAM", "vram",
                     bus_width_bits=16, capacity_bytes=16384, physical_layout_resolved=False,
                     backend_kind="memory_bank", hardware_reference="16 KiB K2GE VRAM"),
            ],
        },
        # 26. Bandai WonderSwan Color
        {
            "donor_id": "wsc",
            "name": "Bandai WonderSwan Color",
            "category": "handheld",
            "reference_revision": "SWJ-001 (2000, Dreamcast-era handheld boundary)",
            "region": "NTSC-J",
            "citations": ["WSMan / WonderSwan Color Hardware Reference"],
            "instances": [
                inst("wsc.cpu_v30mz", "wsc", "NEC V30MZ (x86-186)", "V30MZ", "cpu",
                     clock_hz=3072000, bus_width_bits=16, endianness="little",
                     requires=["wsc.sram_64k"], hardware_reference="3.072 MHz 16-bit 80186-compatible CPU"),
                inst("wsc.sphinx_video", "wsc", "SPHINX Color LCD", "SPHINX", "video",
                     clock_hz=3072000, bus_width_bits=16, endianness="little",
                     requires=["wsc.sram_64k"], hardware_reference="224x144 12-bit color LCD"),
                inst("wsc.sphinx_audio", "wsc.sphinx_video", "SPHINX 4-ch Wavetable Audio", "SPHINX", "audio",
                     clock_hz=3072000, bus_width_bits=8, endianness="little", is_subfunction=True,
                     requires=["wsc.sphinx_video"], hardware_reference="4-channel stereo wavetable + noise/hypervoice"),
                inst("wsc.sram_64k", "wsc", "Shared Work/Video SRAM", "64 KiB SRAM", "memory",
                     bus_width_bits=16, capacity_bytes=65536, physical_layout_resolved=True, physical_chip_count=1,
                     backend_kind="memory_bank", hardware_reference="64 KiB unified SRAM"),
            ],
        },
    ]

    return {
        "schema_version": "boothush.catalog.v1",
        "selection_policy": {
            "scope": "Mainstream home game consoles from Atari 2600 (1977) through Sega Dreamcast (1998/1999) plus mainstream programmable LCD handhelds through the Dreamcast era (ending with WonderSwan Color, 2000).",
            "included_families": [d["donor_id"] for d in donors],
            "excluded_families": [
                {"name": "Tiger-style single-game LCD handhelds", "reason": "Non-programmable fixed-segment devices"},
                {"name": "Game Boy Advance (2001) and later handhelds", "reason": "Post-Dreamcast-era handheld cutoff"},
                {"name": "PlayStation 2 (2000) / GameCube / Xbox", "reason": "Post-Dreamcast home console generation"},
                {"name": "Home computers (C64, Amiga, Apple II, PC)", "reason": "General-purpose computers outside console scope"},
            ],
            "borderline_evaluations": [
                {"name": "Vectrex (1982)", "disposition": "excluded", "reason": "Built-in monochrome CRT vector display; excluded from raster/LCD donor set."},
                {"name": "Atari Jaguar CD (1995)", "disposition": "excluded_optional_addon", "reason": "Low-volume optical add-on with no distinct main compute silicon; base Jaguar included."},
                {"name": "Sega CD & Sega 32X", "disposition": "included_distinct_expansion_only", "reason": "High-profile mainstream Genesis expansions with distinct CPUs/ASICs/RAM; base Genesis reconciled once."},
                {"name": "Optional cartridge coprocessors (Super FX, SA-1, SVP)", "disposition": "excluded_from_base_motherboard", "reason": "Cartridge-specific silicon, not motherboard hardware."},
            ],
            "physical_layout_honesty": "Banks with physical_layout_resolved=false record verified logical capacity while leaving exact PCB IC count null until reconciled against board photos.",
        },
        "donors": donors,
    }


def build_full_selection():
    """Full-board selection: ALL catalog donors enabled + explicit custom board bridges, helpers, and boot/exec routes."""
    helpers = [
        inst("board.addr_decoder_m68k", "board", "68000 Main Address Decoder", "v1", "decoder",
             clock_hz=7670454, bus_width_bits=16, endianness="big", backend_kind="helper_decoder",
             hardware_reference="Decodes 68000 boot ROM, 64 KiB work RAM, banked transfer window, VDP, SPC700 byte-lane bridge, and 6507 input latch"),
        inst("board.bridge_2600_to_m68k", "board", "6507->68000 Clock-Domain Handshake Latch", "v1", "bridge",
             clock_hz=7670454, bus_width_bits=8, endianness="big", backend_kind="helper_latch",
             hardware_reference="Cartridge-side 1-byte latch + ready/ack/seq flags crossing 1.19 MHz 6507 to 7.67 MHz 68000 (0x400001 data, 0x400003 status, 0x400005 ack; 2 wait states)"),
        inst("board.bridge_m68k_to_spc700", "board", "68000->SPC700 Odd-Byte-Lane Bridge", "v1", "bridge",
             clock_hz=7670454, bus_width_bits=8, endianness="big", backend_kind="helper_bridge",
             hardware_reference="Maps 68000 odd byte lanes 0x300001/3/5/7 to SNES SPC700 CPUIO0..3 (rejects even/word/long accesses; 4 wait states)"),
        inst("board.bank_sel_m68k_xfer", "board", "68000 Transfer Bank Selector", "v1", "helper",
             clock_hz=7670454, bus_width_bits=16, endianness="big", backend_kind="helper_bank_selector",
             hardware_reference="Selects 64 KiB page of dreamcast.main_ram_16m into 68000 window 0x200000-0x20FFFF via register 0x400010"),
        inst("board.display_compositor", "board", "Board Display Compositor", "v1", "display_compositor",
             clock_hz=13423294, bus_width_bits=24, endianness="little", backend_kind="helper_compositor",
             hardware_reference="Composites Genesis 315-5313 320x224 main view with timed Atari 2600 TIA 16-scanline HUD gauge into 320x240 RGB24 PPM"),
        inst("board.audio_mixer", "board", "Board Deterministic Audio Mixer", "v1", "audio_mixer",
             clock_hz=44100, bus_width_bits=16, endianness="little", backend_kind="helper_mixer",
             hardware_reference="44.1 kHz 16-bit deterministic integer mixer combining per-chip lossless stems (TIA audio + S-DSP + future sound chips)"),
    ]

    address_maps = [
        # Genesis 68000 (boot & I/O/PVS coordinator)
        {"master_id": "genesis.cpu_m68000", "base": 0x000000, "size": 0x020000, "target_id": "genesis.boot_rom_128k",
         "via_id": "board.addr_decoder_m68k", "target_offset": 0, "read": True, "write": False, "exec": True,
         "allowed_widths": [1, 2, 4], "wait_states": 0, "notes": "Read-only boot ROM + reset vectors"},
        {"master_id": "genesis.cpu_m68000", "base": 0x100000, "size": 0x010000, "target_id": "genesis.work_ram_64k",
         "via_id": "board.addr_decoder_m68k", "target_offset": 0, "read": True, "write": True, "exec": True,
         "allowed_widths": [1, 2, 4], "wait_states": 0, "notes": "64 KiB Genesis main work RAM (no duplicate store)"},
        {"master_id": "genesis.cpu_m68000", "base": 0x200000, "size": 0x010000, "target_id": "dreamcast.main_ram_16m",
         "via_id": "board.bank_sel_m68k_xfer", "target_offset": 0, "read": True, "write": True, "exec": False,
         "allowed_widths": [1, 2, 4], "bank_register": 0x400010, "bank_size": 0x10000, "bank_count": 256,
         "wait_states": 2, "notes": "64 KiB banked transfer window into Dreamcast 16 MiB main SDRAM"},
        {"master_id": "genesis.cpu_m68000", "base": 0x300000, "size": 0x000008, "target_id": "snes.cpu_spc700",
         "via_id": "board.bridge_m68k_to_spc700", "target_offset": 0, "read": True, "write": True, "exec": False,
         "allowed_widths": [1], "byte_lane": "odd", "wait_states": 4,
         "notes": "Odd byte lanes 0x300001/3/5/7 -> SNES SPC700 CPUIO0..3"},
        {"master_id": "genesis.cpu_m68000", "base": 0x400000, "size": 0x000006, "target_id": "board.bridge_2600_to_m68k",
         "via_id": "board.addr_decoder_m68k", "target_offset": 0, "read": True, "write": True, "exec": False,
         "allowed_widths": [1], "byte_lane": "odd", "wait_states": 2,
         "notes": "Receive-data (0x400001), status (0x400003), ack (0x400005) from Atari 2600 6507"},
        {"master_id": "genesis.cpu_m68000", "base": 0x400010, "size": 0x000002, "target_id": "board.bank_sel_m68k_xfer",
         "via_id": "board.addr_decoder_m68k", "target_offset": 0, "read": True, "write": True, "exec": False,
         "allowed_widths": [1, 2], "wait_states": 1, "notes": "Transfer bank selector register (0..255)"},
        {"master_id": "genesis.cpu_m68000", "base": 0xC00000, "size": 0x000010, "target_id": "genesis.vdp_315_5313",
         "via_id": "board.addr_decoder_m68k", "target_offset": 0, "read": True, "write": True, "exec": False,
         "allowed_widths": [2, 4], "wait_states": 1, "notes": "Genesis 315-5313 VDP data (0xC00000) & control (0xC00004) ports"},

        # Atari 2600 6507 (13-bit address space 0x0000-0x1FFF)
        {"master_id": "atari2600.cpu_6507", "base": 0x0000, "size": 0x0080, "target_id": "atari2600.tia_co10444",
         "target_offset": 0, "read": True, "write": True, "exec": False, "allowed_widths": [1], "wait_states": 0,
         "notes": "TIA registers (video + AUDC/AUDF/AUDV audio)"},
        {"master_id": "atari2600.cpu_6507", "base": 0x0080, "size": 0x0080, "target_id": "atari2600.riot_ram_128b",
         "target_offset": 0, "read": True, "write": True, "exec": False, "allowed_widths": [1], "wait_states": 0,
         "notes": "128 B RIOT local zero-page/stack RAM"},
        {"master_id": "atari2600.cpu_6507", "base": 0x0180, "size": 0x0080, "target_id": "atari2600.riot_ram_128b",
         "target_offset": 0, "alias_mask": 0x7F, "read": True, "write": True, "exec": False, "allowed_widths": [1],
         "wait_states": 0, "notes": "128 B RIOT stack mirror ($0180-$01FF)"},
        {"master_id": "atari2600.cpu_6507", "base": 0x0280, "size": 0x0020, "target_id": "atari2600.riot_6532",
         "target_offset": 0, "read": True, "write": True, "exec": False, "allowed_widths": [1], "wait_states": 0,
         "notes": "RIOT I/O (SWCHA=$0280) and timers"},
        {"master_id": "atari2600.cpu_6507", "base": 0x0F80, "size": 0x0004, "target_id": "board.bridge_2600_to_m68k",
         "target_offset": 0, "read": True, "write": True, "exec": False, "allowed_widths": [1], "wait_states": 1,
         "notes": "Decoded cartridge-side output latch ($0F80 data write, $0F81 status read, $0F82 seq)"},
        {"master_id": "atari2600.cpu_6507", "base": 0x1000, "size": 0x1000, "target_id": "atari2600.boot_rom_4k",
         "target_offset": 0, "read": True, "write": False, "exec": True, "allowed_widths": [1], "wait_states": 0,
         "notes": "4 KiB 6507 cartridge ROM ($1000-$1FFF, reset vector $1FFC)"},

        # SNES SPC700 (16-bit 64 KiB address space)
        {"master_id": "snes.cpu_spc700", "base": 0x0000, "size": 0x10000, "target_id": "snes.aram_64k",
         "target_offset": 0, "read": True, "write": True, "exec": True, "allowed_widths": [1], "wait_states": 0,
         "notes": "64 KiB SPC700 ARAM ($00F0-$00FF overlaid by internal S-SMP/CPUIO/DSP regs)"},

        # NES 2A03 (for board memory reachability)
        {"master_id": "nes.cpu_2a03", "base": 0x0000, "size": 0x2000, "target_id": "nes.ram_2k",
         "target_offset": 0, "alias_mask": 0x07FF, "read": True, "write": True, "exec": False,
         "allowed_widths": [1], "wait_states": 0, "notes": "2 KiB stock NES RAM mirrored to $1FFF"},
        {"master_id": "nes.cpu_2a03", "base": 0x8000, "size": 0x8000, "target_id": "nes.boot_rom_32k",
         "target_offset": 0, "read": True, "write": False, "exec": True, "allowed_widths": [1], "wait_states": 0,
         "notes": "32 KiB NES PRG ROM"},

        # PS1 R3000A stock RAM mapping
        {"master_id": "ps1.cpu_r3000a", "base": 0x00000000, "size": 0x00200000, "target_id": "ps1.main_ram_2m",
         "target_offset": 0, "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4], "wait_states": 0},
    ]

    routes = [
        {"route_id": "route.2600_input_to_m68k", "from_id": "atari2600.cpu_6507", "to_id": "genesis.cpu_m68000",
         "via_id": "board.bridge_2600_to_m68k", "kind": "handshake_latch", "width_bits": 8, "wait_states": 2,
         "protocol": "seq_ready_ack_1byte"},
        {"route_id": "route.m68k_to_spc700", "from_id": "genesis.cpu_m68000", "to_id": "snes.cpu_spc700",
         "via_id": "board.bridge_m68k_to_spc700", "kind": "byte_lane_mailbox", "width_bits": 8, "wait_states": 4,
         "protocol": "spc700_cpuio_4port"},
        {"route_id": "route.spc700_to_sdsp", "from_id": "snes.cpu_spc700", "to_id": "snes.dsp_sdsp",
         "kind": "register_bus", "width_bits": 8, "wait_states": 0, "protocol": "sdsp_f2_f3"},
        {"route_id": "route.m68k_to_vdp", "from_id": "genesis.cpu_m68000", "to_id": "genesis.vdp_315_5313",
         "via_id": "board.addr_decoder_m68k", "kind": "mmio_16bit", "width_bits": 16, "wait_states": 1,
         "protocol": "vdp_data_ctrl"},
        {"route_id": "route.vdp_to_compositor", "from_id": "genesis.vdp_315_5313", "to_id": "board.display_compositor",
         "kind": "video_scanout", "width_bits": 24, "wait_states": 0, "protocol": "rgb24_320x224"},
        {"route_id": "route.tia_to_compositor", "from_id": "atari2600.tia_co10444", "to_id": "board.display_compositor",
         "kind": "video_scanout", "width_bits": 24, "wait_states": 0, "protocol": "timed_tia_scanlines_16"},
        {"route_id": "route.sdsp_to_mixer", "from_id": "snes.dsp_sdsp", "to_id": "board.audio_mixer",
         "kind": "audio_pcm", "width_bits": 16, "wait_states": 0, "protocol": "pcm_32k_to_44k1"},
        {"route_id": "route.tia_audio_to_mixer", "from_id": "atari2600.tia_audio", "to_id": "board.audio_mixer",
         "kind": "audio_pcm", "width_bits": 16, "wait_states": 0, "protocol": "pcm_31k4_to_44k1"},
    ]

    display_modes = [
        {"device_id": "genesis.vdp_315_5313", "memory_id": "genesis.vram_64k", "mode_name": "H40_320x224_4bpp_tiles",
         "width": 320, "height": 224, "bpp": 4, "overhead_bytes": 4096},
        {"device_id": "atari2600.tia_co10444", "memory_id": "", "mode_name": "TIA_timed_16line_hud_gauge",
         "tia_mode": "timed_tia_writes", "width": 160, "height": 16, "bpp": 8, "overhead_bytes": 0},
    ]

    return {
        "schema_version": "boothush.selection.v1",
        "board_id": "idea0002-full-v1",
        "description": "IDEA-0002 flagship all-enabled custom console combining all 26 mainstream home consoles and LCD handhelds from Atari 2600 through Dreamcast.",
        "catalog_path": "catalog.json",
        "include_donors": ["*"],
        "exclude_instances": [],
        "boot_cpu": "genesis.cpu_m68000",
        "primary_cpu": "dreamcast.cpu_sh4",
        "timing_model": "rational_exact_u128",
        "memory_overrides": [],
        "helpers": helpers,
        "address_maps": address_maps,
        "routes": routes,
        "display_modes": display_modes,
        "guest_abi": {
            "version": 1,
            "m68k_boot_rom_base": 0x000000,
            "m68k_boot_rom_size": 0x020000,
            "m68k_work_ram_base": 0x100000,
            "m68k_work_ram_size": 0x010000,
            "m68k_xfer_window_base": 0x200000,
            "m68k_xfer_window_size": 0x010000,
            "m68k_xfer_bank_reg": 0x400010,
            "m68k_spc_port_addrs": [0x300001, 0x300003, 0x300005, 0x300007],
            "m68k_input_data_addr": 0x400001,
            "m68k_input_status_addr": 0x400003,
            "m68k_input_ack_addr": 0x400005,
            "m68k_vdp_data_addr": 0xC00000,
            "m68k_vdp_ctrl_addr": 0xC00004,
            "a2600_latch_data_addr": 0x0F80,
            "a2600_latch_status_addr": 0x0F81,
            "a2600_riot_ram_base": 0x0080,
            "a2600_riot_swcha_addr": 0x0280,
            "a2600_rom_base": 0x1000,
            "spc700_aram_size": 0x10000,
            "spc700_driver_entry": 0x0200,
        },
        "output_contracts": {
            "compositor": {"width": 320, "height": 240, "format": "PPM_P6_RGB24", "vdp_rows": [0, 224], "tia_hud_rows": [224, 240]},
            "audio": {"sample_rate_hz": 44100, "channels": 1, "bits": 16, "format": "WAV_PCM16"},
        },
    }


def build_fixtures():
    fixtures = {}

    # 1a. NES with Dreamcast 16 MiB main RAM (valid, executable!)
    fixtures["nes_dreamcast_16m_ram"] = {
        "schema_version": "boothush.selection.v1",
        "board_id": "fixture-nes-dreamcast-16m",
        "description": "NES 2A03 with Dreamcast 16 MiB main SDRAM (2 KiB fixed + 8 KiB banked $6000-$7FFF with 11-bit selector).",
        "catalog_path": "../catalog.json",
        "include_donors": ["nes", "dreamcast"],
        "exclude_instances": ["dreamcast.cpu_sh4", "dreamcast.pvr2_clx2", "dreamcast.aica_arm7",
                              "dreamcast.aica_dsp", "dreamcast.vram_8m", "dreamcast.audio_ram_2m"],
        "boot_cpu": "nes.cpu_2a03",
        "memory_overrides": [
            {"instance_id": "nes.ram_2k", "mode": "disabled", "notes": "Stock 2 KiB NES SRAM replaced by Dreamcast 16 MiB SDRAM"},
        ],
        "helpers": [
            inst("fixture.dc_bank_ctrl", "board", "11-bit Dreamcast SDRAM Bank Controller", "v1", "helper",
                 clock_hz=1789773, bus_width_bits=8, endianness="little", backend_kind="helper_bank_selector",
                 hardware_reference="11-bit bank register at $5000 (low 8 bits) / $5001 (high 3 bits) selecting 2048 x 8 KiB banks"),
        ],
        "address_maps": [
            {"master_id": "nes.cpu_2a03", "base": 0x0000, "size": 0x2000, "target_id": "dreamcast.main_ram_16m",
             "via_id": "fixture.dc_bank_ctrl", "target_offset": 0, "alias_mask": 0x07FF,
             "read": True, "write": True, "exec": False, "allowed_widths": [1],
             "notes": "First 2 KiB of Dreamcast SDRAM fixed as NES zero-page/stack/work RAM with standard $0000-$1FFF mirrors; bank 0 overlaps this fixed region."},
            {"master_id": "nes.cpu_2a03", "base": 0x5000, "size": 0x0002, "target_id": "fixture.dc_bank_ctrl",
             "target_offset": 0, "read": True, "write": True, "exec": False, "allowed_widths": [1],
             "notes": "11-bit bank selector ($5000 lo, $5001 hi[2:0], reset bank 1)"},
            {"master_id": "nes.cpu_2a03", "base": 0x6000, "size": 0x2000, "target_id": "dreamcast.main_ram_16m",
             "via_id": "fixture.dc_bank_ctrl", "target_offset": 0, "read": True, "write": True, "exec": False,
             "allowed_widths": [1], "bank_register": 0x5000, "bank_size": 8192, "bank_count": 2048,
             "notes": "8 KiB banked window across full 16 MiB (banks 0..2047)"},
            {"master_id": "nes.cpu_2a03", "base": 0x8000, "size": 0x8000, "target_id": "nes.boot_rom_32k",
             "target_offset": 0, "read": True, "write": False, "exec": True, "allowed_widths": [1]},
        ],
        "routes": [
            {"route_id": "r.nes_dc_ram", "from_id": "nes.cpu_2a03", "to_id": "dreamcast.main_ram_16m",
             "via_id": "fixture.dc_bank_ctrl", "kind": "banked_ram", "width_bits": 8, "wait_states": 1},
        ],
    }

    # 1b. Invalid NES + Dreamcast RAM with controller removed -> missing_route_controller
    invalid_nes_dc = json.loads(json.dumps(fixtures["nes_dreamcast_16m_ram"]))
    invalid_nes_dc["board_id"] = "fixture-nes-dreamcast-16m-no-ctrl-invalid"
    invalid_nes_dc["helpers"] = []
    invalid_nes_dc["address_maps"] = [m for m in invalid_nes_dc["address_maps"] if m["target_id"] != "fixture.dc_bank_ctrl"]
    fixtures["nes_dreamcast_16m_no_ctrl_invalid"] = invalid_nes_dc

    # 2. NES with ALL Dreamcast pools (16 MiB main, 8 MiB graphics, 2 MiB audio distinctly routed)
    fixtures["nes_dreamcast_all_pools"] = {
        "schema_version": "boothush.selection.v1",
        "board_id": "fixture-nes-dreamcast-all-pools",
        "description": "NES 2A03 with distinct Dreamcast 16 MiB main, 8 MiB graphics, and 2 MiB audio pools.",
        "catalog_path": "../catalog.json",
        "include_donors": ["nes", "dreamcast"],
        "exclude_instances": ["dreamcast.cpu_sh4", "dreamcast.pvr2_clx2", "dreamcast.aica_arm7", "dreamcast.aica_dsp"],
        "boot_cpu": "nes.cpu_2a03",
        "helpers": [
            inst("fixture.dc_main_ctrl", "board", "Main Pool Bank Controller", "v1", "helper",
                 clock_hz=1789773, bus_width_bits=8, backend_kind="helper_bank_selector"),
            inst("fixture.dc_vram_ctrl", "board", "Graphics Pool Bank Controller", "v1", "helper",
                 clock_hz=1789773, bus_width_bits=8, backend_kind="helper_bank_selector"),
            inst("fixture.dc_aram_ctrl", "board", "Audio Pool Bank Controller", "v1", "helper",
                 clock_hz=1789773, bus_width_bits=8, backend_kind="helper_bank_selector"),
        ],
        "address_maps": [
            {"master_id": "nes.cpu_2a03", "base": 0x0000, "size": 0x2000, "target_id": "nes.ram_2k",
             "target_offset": 0, "alias_mask": 0x07FF, "read": True, "write": True, "exec": False, "allowed_widths": [1]},
            {"master_id": "nes.cpu_2a03", "base": 0x5000, "size": 0x0002, "target_id": "fixture.dc_main_ctrl",
             "target_offset": 0, "read": True, "write": True, "exec": False, "allowed_widths": [1]},
            {"master_id": "nes.cpu_2a03", "base": 0x5010, "size": 0x0002, "target_id": "fixture.dc_vram_ctrl",
             "target_offset": 0, "read": True, "write": True, "exec": False, "allowed_widths": [1]},
            {"master_id": "nes.cpu_2a03", "base": 0x5020, "size": 0x0002, "target_id": "fixture.dc_aram_ctrl",
             "target_offset": 0, "read": True, "write": True, "exec": False, "allowed_widths": [1]},
            {"master_id": "nes.cpu_2a03", "base": 0x6000, "size": 0x0800, "target_id": "dreamcast.main_ram_16m",
             "via_id": "fixture.dc_main_ctrl", "target_offset": 0, "read": True, "write": True, "exec": False,
             "allowed_widths": [1], "bank_register": 0x5000, "bank_size": 2048, "bank_count": 8192},
            {"master_id": "nes.cpu_2a03", "base": 0x6800, "size": 0x0800, "target_id": "dreamcast.vram_8m",
             "via_id": "fixture.dc_vram_ctrl", "target_offset": 0, "read": True, "write": True, "exec": False,
             "allowed_widths": [1], "bank_register": 0x5010, "bank_size": 2048, "bank_count": 4096},
            {"master_id": "nes.cpu_2a03", "base": 0x7000, "size": 0x0800, "target_id": "dreamcast.audio_ram_2m",
             "via_id": "fixture.dc_aram_ctrl", "target_offset": 0, "read": True, "write": True, "exec": False,
             "allowed_widths": [1], "bank_register": 0x5020, "bank_size": 2048, "bank_count": 1024},
            {"master_id": "nes.cpu_2a03", "base": 0x8000, "size": 0x8000, "target_id": "nes.boot_rom_32k",
             "target_offset": 0, "read": True, "write": False, "exec": True, "allowed_widths": [1]},
        ],
        "routes": [
            {"route_id": "r.pool_main", "from_id": "nes.cpu_2a03", "to_id": "dreamcast.main_ram_16m", "via_id": "fixture.dc_main_ctrl", "kind": "banked_ram"},
            {"route_id": "r.pool_vram", "from_id": "nes.cpu_2a03", "to_id": "dreamcast.vram_8m", "via_id": "fixture.dc_vram_ctrl", "kind": "banked_ram"},
            {"route_id": "r.pool_aram", "from_id": "nes.cpu_2a03", "to_id": "dreamcast.audio_ram_2m", "via_id": "fixture.dc_aram_ctrl", "kind": "banked_ram"},
        ],
    }

    # 3a. N64-style logic with 32X memory (REJECTED flat 320x240x16bpp = 153600 > 131072)
    fixtures["n64_32x_memory_flat320x240_invalid"] = {
        "schema_version": "boothush.selection.v1",
        "board_id": "fixture-n64-32x-flat-invalid",
        "description": "N64 RCP logic paired with Sega 32X memory attempting illegal flat 320x240x2B (153,600 B) in one 128 KiB display store.",
        "catalog_path": "../catalog.json",
        "include_donors": ["n64", "sega32x", "genesis"],
        "exclude_instances": ["n64.cpu_vr4300", "n64.rdram_4m", "genesis.cpu_z80a", "genesis.vdp_315_5313",
                              "genesis.psg_sn76489", "genesis.fm_ym2612", "genesis.vram_64k", "genesis.cram_128b",
                              "genesis.z80_sram_8k", "sega32x.cpu_sh2_master", "sega32x.cpu_sh2_slave",
                              "sega32x.vdp_315_5781", "sega32x.pwm_audio"],
        "boot_cpu": "genesis.cpu_m68000",
        "address_maps": [
            {"master_id": "genesis.cpu_m68000", "base": 0x000000, "size": 0x020000, "target_id": "genesis.boot_rom_128k",
             "read": True, "write": False, "exec": True, "allowed_widths": [1, 2, 4]},
            {"master_id": "genesis.cpu_m68000", "base": 0x100000, "size": 0x010000, "target_id": "genesis.work_ram_64k",
             "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4]},
            {"master_id": "genesis.cpu_m68000", "base": 0x200000, "size": 0x040000, "target_id": "sega32x.sdram_256k",
             "read": True, "write": True, "exec": False, "allowed_widths": [1, 2, 4]},
        ],
        "display_modes": [
            {"device_id": "n64.vi", "memory_id": "sega32x.fb_dram_0_128k", "mode_name": "flat_320x240_rgba5551",
             "width": 320, "height": 240, "bpp": 16, "overhead_bytes": 0},
        ],
        "routes": [],
    }

    # 3b. N64-style logic with 32X memory (VALID feasible 320x224x8bpp + 512B line table = 72,192 B <= 131,072 B)
    valid_n64_32x = json.loads(json.dumps(fixtures["n64_32x_memory_flat320x240_invalid"]))
    valid_n64_32x["board_id"] = "fixture-n64-32x-packed-valid"
    valid_n64_32x["description"] = "N64 RCP logic paired with 32X 256 KiB work SDRAM + dual 128 KiB display stores using feasible packed 320x224x8bpp + 512 B line table."
    valid_n64_32x["display_modes"] = [
        {"device_id": "n64.vi", "memory_id": "sega32x.fb_dram_0_128k", "mode_name": "packed_320x224_8bpp_plus_linetable_front",
         "width": 320, "height": 224, "bpp": 8, "overhead_bytes": 512},
        {"device_id": "n64.rdp", "memory_id": "sega32x.fb_dram_1_128k", "mode_name": "packed_320x224_8bpp_plus_linetable_back",
         "width": 320, "height": 224, "bpp": 8, "overhead_bytes": 512},
    ]
    fixtures["n64_32x_memory_packed_valid"] = valid_n64_32x

    # 4a/b/c/d. PlayStation memory choices: 128 MiB expansion, 640 KiB cap, Saturn high+low transplant, broken stranded master
    ps1_base = {
        "schema_version": "boothush.selection.v1",
        "catalog_path": "../catalog.json",
        "include_donors": ["ps1", "genesis"],
        "exclude_instances": ["genesis.cpu_z80a", "genesis.vdp_315_5313", "genesis.psg_sn76489",
                              "genesis.fm_ym2612", "genesis.vram_64k", "genesis.cram_128b", "genesis.z80_sram_8k"],
        "boot_cpu": "genesis.cpu_m68000",
        "address_maps": [
            {"master_id": "genesis.cpu_m68000", "base": 0x000000, "size": 0x020000, "target_id": "genesis.boot_rom_128k",
             "read": True, "write": False, "exec": True, "allowed_widths": [1, 2, 4]},
            {"master_id": "genesis.cpu_m68000", "base": 0x100000, "size": 0x010000, "target_id": "genesis.work_ram_64k",
             "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4]},
        ],
        "routes": [],
    }

    ps1_128m = json.loads(json.dumps(ps1_base))
    ps1_128m["board_id"] = "fixture-ps1-ram-128m-expansion"
    ps1_128m["description"] = "PlayStation with 128 MiB main RAM expansion; VRAM and SPU RAM independently preserved."
    ps1_128m["memory_overrides"] = [{"instance_id": "ps1.main_ram_2m", "mode": "expansion", "usable_bytes": 134217728}]
    ps1_128m["address_maps"].append({"master_id": "ps1.cpu_r3000a", "base": 0x00000000, "size": 134217728,
                                     "target_id": "ps1.main_ram_2m", "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4]})
    fixtures["ps1_ram_128m_expansion"] = ps1_128m

    ps1_640k = json.loads(json.dumps(ps1_base))
    ps1_640k["board_id"] = "fixture-ps1-ram-640k-cap"
    ps1_640k["description"] = "PlayStation main RAM capped at 640 KiB (655,360 bytes)."
    ps1_640k["memory_overrides"] = [{"instance_id": "ps1.main_ram_2m", "mode": "cap", "usable_bytes": 655360}]
    ps1_640k["address_maps"].append({"master_id": "ps1.cpu_r3000a", "base": 0x00000000, "size": 655360,
                                     "target_id": "ps1.main_ram_2m", "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4]})
    fixtures["ps1_ram_640k_cap"] = ps1_640k

    ps1_saturn = json.loads(json.dumps(ps1_base))
    ps1_saturn["board_id"] = "fixture-ps1-saturn-banks-transplant"
    ps1_saturn["description"] = "PlayStation stock main RAM disabled and transplanted to distinct Saturn Work RAM High (1 MiB, 0 wait) and Low (1 MiB, 2 wait)."
    ps1_saturn["include_donors"] = ["ps1", "saturn", "genesis"]
    ps1_saturn["exclude_instances"] += ["saturn.cpu_sh2_master", "saturn.cpu_sh2_slave", "saturn.scu",
                                        "saturn.vdp1", "saturn.vdp2", "saturn.cpu_m68ec000", "saturn.scsp_fh1",
                                        "saturn.vdp1_vram_512k", "saturn.vdp2_vram_512k", "saturn.sound_ram_512k"]
    ps1_saturn["memory_overrides"] = [{"instance_id": "ps1.main_ram_2m", "mode": "disabled", "notes": "Removed in favor of Saturn banks"}]
    ps1_saturn["address_maps"].extend([
        {"master_id": "ps1.cpu_r3000a", "base": 0x00000000, "size": 1048576, "target_id": "saturn.work_ram_high_1m",
         "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4], "wait_states": 0},
        {"master_id": "ps1.cpu_r3000a", "base": 0x00200000, "size": 1048576, "target_id": "saturn.work_ram_low_1m",
         "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4], "wait_states": 2},
    ])
    fixtures["ps1_saturn_banks_transplant"] = ps1_saturn

    ps1_stranded = json.loads(json.dumps(ps1_base))
    ps1_stranded["board_id"] = "fixture-ps1-stranded-master-invalid"
    ps1_stranded["description"] = "PlayStation stock main RAM disabled with no replacement route -> stranded master."
    ps1_stranded["memory_overrides"] = [{"instance_id": "ps1.main_ram_2m", "mode": "disabled"}]
    fixtures["ps1_stranded_master_invalid"] = ps1_stranded

    # 5a/b. Genesis CPU+video with SNES sound (valid vs audio CPU removed with bridge kept -> invalid!)
    gen_snes = {
        "schema_version": "boothush.selection.v1",
        "board_id": "fixture-genesis-snes-sound",
        "description": "Genesis 68000 + 315-5313 VDP wired across odd-byte-lane bridge to SNES SPC700 + S-DSP + 64 KiB ARAM.",
        "catalog_path": "../catalog.json",
        "include_donors": ["genesis", "snes"],
        "exclude_instances": ["genesis.cpu_z80a", "genesis.fm_ym2612", "genesis.z80_sram_8k",
                              "snes.cpu_5a22", "snes.ppu1_5c77", "snes.ppu2_5c78", "snes.wram_128k", "snes.vram_64k"],
        "boot_cpu": "genesis.cpu_m68000",
        "helpers": [
            inst("board.bridge_m68k_to_spc700", "board", "68000->SPC700 Odd-Byte-Lane Bridge", "v1", "bridge",
                 clock_hz=7670454, bus_width_bits=8, endianness="big", backend_kind="helper_bridge"),
        ],
        "address_maps": [
            {"master_id": "genesis.cpu_m68000", "base": 0x000000, "size": 0x020000, "target_id": "genesis.boot_rom_128k",
             "read": True, "write": False, "exec": True, "allowed_widths": [1, 2, 4]},
            {"master_id": "genesis.cpu_m68000", "base": 0x100000, "size": 0x010000, "target_id": "genesis.work_ram_64k",
             "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4]},
            {"master_id": "genesis.cpu_m68000", "base": 0x300000, "size": 0x000008, "target_id": "snes.cpu_spc700",
             "via_id": "board.bridge_m68k_to_spc700", "read": True, "write": True, "exec": False,
             "allowed_widths": [1], "byte_lane": "odd", "wait_states": 4},
            {"master_id": "genesis.cpu_m68000", "base": 0xC00000, "size": 0x000010, "target_id": "genesis.vdp_315_5313",
             "read": True, "write": True, "exec": False, "allowed_widths": [2, 4], "wait_states": 1},
            {"master_id": "snes.cpu_spc700", "base": 0x0000, "size": 0x10000, "target_id": "snes.aram_64k",
             "read": True, "write": True, "exec": True, "allowed_widths": [1]},
        ],
        "routes": [
            {"route_id": "r.gen_spc", "from_id": "genesis.cpu_m68000", "to_id": "snes.cpu_spc700",
             "via_id": "board.bridge_m68k_to_spc700", "kind": "byte_lane_mailbox", "width_bits": 8, "wait_states": 4},
        ],
    }
    fixtures["genesis_snes_sound"] = gen_snes

    gen_snes_no_spc = json.loads(json.dumps(gen_snes))
    gen_snes_no_spc["board_id"] = "fixture-genesis-snes-no-spc-invalid"
    gen_snes_no_spc["exclude_instances"].append("snes.cpu_spc700")
    gen_snes_no_spc["address_maps"] = [m for m in gen_snes_no_spc["address_maps"]
                                       if m["master_id"] != "snes.cpu_spc700" and m["target_id"] != "snes.cpu_spc700"]
    gen_snes_no_spc["routes"] = []
    fixtures["genesis_snes_no_spc_invalid"] = gen_snes_no_spc

    # 6a/b. Jaguar + N64 graphics + Master System audio (RSP excluded fails ordinary RSP commands; direct_rdp succeeds!)
    jag_n64_no_rsp = {
        "schema_version": "boothush.selection.v1",
        "board_id": "fixture-jaguar-n64-sms-no-rsp-invalid",
        "description": "Jaguar processors + N64 RDP/VI + SMS audio with RSP excluded (fails ordinary RSP display list).",
        "catalog_path": "../catalog.json",
        "include_donors": ["jaguar", "n64", "sms", "genesis"],
        "exclude_instances": ["n64.cpu_vr4300", "n64.rsp", "n64.rsp_imem_4k", "n64.rsp_dmem_4k", "n64.ai",
                              "sms.cpu_z80a", "sms.ram_8k",
                              "genesis.cpu_m68000", "genesis.cpu_z80a", "genesis.vdp_315_5313",
                              "genesis.psg_sn76489", "genesis.fm_ym2612", "genesis.work_ram_64k",
                              "genesis.vram_64k", "genesis.cram_128b", "genesis.z80_sram_8k"],
        "boot_cpu": "jaguar.cpu_m68000",
        "address_maps": [
            {"master_id": "jaguar.cpu_m68000", "base": 0x000000, "size": 0x020000, "target_id": "genesis.boot_rom_128k",
             "read": True, "write": False, "exec": True, "allowed_widths": [1, 2, 4]},
            {"master_id": "jaguar.cpu_m68000", "base": 0x200000, "size": 0x200000, "target_id": "jaguar.dram_2m",
             "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4]},
        ],
        "routes": [
            {"route_id": "r.jag_to_rdp", "from_id": "jaguar.tom_gpu", "to_id": "n64.rdp",
             "kind": "command_fifo", "protocol": "rsp_display_list"},
        ],
    }
    fixtures["jaguar_n64_sms_no_rsp_invalid"] = jag_n64_no_rsp

    jag_n64_direct = json.loads(json.dumps(jag_n64_no_rsp))
    jag_n64_direct["board_id"] = "fixture-jaguar-n64-sms-direct-rdp-valid"
    jag_n64_direct["description"] = "Jaguar processors + N64 RDP/VI + SMS audio using explicit direct_rdp low-level alternate interface."
    jag_n64_direct["routes"] = [
        {"route_id": "r.jag_to_rdp_direct", "from_id": "jaguar.tom_gpu", "to_id": "n64.rdp",
         "kind": "command_fifo", "protocol": "low_level_rdp", "alternate_interface": "direct_rdp"},
    ]
    fixtures["jaguar_n64_sms_direct_rdp_valid"] = jag_n64_direct

    # 7a/b. Saturn driving 2600-style TIA output (real timed writes vs cosmetic filter rejected!)
    sat_tia = {
        "schema_version": "boothush.selection.v1",
        "board_id": "fixture-saturn-tia-timed-valid",
        "description": "Saturn + real timed Atari 2600 TIA writes with guest-controlled scanline sync.",
        "catalog_path": "../catalog.json",
        "include_donors": ["saturn", "atari2600", "genesis"],
        "exclude_instances": ["atari2600.cpu_6507", "atari2600.riot_6532", "atari2600.riot_ram_128b", "atari2600.boot_rom_4k",
                              "genesis.cpu_z80a", "genesis.vdp_315_5313", "genesis.psg_sn76489", "genesis.fm_ym2612",
                              "genesis.vram_64k", "genesis.cram_128b", "genesis.z80_sram_8k"],
        "boot_cpu": "genesis.cpu_m68000",
        "address_maps": [
            {"master_id": "genesis.cpu_m68000", "base": 0x000000, "size": 0x020000, "target_id": "genesis.boot_rom_128k",
             "read": True, "write": False, "exec": True, "allowed_widths": [1, 2, 4]},
            {"master_id": "genesis.cpu_m68000", "base": 0x100000, "size": 0x010000, "target_id": "genesis.work_ram_64k",
             "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4]},
        ],
        "display_modes": [
            {"device_id": "atari2600.tia_co10444", "memory_id": "", "mode_name": "saturn_timed_tia_scanlines",
             "tia_mode": "timed_tia_writes", "width": 160, "height": 192, "bpp": 8, "overhead_bytes": 0},
        ],
        "routes": [],
    }
    fixtures["saturn_tia_timed_valid"] = sat_tia

    sat_cosmetic = json.loads(json.dumps(sat_tia))
    sat_cosmetic["board_id"] = "fixture-saturn-tia-cosmetic-invalid"
    sat_cosmetic["display_modes"][0]["tia_mode"] = "cosmetic_filter"
    fixtures["saturn_tia_cosmetic_invalid"] = sat_cosmetic

    # 8. Invalid boot CPU selection (no toolchain_contract)
    fixtures["invalid_boot_cpu_no_toolchain"] = {
        "schema_version": "boothush.selection.v1",
        "board_id": "fixture-invalid-boot-cpu",
        "description": "Invalid boot CPU selection with no verified reset toolchain contract.",
        "catalog_path": "../catalog.json",
        "include_donors": ["3do"],
        "exclude_instances": [],
        "boot_cpu": "3do.cpu_arm60",
        "address_maps": [],
        "routes": [],
    }

    # 9. Invalid wiring cycle + address overlap fixtures
    fixtures["invalid_wiring_cycle"] = {
        "schema_version": "boothush.selection.v1",
        "board_id": "fixture-invalid-wiring-cycle",
        "description": "Invalid board containing a combinational bridge wiring cycle.",
        "catalog_path": "../catalog.json",
        "include_donors": ["genesis"],
        "exclude_instances": ["genesis.cpu_z80a", "genesis.z80_sram_8k"],
        "boot_cpu": "genesis.cpu_m68000",
        "helpers": [
            inst("cyc.bridge_a", "board", "Bridge A", "v1", "bridge", backend_kind="helper_bridge"),
            inst("cyc.bridge_b", "board", "Bridge B", "v1", "bridge", backend_kind="helper_bridge"),
        ],
        "address_maps": [
            {"master_id": "genesis.cpu_m68000", "base": 0x000000, "size": 0x020000, "target_id": "genesis.boot_rom_128k",
             "read": True, "write": False, "exec": True, "allowed_widths": [1, 2, 4]},
            {"master_id": "genesis.cpu_m68000", "base": 0x100000, "size": 0x010000, "target_id": "genesis.work_ram_64k",
             "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4]},
        ],
        "routes": [
            {"route_id": "r.ab", "from_id": "cyc.bridge_a", "to_id": "cyc.bridge_b", "kind": "bridge"},
            {"route_id": "r.ba", "from_id": "cyc.bridge_b", "to_id": "cyc.bridge_a", "kind": "bridge"},
        ],
    }

    fixtures["invalid_address_overlap"] = {
        "schema_version": "boothush.selection.v1",
        "board_id": "fixture-invalid-address-overlap",
        "description": "Invalid board containing overlapping 68000 address windows.",
        "catalog_path": "../catalog.json",
        "include_donors": ["genesis"],
        "exclude_instances": ["genesis.cpu_z80a", "genesis.z80_sram_8k"],
        "boot_cpu": "genesis.cpu_m68000",
        "address_maps": [
            {"master_id": "genesis.cpu_m68000", "base": 0x000000, "size": 0x020000, "target_id": "genesis.boot_rom_128k",
             "read": True, "write": False, "exec": True, "allowed_widths": [1, 2, 4]},
            {"master_id": "genesis.cpu_m68000", "base": 0x010000, "size": 0x010000, "target_id": "genesis.work_ram_64k",
             "read": True, "write": True, "exec": True, "allowed_widths": [1, 2, 4]},
        ],
        "routes": [],
    }

    return fixtures


def main():
    BOARDS.mkdir(parents=True, exist_ok=True)
    FIXTURES.mkdir(parents=True, exist_ok=True)
    catalog = build_catalog()
    (BOARDS / "catalog.json").write_text(json.dumps(catalog, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    full = build_full_selection()
    (BOARDS / "idea0002-full-v1.selection.json").write_text(json.dumps(full, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    for name, doc in build_fixtures().items():
        (FIXTURES / f"{name}.selection.json").write_text(json.dumps(doc, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"Generated catalog ({len(catalog['donors'])} donors), full selection, and {len(build_fixtures())} fixtures.")


if __name__ == "__main__":
    main()
