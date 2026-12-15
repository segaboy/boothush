#!/usr/bin/env python3
"""Generate explicit successor board catalog-v5 and idea0002-full-v5 adding legendary cartridge add-on & expansion chips!

Adds 24 authentic cartridge enhancement chips & expansion memory cartridges:
  - Genesis: Sega Virtua Processor (SVP SSP1601) + 128 KiB SVP DRAM
  - SNES: Super FX GSU-2 + 64 KiB RAM, NEC DSP-1, Capcom Cx4, Nintendo SA-1 + 2 KiB I-RAM,
          S-DD1 decompressor, SETA ST018 ARMv3 + 16 KiB RAM, Sharp SPC7110
  - NES: Konami VRC6, Konami VRC7 (OPLL FM), Sunsoft 5B, Namco 163, Nintendo MMC5 + 1 KiB ExRAM
  - Atari 2600: Pitfall II DPC 3-ch audio, Atari SuperChip SARA 128 B RAM
  - Master System: Yamaha YM2413 FM Sound Unit
  - Expansion RAM Cartridges: N64 4 MiB Expansion Pak, Saturn 4 MiB RAM Cart, PC Engine 2 MiB Arcade Card Pro
"""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BOARDS = ROOT / "boards"


def make_inst(iid, parent, model, rev, role, clk, bits, endian, bk, ref, cap=None, tc=None, rv=None, notes=""):
    d = {
        "instance_id": iid,
        "parent_id": parent,
        "model": model,
        "revision": rev,
        "role": role,
        "clock_hz": clk,
        "bus_width_bits": bits,
        "endianness": endian,
        "backend_kind": bk,
        "hardware_reference": ref,
        "requires": [],
        "is_subfunction": False,
        "timing_model": "instruction_boundary" if role in ("cpu", "sub_cpu", "audio_cpu") else "bus_clocked",
        "fidelity_notes": notes,
    }
    if cap is not None:
        d["capacity_bytes"] = cap
        d["usable_bytes"] = cap
        d["physical_layout_resolved"] = True
        d["physical_chip_count"] = 1
    if tc is not None:
        d["toolchain_contract"] = tc
    if rv is not None:
        d["reset_vector_address"] = rv
    return d


