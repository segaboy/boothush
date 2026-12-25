#!/usr/bin/env python3
"""Generate hardware header, assembler constants, linker regions, and participation ledger from a locked board."""
import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# Specific proposed gameplay job in The Sluice for every donor family / role on idea0002-full-v1.
PROPOSED_JOBS = {
    "atari2600.cpu_6507": ("Sample player forward/direction pins from RIOT SWCHA, track edge/sequence in RIOT RAM, emit movement byte over cartridge latch, drive TIA oxygen HUD and metallic ratchet audio", "genesis.cpu_m68000 / board.display_compositor / board.audio_mixer"),
    "atari2600.riot_6532": ("Provide electrical joystick input pins (SWCHA) and debounce interval timing", "atari2600.cpu_6507"),
    "atari2600.riot_ram_128b": ("Store previous SWCHA state, packet sequence counter, and HUD gauge level", "atari2600.cpu_6507"),
    "atari2600.tia_co10444": ("Generate timed 16-scanline playfield/color oxygen & area HUD gauge via WSYNC", "board.display_compositor"),
    "atari2600.tia_audio": ("Synthesize poly9 metallic ratchet sound layer during Sluice gate motion", "board.audio_mixer"),
    "atari2600.boot_rom_4k": ("Hold 6507 controller-sampler, HUD-kernel, and TIA-ratchet guest program", "atari2600.cpu_6507"),
    "genesis.cpu_m68000": ("Coordinate board boot, consume 6507 movement latch, advance player position, run Quake PVS decompression + R_MarkLeaves, build surface worklist, drive Genesis VDP and dispatch SNES audio commands", "genesis.vdp_315_5313 / snes.cpu_spc700 / dreamcast.cpu_sh4"),
    "genesis.vdp_315_5313": ("Render visible Sluice room tiles, gate wall, and pressure-plate scene onto Plane A 320x224 layer", "board.display_compositor"),
    "genesis.work_ram_64k": ("Hold 68000 stack, player/area state, PVS scratch/output masks, BSP leaf/ancestor visframe table, and surface worklist", "genesis.cpu_m68000"),
    "genesis.boot_rom_128k": ("Hold 68000 reset vectors, board startup, Quake PVS/R_MarkLeaves worker, and VDP/SPC700 dispatch code", "genesis.cpu_m68000"),
    "genesis.vram_64k": ("Store 8x8 4bpp world surface tiles and Plane A nametable for visible Sluice leaves", "genesis.vdp_315_5313"),
    "genesis.cram_128b": ("Store active 9-bit BGR palette for Area A, Area B, leaf 3 wall, and rising gate", "genesis.vdp_315_5313"),
    "snes.cpu_spc700": ("Execute sound driver out of ARAM, consume gate-trigger byte from odd-byte-lane CPUIO0, acknowledge on outbound port, key-on S-DSP voice", "snes.dsp_sdsp / genesis.cpu_m68000"),
    "snes.dsp_sdsp": ("Synthesize BRR sampled gate impact and ARAM echo return for Sluice gate activation", "board.audio_mixer"),
    "snes.aram_64k": ("Store SPC700 sound driver, BRR source directory, gate-impact BRR sample, and echo buffer", "snes.cpu_spc700 / snes.dsp_sdsp"),
    "dreamcast.cpu_sh4": ("Principal Quake engine CPU released from reset by 68000; owns Host_Init, Sys_FloatTime (TMU0), Host_FilterTime, Sluice simulation, and live 3D textured software rendering from classick_quake.wad into Dreamcast VRAM", "dreamcast.vram_8m / board.display_compositor"),
    "dreamcast.tmu0": ("Free-running microsecond hardware timer derived from SH-4 rational clock powering Quake Sys_FloatTime", "dreamcast.cpu_sh4"),
    "dreamcast.main_ram_16m": ("Primary 16 MiB SDRAM heap shared by 68000 banked transfer window and SH-4 holding classick_quake.wad, BSP/PVS payloads, and shared world state", "genesis.cpu_m68000 / dreamcast.cpu_sh4"),
    "dreamcast.vram_8m": ("Store live 320x176 RGB24 3D software-rendered Sluice view written by SH-4", "board.display_compositor"),
    "genesis.cpu_z80a": ("Execute sound driver out of 8 KiB Z80 SRAM, consume command from 68000 mailbox, drive YM2612 FM motor ramp and SN76489 PSG plate chime, and acknowledge", "genesis.fm_ym2612 / genesis.psg_sn76489 / genesis.cpu_m68000"),
    "genesis.z80_sram_8k": ("Hold Z80A sound driver and FM/PSG envelope state", "genesis.cpu_z80a"),
    "genesis.fm_ym2612": ("Synthesize 6-channel FM sluice motor ramp & bass drone layer at 44.1 kHz", "board.audio_mixer"),
    "genesis.psg_sn76489": ("Synthesize TI SN76489 square/noise pressure-plate confirmation chime at 44.1 kHz", "board.audio_mixer"),
    "nes.cpu_2a03": ("Consume gate-water command from 68000 mailbox and sequence NES 2A03 APU pulse/noise water channel transient", "nes.apu_2a03 / genesis.cpu_m68000"),
    "nes.apu_2a03": ("Synthesize NES 2A03 APU pulse+noise water-rush transient at 44.1 kHz", "board.audio_mixer"),
    "nes.ram_2k": ("Hold NES 2A03 stack and sound sequencer state", "nes.cpu_2a03"),
    "nes.boot_rom_32k": ("Hold NES 2A03 mailbox & APU sound driver ROM", "nes.cpu_2a03"),
    "board.sh4_reset_ctrl": ("Hold dreamcast.cpu_sh4 in hardware reset until 68000 writes release bit at 0x400020", "dreamcast.cpu_sh4"),
    "board.bridge_m68k_to_z80": ("Opposite-direction 1-byte command/ack mailbox crossing 68000 -> Genesis Z80A", "genesis.cpu_z80a"),
    "board.bridge_m68k_to_nes": ("Opposite-direction 1-byte command/ack mailbox crossing 68000 -> NES 2A03", "nes.cpu_2a03"),
    "board.addr_decoder_m68k": ("Decode 68000 bus regions with permission and wait-state enforcement", "genesis.cpu_m68000"),
    "board.bridge_2600_to_m68k": ("Cross 1.19 MHz 6507 -> 7.67 MHz 68000 clock domain with 1-byte ready/ack/seq handshake", "genesis.cpu_m68000"),
    "board.bridge_m68k_to_spc700": ("Translate 68000 odd byte lanes 0x300001/3/5/7 to SNES SPC700 CPUIO0..3 with 4 wait states", "snes.cpu_spc700"),
    "board.bank_sel_m68k_xfer": ("Select active 64 KiB page of Dreamcast 16 MiB SDRAM in 68000 transfer window 0x200000-0x20FFFF", "genesis.cpu_m68000"),
    "board.display_compositor": ("Composite Genesis 315-5313 320x224 world view and Atari 2600 TIA 16-line HUD into 320x240 RGB24 output", "video_capture_ppm"),
    "board.audio_mixer": ("Deterministically mix per-chip 44.1 kHz audio stems into final gameplay mix", "audio_capture_wav"),
}


