#!/usr/bin/env python3
"""Generate explicit successor board catalog-v2 and idea0002-full-v2 (preserving v1 untouched per DEC-0002)."""
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BOARDS = ROOT / "boards"


def build_v2():
    # 1. Derive boards/catalog-v2.json from catalog.json without mutating catalog.json
    cat = json.loads((BOARDS / "catalog.json").read_text(encoding="utf-8"))
    cat["catalog_version"] = "2.0"

    for donor in cat["donors"]:
        did = donor["donor_id"]
        if did == "dreamcast":
            for inst in donor["instances"]:
                if inst["instance_id"] == "dreamcast.cpu_sh4":
                    inst["backend_kind"] = "sh4_core"
                    inst["toolchain_contract"] = "boothush-asmsh4-v1"
                    inst["reset_vector_address"] = 0x0C000000
                    inst["fidelity_notes"] = (
                        "Standalone Hitachi SH-4 32-bit RISC integer core with branch delay slots, "
                        "hardware reset hold/release by 68000 coordinator, and TMU0 microsecond timer."
                    )
            if not any(i["instance_id"] == "dreamcast.tmu0" for i in donor["instances"]):
                donor["instances"].append({
                    "instance_id": "dreamcast.tmu0",
                    "parent_id": "dreamcast.cpu_sh4",
                    "model": "SH-4 On-Chip TMU Channel 0",
                    "revision": "HD6417750",
                    "role": "io",
                    "clock_hz": 50000000,
                    "bus_width_bits": 32,
                    "endianness": "little",
                    "backend_kind": "helper_mailbox",
                    "hardware_reference": "SH-4 Timer Unit channel 0 exposed as microsecond counter at 0xFFD80000 for Sys_FloatTime",
                    "requires": ["dreamcast.cpu_sh4"],
                    "is_subfunction": True,
                    "timing_model": "bus_clocked",
                    "fidelity_notes": "Derived directly from SH-4 rational clock (ns / 1000).",
                })
        elif did == "genesis":
            for inst in donor["instances"]:
                iid = inst["instance_id"]
                if iid == "genesis.cpu_z80a":
                    inst["backend_kind"] = "cpu_z80"
                    inst["toolchain_contract"] = "boothush-asmz80-v1"
                    inst["reset_vector_address"] = 0x0000
                    inst["fidelity_notes"] = "Standalone Zilog Z80A sound CPU driving YM2612 FM and SN76489 PSG."
                elif iid == "genesis.fm_ym2612":
                    inst["backend_kind"] = "genesis_fm_ym2612"
                    inst["fidelity_notes"] = "6-channel FM synthesizer + Ch6 DAC rendering 44.1 kHz stem."
                elif iid == "genesis.psg_sn76489":
                    inst["backend_kind"] = "genesis_psg_sn76489"
                    inst["fidelity_notes"] = "TI SN76489 3-channel square + 15-bit LFSR noise rendering 44.1 kHz stem."
        elif did == "nes":
            for inst in donor["instances"]:
                if inst["instance_id"] == "nes.apu_2a03":
                    inst["backend_kind"] = "nes_apu"
                    inst["fidelity_notes"] = "BootHush NES 2A03 APU (2 pulse, triangle, noise, DMC) rendering 44.1 kHz stem."

    (BOARDS / "catalog-v2.json").write_text(json.dumps(cat, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    # 2. Derive boards/idea0002-full-v2.selection.json from v1 without mutating v1
    sel = json.loads((BOARDS / "idea0002-full-v1.selection.json").read_text(encoding="utf-8"))
    sel["board_id"] = "idea0002-full-v2"
    sel["catalog_path"] = "catalog-v2.json"
    sel["description"] = (
        "IDEA-0002 v2 successor board expanding live executable hardware to 6 cooperating CPUs "
        "(Genesis 68000, Dreamcast SH-4, Atari 2600 6507, SNES SPC700, Genesis Z80A, NES 2A03) "
        "and 5 synchronized sound chips (TIA, S-DSP, YM2612, SN76489, NES 2A03 APU)."
    )

    # New board helpers
    sel["helpers"].extend([
        {
            "backend_kind": "helper_reset_ctrl",
            "bus_width_bits": 16,
            "clock_hz": 7670454,
            "endianness": "big",
            "fidelity_notes": "Holds dreamcast.cpu_sh4 in hardware reset until 68000 writes bit0=1 to 0x400020.",
            "hardware_reference": "68000->SH-4 hardware reset release controller (0x400020)",
            "instance_id": "board.sh4_reset_ctrl",
            "is_subfunction": False,
            "model": "SH-4 Reset Release Controller",
            "parent_id": "board",
            "requires": [],
            "revision": "v2",
            "role": "helper",
            "timing_model": "bus_clocked",
        },
        {
            "backend_kind": "helper_mailbox",
            "bus_width_bits": 8,
            "clock_hz": 7670454,
            "endianness": "big",
            "fidelity_notes": "Opposite-direction 1-byte mailbox between 68000 (0x400025) and Genesis Z80A (0x6000).",
            "hardware_reference": "68000<->Z80A audio command/ack mailbox",
            "instance_id": "board.bridge_m68k_to_z80",
            "is_subfunction": False,
            "model": "68000->Z80A Audio Mailbox",
            "parent_id": "board",
            "requires": [],
            "revision": "v2",
            "role": "bridge",
            "timing_model": "bus_clocked",
        },
        {
            "backend_kind": "helper_mailbox",
            "bus_width_bits": 8,
            "clock_hz": 7670454,
            "endianness": "big",
            "fidelity_notes": "Opposite-direction 1-byte mailbox between 68000 (0x400029) and NES 2A03 (0x5000).",
            "hardware_reference": "68000<->NES 2A03 audio command/ack mailbox",
            "instance_id": "board.bridge_m68k_to_nes",
            "is_subfunction": False,
            "model": "68000->NES 2A03 Audio Mailbox",
            "parent_id": "board",
            "requires": [],
            "revision": "v2",
            "role": "bridge",
            "timing_model": "bus_clocked",
        },
    ])

    # New address maps for 68000, SH-4, Z80A, and NES 2A03
    sel["address_maps"].extend([
        # 68000 -> SH-4 reset controller & audio mailboxes
        {
            "allowed_widths": [1, 2],
            "base": 0x400020,
            "exec": False,
            "master_id": "genesis.cpu_m68000",
            "notes": "SH-4 hardware reset control (write bit0=1 to release SH-4)",
            "read": True,
            "size": 2,
            "target_id": "board.sh4_reset_ctrl",
            "target_offset": 0,
            "via_id": "board.addr_decoder_m68k",
            "wait_states": 1,
            "write": True,
        },
        {
            "allowed_widths": [1],
            "base": 0x400024,
            "byte_lane": "odd",
            "exec": False,
            "master_id": "genesis.cpu_m68000",
            "notes": "Odd byte lane 0x400025 -> Z80A audio mailbox",
            "read": True,
            "size": 2,
            "target_id": "board.bridge_m68k_to_z80",
            "target_offset": 0,
            "via_id": "board.addr_decoder_m68k",
            "wait_states": 2,
            "write": True,
        },
        {
            "allowed_widths": [1],
            "base": 0x400028,
            "byte_lane": "odd",
            "exec": False,
            "master_id": "genesis.cpu_m68000",
            "notes": "Odd byte lane 0x400029 -> NES 2A03 audio mailbox",
            "read": True,
            "size": 2,
            "target_id": "board.bridge_m68k_to_nes",
            "target_offset": 0,
            "via_id": "board.addr_decoder_m68k",
            "wait_states": 2,
            "write": True,
        },
        # SH-4 -> Dreamcast 16 MiB SDRAM, 8 MiB VRAM, and TMU0
        {
            "allowed_widths": [1, 2, 4],
            "base": 0x0C000000,
            "exec": True,
            "master_id": "dreamcast.cpu_sh4",
            "notes": "Shared single physical 16 MiB Dreamcast SDRAM (shared with 68000 banked window)",
            "read": True,
            "size": 16 * 1024 * 1024,
            "target_id": "dreamcast.main_ram_16m",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        {
            "allowed_widths": [1, 2, 4],
            "base": 0x05000000,
            "exec": False,
            "master_id": "dreamcast.cpu_sh4",
            "notes": "8 MiB Dreamcast VRAM (320x176 RGB24 3D software-rendered view at offset 0)",
            "read": True,
            "size": 8 * 1024 * 1024,
            "target_id": "dreamcast.vram_8m",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        {
            "allowed_widths": [4],
            "base": 0xFFD80000,
            "exec": False,
            "master_id": "dreamcast.cpu_sh4",
            "notes": "SH-4 TMU0 free-running microsecond counter for Quake Sys_FloatTime",
            "read": True,
            "size": 16,
            "target_id": "dreamcast.tmu0",
            "target_offset": 0,
            "wait_states": 0,
            "write": False,
        },
        # Genesis Z80A -> 8 KiB SRAM, YM2612 FM, SN76489 PSG, 68000 mailbox
        {
            "allowed_widths": [1],
            "base": 0x0000,
            "exec": True,
            "master_id": "genesis.cpu_z80a",
            "notes": "8 KiB Genesis Z80 sound RAM",
            "read": True,
            "size": 8192,
            "target_id": "genesis.z80_sram_8k",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        {
            "allowed_widths": [1],
            "base": 0x4000,
            "exec": False,
            "master_id": "genesis.cpu_z80a",
            "notes": "Yamaha YM2612 OPN2 FM ports 0..3",
            "read": True,
            "size": 4,
            "target_id": "genesis.fm_ym2612",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        {
            "allowed_widths": [1],
            "base": 0x6000,
            "exec": False,
            "master_id": "genesis.cpu_z80a",
            "notes": "68000->Z80A audio mailbox (read cmd / write ack)",
            "read": True,
            "size": 2,
            "target_id": "board.bridge_m68k_to_z80",
            "target_offset": 0,
            "wait_states": 1,
            "write": True,
        },
        {
            "allowed_widths": [1],
            "base": 0x7F11,
            "exec": False,
            "master_id": "genesis.cpu_z80a",
            "notes": "TI SN76489 PSG register port",
            "read": True,
            "size": 1,
            "target_id": "genesis.psg_sn76489",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        # NES 2A03 -> APU ($4000-$4017) & 68000 mailbox ($5000)
        {
            "allowed_widths": [1],
            "base": 0x4000,
            "exec": False,
            "master_id": "nes.cpu_2a03",
            "notes": "NES 2A03 internal APU registers ($4000-$4017)",
            "read": True,
            "size": 24,
            "target_id": "nes.apu_2a03",
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        },
        {
            "allowed_widths": [1],
            "base": 0x5000,
            "exec": False,
            "master_id": "nes.cpu_2a03",
            "notes": "68000->NES 2A03 audio mailbox (read cmd / write ack)",
            "read": True,
            "size": 2,
            "target_id": "board.bridge_m68k_to_nes",
            "target_offset": 0,
            "wait_states": 1,
            "write": True,
        },
    ])

    # New routes
    sel["routes"].extend([
        {
            "from_id": "genesis.cpu_m68000",
            "kind": "reset_control",
            "protocol": "sh4_reset_release",
            "route_id": "route.m68k_to_sh4_reset",
            "to_id": "dreamcast.cpu_sh4",
            "via_id": "board.sh4_reset_ctrl",
            "wait_states": 1,
            "width_bits": 16,
        },
        {
            "from_id": "dreamcast.cpu_sh4",
            "kind": "video_scanout",
            "protocol": "rgb24_320x176_vram",
            "route_id": "route.sh4_vram_to_compositor",
            "to_id": "board.display_compositor",
            "wait_states": 0,
            "width_bits": 24,
        },
        {
            "from_id": "genesis.cpu_m68000",
            "kind": "byte_lane_mailbox",
            "protocol": "z80_cmd_ack_1byte",
            "route_id": "route.m68k_to_z80",
            "to_id": "genesis.cpu_z80a",
            "via_id": "board.bridge_m68k_to_z80",
            "wait_states": 2,
            "width_bits": 8,
        },
        {
            "from_id": "genesis.cpu_z80a",
            "kind": "register_bus",
            "protocol": "ym2612_4port",
            "route_id": "route.z80_to_ym2612",
            "to_id": "genesis.fm_ym2612",
            "wait_states": 0,
            "width_bits": 8,
        },
        {
            "from_id": "genesis.cpu_z80a",
            "kind": "register_bus",
            "protocol": "sn76489_1port",
            "route_id": "route.z80_to_psg",
            "to_id": "genesis.psg_sn76489",
            "wait_states": 0,
            "width_bits": 8,
        },
        {
            "from_id": "genesis.fm_ym2612",
            "kind": "audio_pcm",
            "protocol": "pcm_44k1",
            "route_id": "route.ym2612_to_mixer",
            "to_id": "board.audio_mixer",
            "wait_states": 0,
            "width_bits": 16,
        },
        {
            "from_id": "genesis.psg_sn76489",
            "kind": "audio_pcm",
            "protocol": "pcm_44k1",
            "route_id": "route.psg_to_mixer",
            "to_id": "board.audio_mixer",
            "wait_states": 0,
            "width_bits": 16,
        },
        {
            "from_id": "genesis.cpu_m68000",
            "kind": "byte_lane_mailbox",
            "protocol": "nes_cmd_ack_1byte",
            "route_id": "route.m68k_to_nes",
            "to_id": "nes.cpu_2a03",
            "via_id": "board.bridge_m68k_to_nes",
            "wait_states": 2,
            "width_bits": 8,
        },
        {
            "from_id": "nes.cpu_2a03",
            "kind": "register_bus",
            "protocol": "nes_apu_4000_4017",
            "route_id": "route.nes_to_apu",
            "to_id": "nes.apu_2a03",
            "wait_states": 0,
            "width_bits": 8,
        },
        {
            "from_id": "nes.apu_2a03",
            "kind": "audio_pcm",
            "protocol": "pcm_44k1",
            "route_id": "route.nes_apu_to_mixer",
            "to_id": "board.audio_mixer",
            "wait_states": 0,
            "width_bits": 16,
        },
    ])

    # Extended guest ABI
    sel["guest_abi"].update({
        "version": 2,
        "m68k_sh4_reset_ctrl_addr": 0x400020,
        "m68k_z80_mbox_addr": 0x400025,
        "m68k_nes_mbox_addr": 0x400029,
        "sh4_sdram_base": 0x0C000000,
        "sh4_sdram_size": 16 * 1024 * 1024,
        "sh4_vram_base": 0x05000000,
        "sh4_vram_size": 8 * 1024 * 1024,
        "sh4_tmu0_addr": 0xFFD80000,
        "z80_sram_base": 0x0000,
        "z80_ym2612_base": 0x4000,
        "z80_mbox_addr": 0x6000,
        "z80_psg_addr": 0x7F11,
        "nes_apu_base": 0x4000,
        "nes_mbox_addr": 0x5000,
    })

    sel["output_contracts"]["compositor"] = {
        "format": "PPM_P6_RGB24",
        "width": 320,
        "height": 240,
        "sh4_3d_rows": [0, 176],
        "vdp_hud_rows": [176, 224],
        "tia_hud_rows": [224, 240],
    }

    sel_path = BOARDS / "idea0002-full-v2.selection.json"
    sel_path.write_text(json.dumps(sel, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"Wrote {BOARDS / 'catalog-v2.json'} and {sel_path}")


if __name__ == "__main__":
    build_v2()