def build_v5():
    # 1. Derive boards/catalog-v5.json from catalog-v4.json
    cat = json.loads((BOARDS / "catalog-v4.json").read_text(encoding="utf-8"))
    cat["catalog_version"] = "5.0"

    addons_by_donor = {
        "genesis": [
            make_inst("genesis.addon_svp", "genesis", "Sega Virtua Processor (SSP1601)", "315-5750", "helper",
                      23011361, 16, "big", "addon_svp", "Cartridge 3D polygon transform DSP (Virtua Racing)",
                      notes="Hardware 16-bit fixed-point 3D rotation & projection DSP."),
            make_inst("genesis.svp_dram_128k", "genesis.addon_svp", "SVP Cartridge DRAM", "128 KiB DRAM", "memory",
                      23011361, 16, "big", "memory_bank", "128 KiB SVP polygon buffer DRAM", cap=131072),
        ],
        "snes": [
            make_inst("snes.addon_superfx", "snes", "Super FX GSU-2 (MARIO RISC)", "MARIO CHIP 2", "sub_cpu",
                      21477272, 16, "little", "cpu_superfx", "Argonaut/Nintendo 16-bit 3D RISC (Star Fox, Doom, Yoshi's Island)",
                      tc="boothush-asmgsu-v1", rv=0x0000, notes="Authentic GSU-2 ISA with hardware multiply, LOOP, and PLOT."),
            make_inst("snes.superfx_ram_64k", "snes.addon_superfx", "Super FX Game Pak RAM", "64 KiB SRAM", "memory",
                      21477272, 8, "little", "memory_bank", "64 KiB Super FX pixel/geometry SRAM", cap=65536),
            make_inst("snes.addon_dsp1", "snes", "NEC uPD77C25 DSP-1", "DSP-1B", "helper",
                      8000000, 16, "little", "addon_dsp1", "Mode-7 3D matrix & trigonometry DSP (Super Mario Kart, Pilotwings)"),
            make_inst("snes.addon_cx4", "snes", "Capcom Hitachi HG51B169 Cx4", "Cx4", "helper",
                      20000000, 24, "little", "addon_cx4", "24-bit 3D wireframe & vector math DSP (Mega Man X2/X3)"),
            make_inst("snes.addon_sa1", "snes", "Nintendo SA-1 (65C816)", "SA-1", "sub_cpu",
                      10738635, 8, "little", "cpu_6502", "10.74 MHz 65C816 cartridge accelerator (Super Mario RPG, Kirby Super Star)",
                      tc="boothush-asm6502-v1", rv=0x0200),
            make_inst("snes.sa1_iram_2k", "snes.addon_sa1", "SA-1 Internal I-RAM", "2 KiB SRAM", "scratchpad",
                      10738635, 8, "little", "memory_bank", "2 KiB fast SA-1 internal RAM", cap=2048),
            make_inst("snes.addon_sdd1", "snes", "Nintendo S-DD1 Decompressor", "S-DD1", "helper",
                      21477272, 8, "little", "addon_sdd1", "Real-time hardware graphics decompression ASIC (Star Ocean, SFA2)"),
            make_inst("snes.addon_st018", "snes", "SETA ST018 (ARMv3)", "ST018", "sub_cpu",
                      21477272, 32, "little", "cpu_arm32", "21.48 MHz 32-bit ARMv3 cartridge AI coprocessor (Morita Shogi 2)",
                      tc="boothush-asmarm-v1", rv=0x0000),
            make_inst("snes.st018_ram_16k", "snes.addon_st018", "ST018 Local SRAM", "16 KiB SRAM", "scratchpad",
                      21477272, 32, "little", "memory_bank", "16 KiB ST018 working SRAM", cap=16384),
            make_inst("snes.addon_spc7110", "snes", "Sharp SPC7110", "SPC7110", "helper",
                      10738635, 16, "little", "addon_spc7110", "Hardware multiply/divide + decompression ASIC (Tengai Makyou Zero)"),
        ],
        "nes": [
            make_inst("nes.addon_vrc6", "nes", "Konami VRC6 Audio", "351951", "audio",
                      1789773, 8, "little", "addon_vrc6", "2 variable-duty pulse + 14-step sawtooth expansion audio (Castlevania III JP)"),
            make_inst("nes.addon_vrc7", "nes", "Konami VRC7 (YM2413 OPLL)", "053982", "audio",
                      3579545, 8, "little", "addon_ym2413", "6-channel Yamaha OPLL FM expansion synth (Lagrange Point)"),
            make_inst("nes.addon_sunsoft5b", "nes", "Sunsoft 5B (YM2149F)", "5B", "audio",
                      1789773, 8, "little", "ay3_8914", "3-channel AY/YM2149F PSG expansion audio (Gimmick!)"),
            make_inst("nes.addon_n163", "nes", "Namco 163 Wavetable", "N163", "audio",
                      1789773, 8, "little", "wavetable_psg", "8-channel wavetable expansion audio (Erika to Satoru)"),
            make_inst("nes.addon_mmc5", "nes", "Nintendo MMC5 Audio/Math", "MMC5A", "audio",
                      1789773, 8, "little", "console_dsp_audio", "2-channel expansion pulse audio + 8x8 hardware multiplier"),
            make_inst("nes.mmc5_exram_1k", "nes.addon_mmc5", "MMC5 ExRAM", "1 KiB SRAM", "memory",
                      1789773, 8, "little", "memory_bank", "1 KiB MMC5 extended attribute/work RAM", cap=1024),
        ],
        "atari2600": [
            make_inst("atari2600.addon_dpc", "atari2600", "Pitfall II DPC Audio/Fetcher", "10400", "audio",
                      1193182, 8, "little", "addon_dpc", "David Crane 3-channel square-wave cartridge music chip (Pitfall II)"),
            make_inst("atari2600.addon_sara_ram_128b", "atari2600", "Atari SuperChip SARA", "CO21503", "memory",
                      1193182, 8, "little", "memory_bank", "128 B SuperChip cartridge SRAM", cap=128),
        ],
        "sms": [
            make_inst("sms.addon_ym2413", "sms", "Master System FM Sound Unit (YM2413)", "YM2413", "audio",
                      3579545, 8, "little", "addon_ym2413", "9-channel Yamaha OPLL FM expansion unit"),
        ],
        "n64": [
            make_inst("n64.addon_expansion_rdram_4m", "n64", "N64 Expansion Pak (4 MiB RDRAM)", "NUS-007", "memory",
                      250000000, 32, "big", "memory_bank", "4 MiB Expansion Pak RDRAM upgrading N64 to 8 MiB total", cap=4194304),
        ],
        "saturn": [
            make_inst("saturn.addon_ram_cart_4m", "saturn", "Saturn 4 MiB Extended RAM Cart", "HSS-0167", "memory",
                      28636360, 16, "big", "memory_bank", "4 MiB cartridge port DRAM expansion (Capcom/SNK fighters)", cap=4194304),
        ],
        "pce": [
            make_inst("pce.addon_arcade_ram_2m", "pce", "PC Engine Arcade Card Pro (2 MiB)", "HE-SYSTEM", "memory",
                      7159090, 8, "little", "memory_bank", "2 MiB Arcade Card Pro DRAM expansion", cap=2097152),
        ],
    }

    for donor in cat["donors"]:
        did = donor["donor_id"]
        if did in addons_by_donor:
            existing = {i["instance_id"] for i in donor["instances"]}
            for ainst in addons_by_donor[did]:
                if ainst["instance_id"] not in existing:
                    donor["instances"].append(ainst)

    (BOARDS / "catalog-v5.json").write_text(json.dumps(cat, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    # 2. Derive boards/idea0002-full-v5.selection.json from v4
    sel = json.loads((BOARDS / "idea0002-full-v4.selection.json").read_text(encoding="utf-8"))
    sel["board_id"] = "idea0002-full-v5"
    sel["catalog_path"] = "catalog-v5.json"
    sel["description"] = (
        "IDEA-0002 v5 super-mainboard with full Cartridge Add-On & Expansion Bay: SVP, Super FX GSU-2, DSP-1, Cx4, SA-1, "
        "S-DD1, ST018 ARMv3, SPC7110, Konami VRC6, VRC7 OPLL, Sunsoft 5B, Namco 163, MMC5, Pitfall II DPC, SARA, "
        "Master System YM2413 FM Unit, N64 4 MiB Expansion Pak, Saturn 4 MiB RAM Cart, and PC Engine 2 MiB Arcade Card."
    )

    # Map math/geometry coprocessors directly onto 68000 bus (0x410000..0x4104FF) + SVP DRAM at 0x420000!
    coproc_maps = [
        ("genesis.addon_svp", 0x410000),
        ("snes.addon_dsp1", 0x410100),
        ("snes.addon_cx4", 0x410200),
        ("snes.addon_sdd1", 0x410300),
        ("snes.addon_spc7110", 0x410400),
    ]
    for cid, base in coproc_maps:
        sel["address_maps"].append({
            "allowed_widths": [1, 2, 4],
            "base": base,
            "exec": False,
            "master_id": "genesis.cpu_m68000",
            "notes": f"Cartridge enhancement coprocessor {cid} MMIO",
            "read": True,
            "size": 64,
            "target_id": cid,
            "target_offset": 0,
            "via_id": "board.addr_decoder_m68k",
            "wait_states": 1,
            "write": True,
        })
        sel["routes"].append({
            "from_id": "genesis.cpu_m68000",
            "kind": "register_bus",
            "protocol": "addon_coproc_mmio",
            "route_id": f"route.m68k_to_{cid.replace('.', '_')}",
            "to_id": cid,
            "wait_states": 1,
            "width_bits": 32,
        })

    # Map SVP 128 KiB DRAM onto 68000 at 0x420000..0x43FFFF
    sel["address_maps"].append({
        "allowed_widths": [1, 2, 4],
        "base": 0x420000,
        "exec": False,
        "master_id": "genesis.cpu_m68000",
        "notes": "128 KiB SVP cartridge DRAM window",
        "read": True,
        "size": 131072,
        "target_id": "genesis.svp_dram_128k",
        "target_offset": 0,
        "via_id": "board.addr_decoder_m68k",
        "wait_states": 1,
        "write": True,
    })

    # Wire the 3 programmable cartridge CPU add-ons (Super FX GSU-2, SA-1, ST018 ARMv3) with 68000 mailboxes!
    addon_cpus = [
        ("board.bridge_m68k_to_superfx", 0x4000A0, "snes.addon_superfx", "snes.superfx_ram_64k", 0x0000, 61440, [1], 0xF000, [1]),
        ("board.bridge_m68k_to_sa1", 0x4000A4, "snes.addon_sa1", "snes.sa1_iram_2k", 0x0000, 2048, [1], 0xE900, [1]),
        ("board.bridge_m68k_to_st018", 0x4000A8, "snes.addon_st018", "snes.st018_ram_16k", 0x00000000, 16384, [1, 2, 4], 0x00010000, [1, 4]),
    ]
    for bid, m68k_base, cpu_id, ram_id, ram_base, ram_size, ram_widths, mbox_addr, mbox_widths in addon_cpus:
        sel["helpers"].append({
            "backend_kind": "helper_mailbox",
            "bus_width_bits": 8,
            "clock_hz": 7670454,
            "endianness": "big",
            "fidelity_notes": f"Opposite-direction 1-byte mailbox between 68000 (0x{m68k_base+1:06X}) and cartridge CPU {cpu_id}.",
            "hardware_reference": f"68000<->{cpu_id} cartridge mailbox",
            "instance_id": bid,
            "is_subfunction": False,
            "model": f"68000->{cpu_id} Mailbox",
            "parent_id": "board",
            "requires": [],
            "revision": "v5",
            "role": "bridge",
            "timing_model": "bus_clocked",
        })
        sel["address_maps"].extend([
            {
                "allowed_widths": [1], "base": m68k_base, "byte_lane": "odd", "exec": False,
                "master_id": "genesis.cpu_m68000", "read": True, "size": 2, "target_id": bid,
                "target_offset": 0, "via_id": "board.addr_decoder_m68k", "wait_states": 2, "write": True,
            },
            {
                "allowed_widths": ram_widths, "base": ram_base, "exec": True,
                "master_id": cpu_id, "read": True, "size": ram_size, "target_id": ram_id,
                "target_offset": 0, "wait_states": 0, "write": True,
            },
            {
                "allowed_widths": mbox_widths, "base": mbox_addr, "exec": False,
                "master_id": cpu_id, "read": True, "size": 4 if 4 in mbox_widths else 2, "target_id": bid,
                "target_offset": 0, "wait_states": 1, "write": True,
            },
        ])
        sel["routes"].append({
            "from_id": "genesis.cpu_m68000", "kind": "byte_lane_mailbox", "protocol": "cmd_ack_1byte",
            "route_id": f"route.{bid.replace('board.', '')}", "to_id": cpu_id, "via_id": bid, "wait_states": 2, "width_bits": 8,
        })

    # Wire the 7 cartridge expansion audio chips + expansion RAM banks onto their authentic host CPUs!
    sel["address_maps"].extend([
        # NES cartridge expansion audio + MMC5 ExRAM ($5C00-$5FFF, $6000-$605F)
        {"allowed_widths": [1], "base": 0x5C00, "exec": False, "master_id": "nes.cpu_2a03", "read": True, "size": 1024, "target_id": "nes.mmc5_exram_1k", "target_offset": 0, "wait_states": 0, "write": True},
        {"allowed_widths": [1], "base": 0x6000, "exec": False, "master_id": "nes.cpu_2a03", "read": True, "size": 16, "target_id": "nes.addon_vrc6", "target_offset": 0, "wait_states": 0, "write": True},
        {"allowed_widths": [1], "base": 0x6010, "exec": False, "master_id": "nes.cpu_2a03", "read": True, "size": 4, "target_id": "nes.addon_vrc7", "target_offset": 0, "wait_states": 0, "write": True},
        {"allowed_widths": [1], "base": 0x6020, "exec": False, "master_id": "nes.cpu_2a03", "read": True, "size": 16, "target_id": "nes.addon_sunsoft5b", "target_offset": 0, "wait_states": 0, "write": True},
        {"allowed_widths": [1], "base": 0x6030, "exec": False, "master_id": "nes.cpu_2a03", "read": True, "size": 16, "target_id": "nes.addon_n163", "target_offset": 0, "wait_states": 0, "write": True},
        {"allowed_widths": [1], "base": 0x6040, "exec": False, "master_id": "nes.cpu_2a03", "read": True, "size": 16, "target_id": "nes.addon_mmc5", "target_offset": 0, "wait_states": 0, "write": True},
        # Atari 2600 Pitfall II DPC ($0F00) + SuperChip SARA 128B ($0E00)
        {"allowed_widths": [1], "base": 0x0E00, "exec": False, "master_id": "atari2600.cpu_6507", "read": True, "size": 128, "target_id": "atari2600.addon_sara_ram_128b", "target_offset": 0, "wait_states": 0, "write": True},
        {"allowed_widths": [1], "base": 0x0F00, "exec": False, "master_id": "atari2600.cpu_6507", "read": True, "size": 8, "target_id": "atari2600.addon_dpc", "target_offset": 0, "wait_states": 0, "write": True},
        # Master System FM Sound Unit YM2413 ($7F20)
        {"allowed_widths": [1], "base": 0x7F20, "exec": False, "master_id": "sms.cpu_z80a", "read": True, "size": 2, "target_id": "sms.addon_ym2413", "target_offset": 0, "wait_states": 0, "write": True},
        # Expansion RAM Cartridges: N64 4 MiB Expansion Pak (0x00400000), Saturn 4 MiB RAM Cart (0x02400000), PCE Arcade Card 2 MiB (0x2000..0x3FFF window)
        {"allowed_widths": [1, 2, 4], "base": 0x00400000, "exec": False, "master_id": "n64.cpu_vr4300", "read": True, "size": 4194304, "target_id": "n64.addon_expansion_rdram_4m", "target_offset": 0, "wait_states": 0, "write": True},
        {"allowed_widths": [1, 2, 4], "base": 0x02400000, "exec": False, "master_id": "saturn.cpu_sh2_master", "read": True, "size": 4194304, "target_id": "saturn.addon_ram_cart_4m", "target_offset": 0, "wait_states": 0, "write": True},
        {"allowed_widths": [1], "base": 0x2000, "exec": False, "master_id": "pce.cpu_huc6280", "read": True, "size": 8192, "target_id": "pce.addon_arcade_ram_2m", "target_offset": 0, "wait_states": 0, "write": True},
    ])

    for aid in ["nes.addon_vrc6", "nes.addon_vrc7", "nes.addon_sunsoft5b", "nes.addon_n163", "nes.addon_mmc5", "atari2600.addon_dpc", "sms.addon_ym2413"]:
        sel["routes"].append({
            "from_id": aid, "kind": "audio_pcm", "protocol": "pcm_44k1",
            "route_id": f"route.{aid.replace('.', '_')}_to_mixer", "to_id": "board.audio_mixer", "wait_states": 0, "width_bits": 16,
        })

    sel["guest_abi"]["version"] = 5
    sel["guest_abi"]["m68k_addon_svp_addr"] = 0x410000
    sel["guest_abi"]["m68k_addon_dsp1_addr"] = 0x410100
    sel["guest_abi"]["m68k_addon_cx4_addr"] = 0x410200
    sel["guest_abi"]["m68k_addon_sdd1_addr"] = 0x410300
    sel["guest_abi"]["m68k_addon_spc7110_addr"] = 0x410400
    sel["guest_abi"]["m68k_addon_superfx_mbox"] = 0x4000A1
    sel["guest_abi"]["m68k_addon_sa1_mbox"] = 0x4000A5
    sel["guest_abi"]["m68k_addon_st018_mbox"] = 0x4000A9

    sel_path = BOARDS / "idea0002-full-v5.selection.json"
    sel_path.write_text(json.dumps(sel, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"Wrote {BOARDS / 'catalog-v5.json'} and {sel_path}")


if __name__ == "__main__":
    build_v5()