def default_job_for(inst):
    iid = inst["instance_id"]
    if iid in PROPOSED_JOBS:
        return PROPOSED_JOBS[iid]
    role = inst["role"]
    donor = inst.get("donor_id", "board")
    if role in ("cpu", "sub_cpu"):
        return (f"Cooperate on bounded Sluice gameplay work (entity/particle/surface/map sub-job assigned to {donor})", "dreamcast.cpu_sh4")
    if role == "audio_cpu":
        return (f"Sequence dedicated audio cue/envelope channel on {donor}", f"{donor} audio generator")
    if role in ("audio", "audio_dsp"):
        return (f"Render dedicated distinct audible gameplay layer in The Sluice on {donor}", "board.audio_mixer")
    if role in ("gpu", "video"):
        return (f"Produce dedicated visual pass, reflection, particle, or auxiliary map layer on {donor}", "board.display_compositor")
    if role in ("memory", "vram", "sound_ram", "scratchpad", "rom"):
        return (f"Back live working set, tile/surface buffer, or audio sample storage for {donor}", inst.get("parent_id", donor))
    return (f"Perform modeled board support/I/O role on {donor}", "board.addr_decoder_m68k")


def generate(lock_path: Path, out_prefix: Path):
    lock = json.loads(lock_path.read_text(encoding="utf-8"))
    lock_hash = lock["lock_sha256"]
    abi = lock.get("guest_abi", {})

    # 1. Generated C header
    guard = lock["board_id"].upper().replace("-", "_") + "_GENERATED_H"
    lines = [
        "/* AUTO-GENERATED FROM LOCKED BOARD DEFINITION — DO NOT EDIT BY HAND. */",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        f'#define IDEA0002_BOARD_ID "{lock["board_id"]}"',
        f'#define IDEA0002_BOARD_LOCK_SHA256 "{lock_hash}"',
        f'#define IDEA0002_BOOT_CPU "{lock["boot_cpu"]}"',
        "",
    ]
    for k in sorted(abi.keys()):
        v = abi[k]
        macro = "IDEA0002_" + k.upper()
        if isinstance(v, int):
            lines.append(f"#define {macro} 0x{v:06X}u")
        elif isinstance(v, list) and all(isinstance(x, int) for x in v):
            for idx, x in enumerate(v):
                lines.append(f"#define {macro}_{idx} 0x{x:06X}u")
    lines.append("")
    lines.append("/* Linker region bounds (derived from canonical lock address_maps) */")
    seen_tags = {}
    for am in lock.get("address_maps", []):
        base_tag = f'{am["master_id"]}_{am["target_id"]}'.upper().replace(".", "_")
        idx = seen_tags.get(base_tag, 0)
        seen_tags[base_tag] = idx + 1
        tag = base_tag if idx == 0 else f"{base_tag}_W{idx}"
        lines.append(f'#define IDEA0002_MAP_{tag}_BASE 0x{am["base"]:06X}u')
        lines.append(f'#define IDEA0002_MAP_{tag}_SIZE 0x{am["size"]:06X}u')
    lines.append("")
    lines.append("#endif")
    out_prefix.with_suffix(".generated.h").write_text("\n".join(lines) + "\n", encoding="utf-8")

    # 2. Generated JSON constants, address tables, linker regions & toolchain manifest
    toolchains = {}
    for inst in lock["instances"]:
        if inst.get("toolchain_contract"):
            toolchains[inst["instance_id"]] = {
                "toolchain_contract": inst["toolchain_contract"],
                "endianness": inst["endianness"],
                "bus_width_bits": inst["bus_width_bits"],
                "clock_hz": inst["clock_hz"],
                "reset_vector_address": inst.get("reset_vector_address", 0),
            }
    gen_json = {
        "schema_version": "boothush.board_generated_contract.v1",
        "board_id": lock["board_id"],
        "board_lock_sha256": lock_hash,
        "boot_cpu": lock["boot_cpu"],
        "guest_abi": abi,
        "address_maps": lock["address_maps"],
        "toolchains": toolchains,
        "output_contracts": lock.get("output_contracts", {}),
    }
    out_prefix.with_suffix(".generated.json").write_text(json.dumps(gen_json, indent=2, sort_keys=True) + "\n", encoding="utf-8")

    # 3. Implementation & Participation Ledger keyed to EVERY immutable instance_id!
    implemented_kinds = {
        "m68000_moira", "sh4_core", "sh2_core", "mips_r3000a", "mips_vr4300",
        "n64_rsp_scalar", "jaguar_gpu",
        "cpu_arm32", "cpu_z80", "cpu_lr35902", "cpu_v30mz", "cpu_8048",
        "cpu_cp1610", "cpu_tlcs900h", "cpu_superfx", "cpu_6507", "cpu_6502",
        "addon_svp", "addon_dsp1", "addon_cx4", "addon_sdd1", "addon_spc7110",
        "addon_vrc6", "addon_ym2413", "addon_dpc",
        "addon_obc1", "addon_dsp2", "addon_srtc", "addon_mmc3", "addon_mbc3", "addon_mbc7",
        "atari2600_riot", "atari2600_tia_audio", "atari2600_tia_video", "atari_pokey",
        "ay3_8914", "wavetable_psg", "lynx_mikey_audio", "odyssey2_audio", "console_dsp_audio",
        "aica_sampler", "ps1_mdec", "ps1_dma",
        "genesis_vdp", "genesis_psg_sn76489", "genesis_fm_ym2612",
        "gb_apu", "sega32x_pwm", "sega32x_vdp_direct", "saturn_vdp1", "saturn_vdp2", "ps1_spu", "ps1_gpu", "pvr2_display", "pvr2_ta", "ps1_gte",
        "nes_apu", "snes_spc700", "snes_sdsp", "memory_bank", "memory_rom",
        "helper_decoder", "helper_bridge", "helper_latch", "helper_mailbox",
        "helper_reset_ctrl", "helper_bank_selector", "helper_arbiter",
        "helper_compositor", "helper_mixer", "media_drive",
    }
    raster_backends = {}
    if "raster_base" in abi:
        if __package__:
            from .generate_idea0002_v18_raster import BACKENDS as raster_backends
        else:
            from generate_idea0002_v18_raster import BACKENDS as raster_backends
    rows = []
    # The published v18 PC Engine ledger predates the generic wording and is frozen.
    generic = bool(raster_backends) or lock["board_id"] in {f"idea0002-full-v{v}" for v in range(11, 18)}
    for inst in lock["instances"]:
        if inst.get("disabled"):
            continue
        job, consumer = default_job_for(inst)
        kind = inst.get("backend_kind", "unimplemented")
        impl = kind in implemented_kinds or (kind is not None and kind == raster_backends.get(inst["instance_id"]))
        status = "implemented" if impl else "unimplemented"
        if generic:
            status = "registered" if impl else "unimplemented"
            job, consumer = "", ""
        elif impl and lock["board_id"] in (
            "idea0002-full-v6", "idea0002-full-v7", "idea0002-full-v8", "idea0002-full-v9", "idea0002-full-v10"
        ):
            status = "registered"  # Code availability alone cannot establish participation.
            job, consumer = "", ""
        rows.append({
            "instance_id": inst["instance_id"],
            "parent_id": inst["parent_id"],
            "donor_revision": inst.get("donor_revision", "board-v1"),
            "role": inst["role"],
            "is_subfunction": inst.get("is_subfunction", False),
            "backend_kind": inst.get("backend_kind", "unimplemented"),
            "evidence_status": status,
            "proposed_job": job,
            "scenario": "" if generic else "the_sluice",
            "phase": "",
            "start_tick": 0,
            "end_tick": 0,
            "trace_event_ids": [],
            "producer": inst["instance_id"],
            "physical_path": "",
            "data_or_signal": "",
            "consumer": consumer,
            "downstream_observation": "",
            "expected_change": "",
            "controlled_intervention": "",
            "measured_change": "",
            "unaffected_checks": [],
            "profile_hash": lock_hash,
            "emulator_hash": "",
            "guest_image_hashes": {},
            "replay_hash": "",
            "artifact_hashes": {},
            "fidelity_limits": inst.get("fidelity_notes", ""),
            "test_id": "",
            "blocker": "" if impl else f"Missing BootHush backend for {inst['model']} ({inst['instance_id']})",
            "next_action": ("Attach guest causal proof" if generic else "Attach Sluice causal proof")
                           if impl else f"Implement standalone BootHush backend for {inst['model']}",
        })
    ledger = {
        "schema_version": "boothush.participation_ledger.v1",
        "board_id": lock["board_id"],
        "board_lock_sha256": lock_hash,
        "total_expected_instances": len(rows),
        "rows": rows,
    }
    out_prefix.with_suffix(".ledger.json").write_text(json.dumps(ledger, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"Generated header, contract JSON, and ledger ({len(rows)} rows) for lock {lock_hash[:16]}...")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--lock", required=True, type=Path)
    p.add_argument("--out-prefix", required=True, type=Path)
    a = p.parse_args()
    generate(a.lock, a.out_prefix)


if __name__ == "__main__":
    main()
