#!/usr/bin/env python3
"""Derive the board with the AICA sample player, stereo sound and analog controls from v20."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

BOARDS = Path(__file__).resolve().parents[1] / "boards"
SOURCE = "idea0002-full-v20"
BOARD = "idea0002-full-v21"
CATALOG = "catalog-v21.json"
CHIP, MEMORY = "dreamcast.aica_dsp", "dreamcast.audio_ram_2m"
ARM7, ARM60, SH4 = "dreamcast.aica_arm7", "3do.cpu_arm60", "dreamcast.cpu_sh4"
CONTROLS, AXES = "board.play_controls", 0x0500000C
# Processor: registers, sound memory, access widths. The 64 channels take the
# first 0x2000 bytes, the common registers start at 0x2800.
PORTS = {
    ARM7: (0x00800000, 0x00000000, [1, 2, 4]),
    ARM60: (0x1B200000, 0x1B000000, [1, 2, 4]),
    SH4: (0x00700000, 0x00800000, [4]),
}
CHANNELS, COMMON = 0x2000, 0x2800


def digest(value):
    canonical = json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(canonical.encode()).hexdigest()


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_bytes())
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_bytes())
    catalog = json.loads((BOARDS / "catalog-v20.json").read_bytes())
    key = old.pop("lock_sha256")
    if (key != "d57fa3e05e59c3c793f5e28130036bae27183f8d9fb21bc360ae2413d0e957b3"
            or digest(old) != key or digest(catalog) != old["catalog_sha256"]
            or digest(sel) != "b5c7998cc7bd00befa89910616f9ad2b9b67312d5d11ae478e3ba735b4474118"):
        raise ValueError("Expected the immutable v20 lock, catalog and selection")

    catalog["catalog_version"] = "21.0"
    chip, = (item for donor in catalog["donors"] for item in donor["instances"] if item["instance_id"] == CHIP)
    chip.update(
        backend_kind="aica_sampler", model="Yamaha AICA sample player", bus_width_bits=32,
        hardware_reference="64 sampler channels, envelope monitor and timers",
        fidelity_notes="PCM16, PCM8 and ADPCM with loops, pitch, envelopes, levels and pan in stereo at 44.1 kHz. "
                       "The LFO, filter, noise, effect DSP, MIDI and interrupts are not modelled and fault.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v21 AICA sample player, stereo output and analog controls")
    next(h for h in sel["helpers"] if h["instance_id"] == CONTROLS)["fidelity_notes"] += \
        " V21 adds a stick and two triggers at +12."
    abi = sel["guest_abi"]
    abi.update(version=21, arm60_play_axes=AXES, aica_channels=64, aica_common_offset=COMMON,
               aica_bases={cpu: dict(registers=registers, memory=memory)
                           for cpu, (registers, memory, _) in PORTS.items()})
    # The old byte port and the 64-byte window addressed the test oscillator.
    del abi["m68k_sound_ports"][CHIP]
    sel["output_contracts"]["audio"]["channels"] = 2
    sel["address_maps"] = [w for w in sel["address_maps"] if w["target_id"] != CHIP]
    sel["routes"] = [r for r in sel["routes"] if CHIP not in (r["from_id"], r["to_id"])]

    def window(cpu, target, base, offset, size, widths, write=True):
        sel["address_maps"].append(dict(
            master_id=cpu, target_id=target, base=base, size=size, target_offset=offset,
            allowed_widths=widths, wait_states=0, read=True, write=write, exec=False))

    def route(source, target, kind, protocol):
        sel["routes"].append(dict(route_id=f"route.v21.{source}.{target}", from_id=source, to_id=target,
                                  kind=kind, protocol=protocol, wait_states=0, width_bits=32))

    for cpu, (registers, memory, widths) in PORTS.items():
        window(cpu, CHIP, registers, 0, CHANNELS, widths)
        window(cpu, CHIP, registers + COMMON, COMMON, 0x800, widths)
        route(cpu, CHIP, "register_bus", "aica21_mmio")
        if cpu != ARM7:  # The ARM7 runs from this memory already.
            window(cpu, MEMORY, memory, 0, 2 << 20, widths)
            route(cpu, MEMORY, "memory_bus", "aica21_ram")
    route(CHIP, MEMORY, "memory_bus", "aica21_samples")
    route(CHIP, "board.audio_mixer", "audio_pcm", "pcm_44k1_stereo")
    window(ARM60, CONTROLS, AXES, 12, 4, [4], write=False)
    return catalog, sel


def materialize(exe, directory):
    if __package__:
        from .generate_idea0002_lock_artifacts import generate
    else:
        from generate_idea0002_lock_artifacts import generate

    catalog, board = build()
    prefix = directory / BOARD
    selection = prefix.with_suffix(".selection.json")
    for path, obj in ((directory / CATALOG, catalog), (selection, board)):
        path.write_text(json.dumps(obj, sort_keys=True, indent=2) + "\n", encoding="utf-8", newline="\n")
    lock = prefix.with_suffix(".lock.json")
    subprocess.run([str(exe), "--board-resolve", str(selection), "--output", str(lock)],
                   check=True, timeout=30, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    generate(lock, prefix)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--boothush", type=Path, required=True)
    parser.add_argument("--out-dir", type=Path, default=BOARDS)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp)
        materialize(args.boothush.resolve(), stage)
        missing = []
        for src in sorted(stage.iterdir()):
            dest = args.out_dir / src.name
            if not dest.exists() and not args.check:
                missing.append((src, dest))
            elif not dest.is_file() or src.read_text(encoding="utf-8") != dest.read_text(encoding="utf-8"):
                raise SystemExit(f"Missing or different artifact {dest}. Existing locks are immutable.")
        if missing:
            args.out_dir.mkdir(parents=True, exist_ok=True)
            for src, dest in missing:
                with dest.open("xb") as stream:
                    stream.write(src.read_bytes())


if __name__ == "__main__":
    main()
