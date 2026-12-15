#!/usr/bin/env python3
"""Generate explicit successor board catalog-v3 and idea0002-full-v3 (preserving v1 and v2 untouched)."""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BOARDS = ROOT / "boards"


def build_v3():
    # 1. Derive boards/catalog-v3.json from catalog-v2.json
    cat = json.loads((BOARDS / "catalog-v2.json").read_text(encoding="utf-8"))
    cat["catalog_version"] = "3.0"

    upgrades = {
        "ps1.cpu_r3000a": ("mips_r3000a", "boothush-asmmips-v1", 0x00000000, "Standalone MIPS R3000A 32-bit LE RISC core with branch delay slots."),
        "ps1.spu": ("ps1_spu", None, None, "24-voice PlayStation SPU synthesizer with reverb feedback ring (44.1 kHz stem)."),
        "n64.cpu_vr4300": ("mips_vr4300", "boothush-asmmips-v1", 0x00000000, "Standalone MIPS VR4300 32-bit BE RISC core with branch delay slots."),
        "sega32x.cpu_sh2_master": ("sh2_core", "boothush-asmsh4-v1", 0x06000000, "Hitachi SH-2 32-bit BE RISC core (Master 32X CPU)."),
        "sega32x.cpu_sh2_slave": ("sh2_core", "boothush-asmsh4-v1", 0x06000000, "Hitachi SH-2 32-bit BE RISC core (Slave 32X CPU)."),
        "sega32x.pwm_audio": ("sega32x_pwm", None, None, "Sega 32X dual-channel PWM DAC generator (44.1 kHz stem)."),
        "saturn.cpu_sh2_master": ("sh2_core", "boothush-asmsh4-v1", 0x06000000, "Hitachi SH-2 32-bit BE RISC core (Master Saturn CPU)."),
        "saturn.cpu_sh2_slave": ("sh2_core", "boothush-asmsh4-v1", 0x06000000, "Hitachi SH-2 32-bit BE RISC core (Slave Saturn CPU)."),
        "saturn.cpu_m68ec000": ("m68000_moira", "boothush-asm68k-v1", 0x000000, "Motorola 68EC000 sound CPU via Moira."),
        "segacd.cpu_m68000_sub": ("m68000_moira", "boothush-asm68k-v1", 0x000000, "Motorola 68000 Sub-CPU via Moira."),
        "neogeo.cpu_m68000": ("m68000_moira", "boothush-asm68k-v1", 0x000000, "Motorola 68000 main CPU via Moira."),
        "gameboy.cpu_lr35902": ("cpu_lr35902", "boothush-asmgb-v1", 0xC000, "Standalone Sharp LR35902 Game Boy CPU core."),
        "gameboy.apu_dmg": ("gb_apu", None, None, "Game Boy DMG 4-channel APU (Pulse1, Pulse2, Wave, Noise) at 44.1 kHz."),
        "gbc.cpu_cgb": ("cpu_lr35902", "boothush-asmgb-v1", 0xC000, "Standalone Sharp LR35902 Game Boy Color CPU core."),
        "gbc.apu_cgb": ("gb_apu", None, None, "Game Boy Color 4-channel APU at 44.1 kHz."),
        "atari5200.cpu_6502c": ("cpu_6502", "boothush-asm6502-v1", 0x0200, "MOS 6502C SALLY CPU core."),
        "atari5200.pokey": ("atari_pokey", None, None, "Atari POKEY C012294 4-channel poly-counter sound generator (44.1 kHz stem)."),
        "atari7800.cpu_6502c": ("cpu_6502", "boothush-asm6502-v1", 0x0200, "MOS 6502C SALLY CPU core."),
        "atari7800.tia_audio": ("atari2600_tia_audio", None, None, "Atari 7800 TIA audio synthesizer."),
        "sms.cpu_z80a": ("cpu_z80", "boothush-asmz80-v1", 0x0000, "Standalone Zilog Z80A CPU core (Master System)."),
        "sms.psg_sn76489": ("genesis_psg_sn76489", None, None, "Master System TI SN76489 PSG (44.1 kHz stem)."),
        "colecovision.cpu_z80a": ("cpu_z80", "boothush-asmz80-v1", 0x0000, "Standalone Zilog Z80A CPU core (ColecoVision)."),
        "colecovision.psg_sn76489": ("genesis_psg_sn76489", None, None, "ColecoVision TI SN76489 PSG (44.1 kHz stem)."),
        "gamegear.cpu_z80a": ("cpu_z80", "boothush-asmz80-v1", 0x0000, "Standalone Zilog Z80A CPU core (Game Gear)."),
        "gamegear.psg_stereo": ("genesis_psg_sn76489", None, None, "Game Gear SN76489 stereo PSG (44.1 kHz stem)."),
        "neogeo.cpu_z80a": ("cpu_z80", "boothush-asmz80-v1", 0x0000, "Standalone Zilog Z80A sound CPU (Neo Geo)."),
        "ngpc.cpu_z80a": ("cpu_z80", "boothush-asmz80-v1", 0x0000, "Standalone Zilog Z80A sound CPU (NGPC)."),
        "ngpc.t6w28_psg": ("genesis_psg_sn76489", None, None, "NGPC T6W28 SN76489-compatible PSG (44.1 kHz stem)."),
    }

    for donor in cat["donors"]:
        for inst in donor["instances"]:
            iid = inst["instance_id"]
            if iid in upgrades:
                bk, tc, rv, notes = upgrades[iid]
                inst["backend_kind"] = bk
                if tc is not None:
                    inst["toolchain_contract"] = tc
                if rv is not None:
                    inst["reset_vector_address"] = rv
                inst["fidelity_notes"] = notes

    (BOARDS / "catalog-v3.json").write_text(json.dumps(cat, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    # 2. Derive boards/idea0002-full-v3.selection.json from v2
    sel = json.loads((BOARDS / "idea0002-full-v2.selection.json").read_text(encoding="utf-8"))
    sel["board_id"] = "idea0002-full-v3"
    sel["catalog_path"] = "catalog-v3.json"
    sel["description"] = (
        "IDEA-0002 v3 successor board expanding live executable hardware to 13 cooperating CPUs "
        "(68000, Dreamcast SH-4, Atari 2600 6507, SNES SPC700, Genesis Z80A, NES 2A03, PS1 R3000A, "
        "N64 VR4300, Sega 32X SH-2, Saturn SH-2, Game Boy LR35902, Atari 5200 6502C, Master System Z80A) "
        "and 10 synchronized sound chips (TIA, S-DSP, YM2612, Genesis PSG, NES APU, PS1 SPU, "
        "32X PWM, Game Boy DMG APU, Atari POKEY, Master System PSG)."
    )

    # New mailbox helpers for the 7 newly wired consoles
    bridges = [
        ("board.bridge_m68k_to_ps1", "68000->PS1 R3000A Mailbox", 0x400030, "ps1.cpu_r3000a", 0x1F802000, [1, 4]),
        ("board.bridge_m68k_to_n64", "68000->N64 VR4300 Mailbox", 0x400034, "n64.cpu_vr4300", 0x1F802000, [1, 4]),
        ("board.bridge_m68k_to_32x", "68000->Sega 32X SH-2 Mailbox", 0x400038, "sega32x.cpu_sh2_master", 0x20004050, [1, 2, 4]),
        ("board.bridge_m68k_to_saturn", "68000->Saturn SH-2 Mailbox", 0x40003C, "saturn.cpu_sh2_master", 0x25000000, [1, 2, 4]),
        ("board.bridge_m68k_to_gb", "68000->Game Boy LR35902 Mailbox", 0x400040, "gameboy.cpu_lr35902", 0xFE00, [1]),
        ("board.bridge_m68k_to_5200", "68000->Atari 5200 6502C Mailbox", 0x400044, "atari5200.cpu_6502c", 0xE900, [1]),
        ("board.bridge_m68k_to_sms", "68000->Master System Z80A Mailbox", 0x400048, "sms.cpu_z80a", 0x6000, [1]),
    ]

    for bid, model, m68k_base, dev_cpu, dev_addr, dev_widths in bridges:
        sel["helpers"].append({
            "backend_kind": "helper_mailbox",
            "bus_width_bits": 8,
            "clock_hz": 7670454,
            "endianness": "big",
            "fidelity_notes": f"Opposite-direction 1-byte command/ack mailbox between 68000 (0x{m68k_base+1:06X}) and {dev_cpu} (0x{dev_addr:X}).",
            "hardware_reference": f"68000<->{dev_cpu} mailbox",
            "instance_id": bid,
            "is_subfunction": False,
            "model": model,
            "parent_id": "board",
            "requires": [],
            "revision": "v3",
            "role": "bridge",
            "timing_model": "bus_clocked",
        })
        sel["address_maps"].append({
            "allowed_widths": [1],
            "base": m68k_base,
            "byte_lane": "odd",
            "exec": False,
            "master_id": "genesis.cpu_m68000",
            "notes": f"Odd byte lane 0x{m68k_base+1:06X} -> {bid}",
            "read": True,
            "size": 2,
            "target_id": bid,
            "target_offset": 0,
            "via_id": "board.addr_decoder_m68k",
            "wait_states": 2,
            "write": True,
        })
        sel["address_maps"].append({
            "allowed_widths": dev_widths,
            "base": dev_addr,
            "exec": False,
            "master_id": dev_cpu,
            "notes": f"Worker-side mailbox {bid}",
            "read": True,
            "size": 4 if 4 in dev_widths else 2,
            "target_id": bid,
            "target_offset": 0,
            "wait_states": 1,
            "write": True,
        })
        sel["routes"].append({
            "from_id": "genesis.cpu_m68000",
            "kind": "byte_lane_mailbox",
            "protocol": "cmd_ack_1byte",
            "route_id": f"route.{bid.replace('board.', '')}",
            "to_id": dev_cpu,
            "via_id": bid,
            "wait_states": 2,
            "width_bits": 8,
        })

    # Worker local memory & audio device windows (note ps1.main_ram_2m is already mapped in v1/v2!)
    sel["address_maps"].extend([
        # PS1 SPU
        {
            "allowed_widths": [2, 4],
            "base": 0x1F801C00,
            "exec": False,
            "master_id": "ps1.cpu_r3000a",
            "notes": "PlayStation 1 SPU voice & control registers",
            "read": True,
            "size": 512,
            "target_id": "ps1.spu",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        # N64 4 MiB RDRAM
        {
            "allowed_widths": [1, 2, 4],
            "base": 0x00000000,
            "exec": True,
            "master_id": "n64.cpu_vr4300",
            "notes": "4 MiB N64 RDRAM",
            "read": True,
            "size": 4 * 1024 * 1024,
            "target_id": "n64.rdram_4m",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        # Sega 32X SH-2 Master SDRAM + PWM audio
        {
            "allowed_widths": [1, 2, 4],
            "base": 0x06000000,
            "exec": True,
            "master_id": "sega32x.cpu_sh2_master",
            "notes": "256 KiB Sega 32X SDRAM",
            "read": True,
            "size": 256 * 1024,
            "target_id": "sega32x.sdram_256k",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        {
            "allowed_widths": [2],
            "base": 0x20004030,
            "exec": False,
            "master_id": "sega32x.cpu_sh2_master",
            "notes": "Sega 32X PWM dual-channel audio registers",
            "read": True,
            "size": 16,
            "target_id": "sega32x.pwm_audio",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        # Sega Saturn SH-2 Master High Work RAM 1 MiB
        {
            "allowed_widths": [1, 2, 4],
            "base": 0x06000000,
            "exec": True,
            "master_id": "saturn.cpu_sh2_master",
            "notes": "1 MiB Sega Saturn High Work RAM",
            "read": True,
            "size": 1024 * 1024,
            "target_id": "saturn.work_ram_high_1m",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        # Game Boy LR35902 WRAM 8K + DMG APU
        {
            "allowed_widths": [1],
            "base": 0xC000,
            "exec": True,
            "master_id": "gameboy.cpu_lr35902",
            "notes": "8 KiB Game Boy Work RAM",
            "read": True,
            "size": 8192,
            "target_id": "gameboy.wram_8k",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        {
            "allowed_widths": [1],
            "base": 0xFF10,
            "exec": False,
            "master_id": "gameboy.cpu_lr35902",
            "notes": "Game Boy DMG APU registers ($FF10-$FF2F)",
            "read": True,
            "size": 32,
            "target_id": "gameboy.apu_dmg",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        # Atari 5200 6502C DRAM 16K + POKEY
        {
            "allowed_widths": [1],
            "base": 0x0000,
            "exec": True,
            "master_id": "atari5200.cpu_6502c",
            "notes": "16 KiB Atari 5200 DRAM",
            "read": True,
            "size": 16384,
            "target_id": "atari5200.ram_16k",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        {
            "allowed_widths": [1],
            "base": 0xE800,
            "exec": False,
            "master_id": "atari5200.cpu_6502c",
            "notes": "Atari POKEY C012294 sound registers",
            "read": True,
            "size": 16,
            "target_id": "atari5200.pokey",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        # Master System Z80A RAM 8K + SN76489 PSG
        {
            "allowed_widths": [1],
            "base": 0x0000,
            "exec": True,
            "master_id": "sms.cpu_z80a",
            "notes": "8 KiB Master System Work RAM",
            "read": True,
            "size": 8192,
            "target_id": "sms.ram_8k",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        {
            "allowed_widths": [1],
            "base": 0x7F11,
            "exec": False,
            "master_id": "sms.cpu_z80a",
            "notes": "Master System TI SN76489 PSG register",
            "read": True,
            "size": 1,
            "target_id": "sms.psg_sn76489",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
    ])

    # Audio mixer routes for the 5 new sound chips
    for audio_id, cpu_id in [
        ("ps1.spu", "ps1.cpu_r3000a"),
        ("sega32x.pwm_audio", "sega32x.cpu_sh2_master"),
        ("gameboy.apu_dmg", "gameboy.cpu_lr35902"),
        ("atari5200.pokey", "atari5200.cpu_6502c"),
        ("sms.psg_sn76489", "sms.cpu_z80a"),
    ]:
        sel["routes"].append({
            "from_id": cpu_id,
            "kind": "register_bus",
            "protocol": "audio_mmio",
            "route_id": f"route.{cpu_id.split('.')[0]}_to_audio",
            "to_id": audio_id,
            "wait_states": 0,
            "width_bits": 16 if audio_id in ("ps1.spu", "sega32x.pwm_audio") else 8,
        })
        sel["routes"].append({
            "from_id": audio_id,
            "kind": "audio_pcm",
            "protocol": "pcm_44k1",
            "route_id": f"route.{audio_id.replace('.', '_')}_to_mixer",
            "to_id": "board.audio_mixer",
            "wait_states": 0,
            "width_bits": 16,
        })

    sel["guest_abi"].update({
        "version": 3,
        "m68k_ps1_mbox_addr": 0x400031,
        "m68k_n64_mbox_addr": 0x400035,
        "m68k_32x_mbox_addr": 0x400039,
        "m68k_saturn_mbox_addr": 0x40003D,
        "m68k_gb_mbox_addr": 0x400041,
        "m68k_5200_mbox_addr": 0x400045,
        "m68k_sms_mbox_addr": 0x400049,
    })

    sel_path = BOARDS / "idea0002-full-v3.selection.json"
    sel_path.write_text(json.dumps(sel, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"Wrote {BOARDS / 'catalog-v3.json'} and {sel_path}")


if __name__ == "__main__":
    build_v3()
