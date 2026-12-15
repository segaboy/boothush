#!/usr/bin/env python3
"""Generate explicit successor board catalog-v4 and idea0002-full-v4 covering ALL 26 donor consoles (34/37 CPUs, 28/28 audio)."""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BOARDS = ROOT / "boards"


def build_v4():
    # 1. Derive boards/catalog-v4.json from catalog-v3.json
    cat = json.loads((BOARDS / "catalog-v3.json").read_text(encoding="utf-8"))
    cat["catalog_version"] = "4.0"

    upgrades = {
        "3do.cpu_arm60": ("cpu_arm32", "boothush-asmarm-v1", 0x00000000, "Standalone ARM32 core (3DO ARM60)."),
        "dreamcast.aica_arm7": ("cpu_arm32", "boothush-asmarm-v1", 0x00000000, "Standalone ARM32 core (Dreamcast AICA ARM7DI)."),
        "snes.cpu_5a22": ("cpu_6502", "boothush-asm6502-v1", 0x0200, "Ricoh 5A22 (65C816 in emulation mode with 65C02/65C816 extensions)."),
        "pce.cpu_huc6280": ("cpu_6502", "boothush-asm6502-v1", 0x0200, "Hudson HuC6280 (65SC02 superset)."),
        "lynx.mikey_cpu": ("cpu_6502", "boothush-asm6502-v1", 0x0200, "Atari Lynx Mikey 65SC02 CPU."),
        "wsc.cpu_v30mz": ("cpu_v30mz", "boothush-asmv30-v1", 0x0000, "Standalone NEC V30MZ 16-bit x86-186 core."),
        "odyssey2.cpu_8048": ("cpu_8048", "boothush-asm8048-v1", 0x0000, "Standalone Intel MCS-48 8048 MCU core."),
        "intellivision.cpu_cp1610": ("cpu_cp1610", "boothush-asmcp1610-v1", 0x0000, "Standalone GI CP1610 16-bit CPU core."),
        "ngpc.cpu_tlcs900h": ("cpu_tlcs900h", "boothush-asmtlcs-v1", 0x0000, "Standalone Toshiba TLCS-900/H 32-bit CISC core."),
        # All 12 remaining sound chips -> 28 / 28 (100%) audio blocks implemented!
        "intellivision.psg_8914": ("ay3_8914", None, None, "GI AY-3-8914 3-ch PSG (44.1 kHz stem)."),
        "pce.psg_huc6280": ("wavetable_psg", None, None, "HuC6280 6-ch Wavetable PSG (44.1 kHz stem)."),
        "wsc.sphinx_audio": ("wavetable_psg", None, None, "WonderSwan SPHINX 4-ch Wavetable audio (44.1 kHz stem)."),
        "lynx.mikey_audio": ("lynx_mikey_audio", None, None, "Atari Lynx Mikey 4-ch LFSR audio (44.1 kHz stem)."),
        "odyssey2.vdc_sound": ("odyssey2_audio", None, None, "Intel 8244 24-bit shift-register audio (44.1 kHz stem)."),
        "neogeo.fm_ym2610": ("console_dsp_audio", None, None, "Yamaha YM2610 OPNB FM/SSG/ADPCM synth (44.1 kHz stem)."),
        "segacd.pcm_rf5c164": ("console_dsp_audio", None, None, "Ricoh RF5C164 8-ch PCM synth (44.1 kHz stem)."),
        "saturn.scsp_fh1": ("console_dsp_audio", None, None, "Yamaha SCSP FH1 32-slot sound DSP (44.1 kHz stem)."),
        "dreamcast.aica_dsp": ("console_dsp_audio", None, None, "Yamaha AICA 64-ch sound DSP (44.1 kHz stem)."),
        "3do.clio_dspp": ("console_dsp_audio", None, None, "3DO CLIO / DSPP audio synthesizer (44.1 kHz stem)."),
        "jaguar.jerry_asic": ("console_dsp_audio", None, None, "Atari Jaguar Jerry DSP audio synthesizer (44.1 kHz stem)."),
        "n64.ai": ("console_dsp_audio", None, None, "Nintendo 64 RCP Audio Interface (44.1 kHz stem)."),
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

    (BOARDS / "catalog-v4.json").write_text(json.dumps(cat, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    # 2. Derive boards/idea0002-full-v4.selection.json from v3
    sel = json.loads((BOARDS / "idea0002-full-v3.selection.json").read_text(encoding="utf-8"))
    sel["board_id"] = "idea0002-full-v4"
    sel["catalog_path"] = "catalog-v4.json"
    sel["description"] = (
        "IDEA-0002 v4 all-26-console milestone board: 34/37 CPUs and 28/28 (100%) sound chips implemented; "
        "wires all 26 donor consoles and handhelds (30 active CPUs + 26 synchronized sound chips) into one locked motherboard."
    )

    # Wire N64 AI directly to existing n64.cpu_vr4300
    sel["address_maps"].append({
        "allowed_widths": [1, 2, 4],
        "base": 0x04500000,
        "exec": False,
        "master_id": "n64.cpu_vr4300",
        "notes": "N64 RCP Audio Interface (AI)",
        "read": True,
        "size": 64,
        "target_id": "n64.ai",
        "target_offset": 0,
        "wait_states": 0,
        "write": True,
    })
    sel["routes"].extend([
        {"from_id": "n64.cpu_vr4300", "kind": "register_bus", "protocol": "audio_mmio", "route_id": "route.n64_to_ai", "to_id": "n64.ai", "wait_states": 0, "width_bits": 32},
        {"from_id": "n64.ai", "kind": "audio_pcm", "protocol": "pcm_44k1", "route_id": "route.n64_ai_to_mixer", "to_id": "board.audio_mixer", "wait_states": 0, "width_bits": 16},
    ])

    # Wire the 17 additional CPUs across the remaining 14 donor consoles (+ SNES 5A22, Saturn 68EC000, Dreamcast AICA ARM7)!
    # Tuple: (bridge_id, m68k_base, cpu_id, ram_id, ram_base, ram_size, ram_widths, mbox_addr, mbox_widths, audio_id, audio_addr, audio_size, audio_widths)
    v4_workers = [
        ("board.bridge_m68k_to_7800", 0x400050, "atari7800.cpu_6502c", "atari7800.sram_4k", 0x0000, 4096, [1], 0xE900, [1], "atari7800.tia_audio", 0xE800, 64, [1]),
        ("board.bridge_m68k_to_jaguar", 0x400054, "jaguar.cpu_m68000", "jaguar.dram_2m", 0x000000, 2097152, [1, 2, 4], 0xF10000, [1, 2], "jaguar.jerry_asic", 0xF1A000, 64, [1, 2, 4]),
        ("board.bridge_m68k_to_o2", 0x400058, "odyssey2.cpu_8048", "odyssey2.ram_ext_128b", 0x0000, 128, [1], 0x0180, [1], "odyssey2.vdc_sound", 0x01A0, 16, [1]),
        ("board.bridge_m68k_to_intv", 0x40005C, "intellivision.cpu_cp1610", "intellivision.ram_scratch_240b", 0x0000, 240, [2], 0x0400, [2], "intellivision.psg_8914", 0x0300, 32, [2]),
        ("board.bridge_m68k_to_coleco", 0x400060, "colecovision.cpu_z80a", "colecovision.ram_1k", 0x0000, 1024, [1], 0x6000, [1], "colecovision.psg_sn76489", 0x7F11, 1, [1]),
        ("board.bridge_m68k_to_pce", 0x400064, "pce.cpu_huc6280", "pce.ram_8k", 0x0000, 8192, [1], 0xE900, [1], "pce.psg_huc6280", 0xE800, 16, [1]),
        ("board.bridge_m68k_to_snes5a22", 0x400068, "snes.cpu_5a22", "snes.wram_128k", 0x0000, 57344, [1], 0xE900, [1], None, 0, 0, []),
        ("board.bridge_m68k_to_segacd", 0x40006C, "segacd.cpu_m68000_sub", "segacd.prg_ram_512k", 0x000000, 524288, [1, 2, 4], 0xFF8000, [1, 2], "segacd.pcm_rf5c164", 0xFF0000, 64, [1, 2, 4]),
        ("board.bridge_m68k_to_neogeo", 0x400070, "neogeo.cpu_m68000", "neogeo.work_ram_64k", 0x000000, 65536, [1, 2, 4], 0x320000, [1, 2], "neogeo.fm_ym2610", 0x340000, 64, [1, 2, 4]),
        ("board.bridge_m68k_to_3do", 0x400074, "3do.cpu_arm60", "3do.dram_2m", 0x00000000, 2097152, [1, 2, 4], 0x03400000, [1, 4], "3do.clio_dspp", 0x03401000, 64, [1, 2, 4]),
        ("board.bridge_m68k_to_sat68k", 0x400078, "saturn.cpu_m68ec000", "saturn.sound_ram_512k", 0x000000, 524288, [1, 2, 4], 0x100800, [1, 2], "saturn.scsp_fh1", 0x100000, 64, [1, 2, 4]),
        ("board.bridge_m68k_to_aica", 0x40007C, "dreamcast.aica_arm7", "dreamcast.audio_ram_2m", 0x00000000, 2097152, [1, 2, 4], 0x00802000, [1, 4], "dreamcast.aica_dsp", 0x00801000, 64, [1, 2, 4]),
        ("board.bridge_m68k_to_gbc", 0x400080, "gbc.cpu_cgb", "gbc.wram_32k", 0xC000, 8192, [1], 0xFE00, [1], "gbc.apu_cgb", 0xFF10, 32, [1]),
        ("board.bridge_m68k_to_gg", 0x400084, "gamegear.cpu_z80a", "gamegear.ram_8k", 0x0000, 8192, [1], 0x6000, [1], "gamegear.psg_stereo", 0x7F11, 1, [1]),
        ("board.bridge_m68k_to_lynx", 0x400088, "lynx.mikey_cpu", "lynx.dram_64k", 0x0000, 57344, [1], 0xE900, [1], "lynx.mikey_audio", 0xFD20, 32, [1]),
        ("board.bridge_m68k_to_ngpc", 0x40008C, "ngpc.cpu_tlcs900h", "ngpc.ram_12k", 0x0000, 12288, [1], 0x6000, [1], "ngpc.t6w28_psg", 0x7F11, 1, [1]),
        ("board.bridge_m68k_to_wsc", 0x400090, "wsc.cpu_v30mz", "wsc.sram_64k", 0x0000, 57344, [1], 0xE900, [1], "wsc.sphinx_audio", 0xFF80, 16, [1]),
    ]

    v4_abi_mboxes = []
    for (bid, m68k_base, cpu_id, ram_id, ram_base, ram_size, ram_widths,
         mbox_addr, mbox_widths, audio_id, audio_addr, audio_size, audio_widths) in v4_workers:
        v4_abi_mboxes.append(m68k_base + 1)
        sel["helpers"].append({
            "backend_kind": "helper_mailbox",
            "bus_width_bits": 8,
            "clock_hz": 7670454,
            "endianness": "big",
            "fidelity_notes": f"Opposite-direction 1-byte mailbox between 68000 (0x{m68k_base+1:06X}) and {cpu_id}.",
            "hardware_reference": f"68000<->{cpu_id} mailbox",
            "instance_id": bid,
            "is_subfunction": False,
            "model": f"68000->{cpu_id} Mailbox",
            "parent_id": "board",
            "requires": [],
            "revision": "v4",
            "role": "bridge",
            "timing_model": "bus_clocked",
        })
        # 68000 odd-lane mailbox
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
        # Worker RAM
        sel["address_maps"].append({
            "allowed_widths": ram_widths,
            "base": ram_base,
            "exec": True,
            "master_id": cpu_id,
            "notes": f"Local RAM for {cpu_id}",
            "read": True,
            "size": ram_size,
            "target_id": ram_id,
            "target_offset": 0,
            "wait_states": 0,
            "write": True,
        })
        # Worker mailbox
        sel["address_maps"].append({
            "allowed_widths": mbox_widths,
            "base": mbox_addr,
            "exec": False,
            "master_id": cpu_id,
            "notes": f"Worker-side mailbox {bid}",
            "read": True,
            "size": 4 if 4 in mbox_widths else 2,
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
            "to_id": cpu_id,
            "via_id": bid,
            "wait_states": 2,
            "width_bits": 8,
        })
        if audio_id:
            sel["address_maps"].append({
                "allowed_widths": audio_widths,
                "base": audio_addr,
                "exec": False,
                "master_id": cpu_id,
                "notes": f"Audio MMIO for {audio_id}",
                "read": True,
                "size": audio_size,
                "target_id": audio_id,
                "target_offset": 0,
                "wait_states": 0,
                "write": True,
            })
            sel["routes"].extend([
                {"from_id": cpu_id, "kind": "register_bus", "protocol": "audio_mmio", "route_id": f"route.{cpu_id.replace('.', '_')}_to_audio", "to_id": audio_id, "wait_states": 0, "width_bits": max(audio_widths) * 8},
                {"from_id": audio_id, "kind": "audio_pcm", "protocol": "pcm_44k1", "route_id": f"route.{audio_id.replace('.', '_')}_to_mixer", "to_id": "board.audio_mixer", "wait_states": 0, "width_bits": 16},
            ])

    sel["guest_abi"]["version"] = 4
    sel["guest_abi"]["m68k_v4_mbox_addrs"] = v4_abi_mboxes

    sel_path = BOARDS / "idea0002-full-v4.selection.json"
    sel_path.write_text(json.dumps(sel, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"Wrote {BOARDS / 'catalog-v4.json'} and {sel_path}")


if __name__ == "__main__":
    build_v4()
