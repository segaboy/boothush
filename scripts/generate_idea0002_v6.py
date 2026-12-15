#!/usr/bin/env python3
"""Build an explicit, additive successor from the immutable v5 catalog and selection."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_v5 import BOARDS, make_inst
from generate_idea0002_lock_artifacts import generate

BOARD = "idea0002-full-v6"
MASTER = "genesis.cpu_m68000"
SOURCE = "docs/idea0002-v6-sources.md"


def build():
    cat = json.loads((BOARDS / "catalog-v5.json").read_text(encoding="utf-8"))
    sel = json.loads((BOARDS / "idea0002-full-v5.selection.json").read_text(encoding="utf-8"))
    cat["catalog_version"] = "6.0"
    cat["selection_policy"]["expansion_scope"] = (
        "Selected commercial parts and logical storage only. Ports, test apertures, "
        "mixer, and the sensor input are custom board wiring. See " + SOURCE)
    sel.update(board_id=BOARD, catalog_path="catalog-v6.json",
               description="IDEA-0002 v6 commercial cartridge subset and 68000 sound bus")
    abi = sel["guest_abi"]
    abi["version"] = 6
    donors = {d["donor_id"]: d for d in cat["donors"]}
    parts = {i["instance_id"]: i for d in donors.values() for i in d["instances"]}
    for iid, count in (("3do.dram_2m", 4), ("3do.vram_1m", 4), ("intellivision.ram_scratch_240b", 1)):
        parts[iid].update(physical_layout_resolved=True, physical_chip_count=count,
                          fidelity_notes="Layout sources and revision limits in " + SOURCE)
    parts["intellivision.ram_scratch_240b"].update(
        capacity_bytes=256, usable_bytes=240, revision="3539", hardware_reference="2609 scratchpad, 240 bytes mapped")

    def add(iid, name, backend, *, role="cartridge", hz=0, parent=None, cap=None, count=None, deps=(), notes=""):
        donor = iid.split(".")[0]
        part = make_inst(iid, parent or donor, name, name, role, hz, 8, "little",
                         backend, SOURCE, cap=cap, notes=notes)
        if cap is not None:
            part.update(physical_layout_resolved=count is not None, physical_chip_count=count)
        part["requires"] = list(deps)
        if donor == "board":
            sel["helpers"].append(part)
        else:
            donors[donor]["instances"].append(part)
        parts[iid] = part

    def window(target, base, size, master=MASTER, offset=0, width=1, read=True, write=True,
               protocol="cartridge_port", execute=False):
        waits = int(master == MASTER)
        w = dict(master_id=master, base=base, size=size, target_id=target, target_offset=offset,
                 wait_states=waits, allowed_widths=[width], read=read, write=write,
                 notes="Custom board " + protocol, **{"exec": execute})
        if master == MASTER:
            w["via_id"] = "board.addr_decoder_m68k"
        sel["address_maps"].append(w)
        sel["routes"].append(dict(from_id=master, to_id=target, kind="register_bus",
                                  protocol=protocol, width_bits=8 * width, wait_states=waits,
                                  route_id=f"route.v6_{master.replace('.', '_')}_{base:06x}"))

    def bank(iid, name, size, *, parent=None, rom=False, count=None, direct=False):
        add(iid, name, "memory_rom" if rom else "memory_bank", role="rom" if rom else "memory",
            parent=parent, cap=size, count=count,
            notes=("Direct byte access to local storage only. No donor controller, persistence or media protocol."
                   if direct else "Volatile backing store. ROM data supplied as a local guest image."))
    for iid, name, base, size, deps, scope in (
        ("snes.addon_obc1", "Toshiba OBC1", 0x440000, 8192, ["snes.obc1_ram_8k"],
         "Indexed object and packed high bits. Whole-byte packed readback provisional."),
        ("snes.addon_dsp2", "NEC DSP-2", 0x442000, 2, [],
         "Command subset, RQM only. No firmware or execution latency."),
        ("snes.addon_srtc", "Sharp S-RTC", 0x442010, 2, [],
         "Guest time only. Cold calendar, markers and year wrap are model assumptions."),
        ("nes.addon_mmc3", "Nintendo MMC3 TKROM", 0x460000, 65536,
         ["nes.mmc3_prg_rom_256k", "nes.mmc3_chr_rom_128k", "nes.mmc3_prg_ram_8k", "nes.vram_2k"],
         "Bridged CPU and PPU accesses with filtered A12. IRQ latch, no CPU interrupt line."),
        ("gameboy.addon_mbc7", "Nintendo MBC7", 0x470000, 65536,
         ["gameboy.mbc7_rom_1m", "gameboy.mbc7_eeprom_256b", "board.mbc7_tilt_input"],
         "Serial storage and project-supplied acceleration values. No battery or physical sensor timing."),
    ):
        add(iid, name, iid.split(".")[1], deps=deps, notes=scope)
        window(iid, base, size)
        abi["m68k_" + iid.split(".")[1] + "_addr"] = base
    bank("snes.obc1_ram_8k", "OBC1 SRAM", 8192, parent="snes.addon_obc1", count=1)
    bank("nes.mmc3_prg_rom_256k", "TKROM PRG", 262144, parent="nes.addon_mmc3", rom=True)
    bank("nes.mmc3_chr_rom_128k", "TKROM CHR", 131072, parent="nes.addon_mmc3", rom=True)
    bank("nes.mmc3_prg_ram_8k", "TKROM PRG RAM", 8192, parent="nes.addon_mmc3")
    bank("gameboy.mbc7_rom_1m", "MBC7 game ROM", 1048576, parent="gameboy.addon_mbc7", rom=True)
    bank("gameboy.mbc7_eeprom_256b", "LC56 EEPROM", 256, parent="gameboy.addon_mbc7", count=1)
    bank("board.mbc7_tilt_input", "Board X/Y input pins", 4, rom=True, count=0)
    parts["board.mbc7_tilt_input"].update(is_subfunction=True,
        fidelity_notes="Four input bytes. No commercial memory device is claimed.")
    add("gameboy.addon_mbc3", "Nintendo MBC3", "addon_mbc3", hz=32768,
        deps=["gameboy.mbc3_rom_128k", "gameboy.mbc3_ram_32k"],
        notes="Bank selection and deterministic RTC based on elapsed guest time. Cold reset only.")
    bank("gameboy.mbc3_rom_128k", "MBC3 game ROM", 131072, parent="gameboy.addon_mbc3", rom=True)
    bank("gameboy.mbc3_ram_32k", "MBC3 SRAM", 32768, parent="gameboy.addon_mbc3")
    for start, length in ((0, 32768), (0xA000, 8192)):
        window("gameboy.addon_mbc3", start, length, "gameboy.cpu_lr35902", start, execute=start == 0)
    for iid, name, hz, backend, cpu, base, width in (
        ("atari7800.addon_pokey", "Atari cartridge POKEY C012294", 1789773,
         "atari_pokey", "atari7800.cpu_6502c", 0x4000, 1),
        ("intellivision.addon_ecs_psg", "ECS AY-3-8917", 894886,
         "ay3_8914", "intellivision.cpu_cp1610", 0x340, 2)):
        add(iid, name, backend, role="audio", hz=hz, notes="Tone subset only. Board-specific decode, no peripheral I/O.")
        window(iid, base, 16 * width, cpu, width=width)
        sel["routes"].append(dict(from_id=iid, to_id="board.audio_mixer", kind="audio_pcm",
                                  protocol="pcm_44k1", width_bits=16, wait_states=0,
                                  route_id="route." + iid.replace(".", "_") + "_to_mixer"))
    # The sound bus mirrors each processor's register interface, never PCM from the host.
    sources = sorted(i for i, p in parts.items() if p["role"] in ("audio", "audio_dsp"))
    if len(sources) != 36:
        raise ValueError("review sound bus address assignment")
    abi["m68k_sound_ports"] = {}
    for n, iid in enumerate(sources):
        base = 0x480000 + n * 512
        width = 2 if iid in ("ps1.spu", "sega32x.pwm_audio") else 1
        window(iid, base, 512, width=width, read=False, protocol="sound_registers")
        abi["m68k_sound_ports"][iid] = base
    window("dreamcast.tmu0", 0x442020, 4, width=2, write=False, protocol="guest_microseconds")
    abi["m68k_timer_us"] = 0x442020

    # Raw storage apertures are intentionally independent of donor peripherals.
    base = 0x500000
    for iid, name, size, chips in (
        ("snes.bs_psram_512k", "BS-X PSRAM", 524288, None),
        ("snes.bs_sram_32k", "BS-X SRAM", 32768, None),
        ("nes.fds_prg_ram_32k", "FDS RAM adapter PRG", 32768, None),
        ("nes.fds_chr_ram_8k", "FDS RAM adapter CHR", 8192, None),
        ("atari2600.cbs_ram_plus_256b", "CBS RAM Plus", 256, None),
        ("atari2600.starpath_ram_6k", "Supercharger RAM", 6144, None),
        ("intellivision.ecs_ram_2k", "ECS RAM", 2048, None),
        ("colecovision.adam_ram_64k", "ADAM main RAM", 65536, 8),
        ("pce.cd_work_ram_64k", "CD-ROM2 work RAM", 65536, None),
        ("pce.super_system_ram_192k", "Super System Card additional RAM", 196608, None),
        ("saturn.addon_ram_cart_1m", "HSS-0150", 1048576, None),
        ("saturn.addon_backup_512k", "HSS-0111", 524288, None),
        ("ps1.pocketstation_sram_2k", "PocketStation SRAM", 2048, None),
    ):
        bank(iid, name, size, count=chips, direct=True)
        window(iid, base, size, protocol="direct_storage")
        base += (size + 65535) & ~65535
    return cat, sel


def materialize(exe, directory):
    cat, selection = build()
    prefix = directory / BOARD
    for path, data in ((directory / selection["catalog_path"], cat),
                       (prefix.with_suffix(".selection.json"), selection)):
        path.write_text(json.dumps(data, sort_keys=True, indent=2) + "\n", encoding="utf-8", newline="\n")
    lock = prefix.with_suffix(".lock.json")
    subprocess.run([str(exe), "--board-resolve", str(prefix.with_suffix(".selection.json")),
                    "--output", str(lock)], check=True, timeout=30)
    generate(lock, prefix)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--boothush", type=Path, required=True)
    ap.add_argument("--out-dir", type=Path, default=BOARDS)
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    args.out_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.out_dir) as tmp:
        materialize(args.boothush.resolve(), Path(tmp))
        for f in Path(tmp).iterdir():
            dest = args.out_dir / f.name
            if args.check or dest.exists():
                if not dest.exists() or f.read_text(encoding="utf-8") != dest.read_text(encoding="utf-8"):
                    raise SystemExit(f"Missing or different artifact {dest}. Existing locks are immutable.")
        if not args.check:
            for f in Path(tmp).iterdir():
                dest = args.out_dir / f.name
                if not dest.exists():
                    with dest.open("xb") as stream:
                        stream.write(f.read_bytes())


if __name__ == "__main__":
    main()
