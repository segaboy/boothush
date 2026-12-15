#!/usr/bin/env python3
"""Derive a Saturn sprite layer and low RAM apertures from the immutable v14 board."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
SOURCE = "idea0002-full-v14"
BOARD = "idea0002-full-v15"
CATALOG = "catalog-v15.json"
VDP, PVR = "saturn.vdp1", "dreamcast.pvr2_clx2"
VRAM, LOW = "saturn.vdp1_vram_512k", "saturn.work_ram_low_1m"
WORDS, REGS, RAM = 0x0A000000, 0x0A080000, 0x0B000000


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != "catalog-v14.json" or sel["guest_abi"]["version"] != 14 or
            old["lock_sha256"] != "be0f7ca1f0cebaa348dd182d6eb95ff077a87efa6bbff42e7ffc734ebedf4dd3"):
        raise ValueError("Expected the immutable v14 board and catalog")
    catalog = json.loads((BOARDS / sel["catalog_path"]).read_text(encoding="utf-8"))
    catalog["catalog_version"] = "15.0"
    entries = {i["instance_id"]: i for d in catalog["donors"] for i in d["instances"]}
    entries[VDP].update(
        backend_kind="saturn_vdp1",
        fidelity_notes="Direct-color sprite commands and texture words in 512 KiB VDP1 VRAM. "
                       "The ARM bridge presents little-endian words. Two internal 512x256 buffers "
                       "feed a keyed layer with board-specific position and blend registers on PVR2.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v15 Saturn VDP1 sprite layer and low work RAM on the dual ARM bus")
    sel["guest_abi"].update(version=15, saturn_vdp1_vram_base=WORDS, saturn_vdp1_base=REGS,
                            saturn_low_base=RAM)

    def wire(name, source, target, kind, protocol, bits):
        sel["routes"].append(dict(
            route_id=f"route.v15_{name}", from_id=source, to_id=target,
            kind=kind, protocol=protocol, wait_states=0, width_bits=bits))

    for master in ("3do.cpu_arm60", "snes.addon_st018"):
        name = master.replace(".", "_")
        for target, base, size, widths in (
                (VRAM, WORDS, 512 << 10, [2, 4]), (VDP, REGS, 0x40, [2]), (LOW, RAM, 1 << 20, [1, 2, 4])):
            sel["address_maps"].append({
                "master_id": master, "target_id": target, "base": base, "size": size, "target_offset": 0,
                "allowed_widths": widths, "wait_states": 0, "read": True, "write": True, "exec": False,
            })
        wire(f"{name}_vram", master, VRAM, "memory_bus", "saturn_vdp1_le_words", 32)
        wire(f"{name}_vdp1", master, VDP, "register_bus", "saturn_vdp1_mmio", 16)
        wire(f"{name}_low", master, LOW, "memory_bus", "saturn_low_le", 32)
    wire("vdp1_vram", VDP, VRAM, "memory_bus", "saturn_vdp1_words", 16)
    wire("vdp1_overlay", VDP, PVR, "video_scanout", "saturn_vdp1_bgr555_overlay", 16)
    # Command and texture storage does not back VDP1's internal framebuffers.
    sel["output_contracts"]["play_display"]["saturn_vdp1_overlay"] = dict(
        device_id=VDP, command_memory_id=VRAM, format="BGR555", origin="board_registers",
        mode="color_key_blend", width=512, height=256, scale=1, internal_buffers=2)
    return catalog, sel


def materialize(exe, directory):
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
