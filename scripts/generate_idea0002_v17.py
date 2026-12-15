#!/usr/bin/env python3
"""Derive a Saturn direct-color background from the immutable v16 board."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
SOURCE = "idea0002-full-v16"
BOARD = "idea0002-full-v17"
CATALOG = "catalog-v17.json"
VDP, VRAM = "saturn.vdp2", "saturn.vdp2_vram_512k"
WORDS, REGS = 0x11000000, 0x11080000


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != "catalog-v16.json" or sel["guest_abi"]["version"] != 16 or
            old["lock_sha256"] != "e4c331b90c729fe0df6d220ce5d0ec81ac5168347cf38ec1e691a9796d531601"):
        raise ValueError("Expected the immutable v16 board and catalog")
    catalog = json.loads((BOARDS / sel["catalog_path"]).read_text(encoding="utf-8"))
    catalog["catalog_version"] = "17.0"
    entries = {i["instance_id"]: i for d in catalog["donors"] for i in d["instances"]}
    entries[VDP].update(
        backend_kind="saturn_vdp2",
        fidelity_notes="Single direct-color bitmap background in 512 KiB of VDP2 VRAM. "
                       "Custom word bridge for enable and integer scroll. Bit 15 gates the "
                       "upper 640x256 layer over PVR2 scanout and behind the PS1 foreground.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v17 Saturn VDP2 scrolling direct-color background on the dual ARM bus")
    sel["guest_abi"].update(version=17, saturn_vdp2_vram_base=WORDS, saturn_vdp2_base=REGS)

    def wire(name, source, target, kind, protocol, bits):
        sel["routes"].append(dict(
            route_id=f"route.v17_{name}", from_id=source, to_id=target,
            kind=kind, protocol=protocol, wait_states=0, width_bits=bits))

    for master in ("3do.cpu_arm60", "snes.addon_st018"):
        name = master.replace(".", "_")
        for target, base, size, widths in ((VRAM, WORDS, 512 << 10, [2, 4]), (VDP, REGS, 8, [2])):
            sel["address_maps"].append({
                "master_id": master, "target_id": target, "base": base, "size": size, "target_offset": 0,
                "allowed_widths": widths, "wait_states": 0, "read": True, "write": True, "exec": False,
            })
        wire(f"{name}_vram", master, VRAM, "memory_bus", "saturn_vdp2_le_words", 32)
        wire(f"{name}_vdp2", master, VDP, "register_bus", "saturn_vdp2_mmio", 16)
    wire("vdp2_vram", VDP, VRAM, "memory_bus", "saturn_vdp2_words", 16)
    wire("vdp2_layer", VDP, "dreamcast.pvr2_clx2", "video_scanout", "saturn_vdp2_bgr555_background", 16)
    sel["output_contracts"]["play_display"]["saturn_vdp2_background"] = dict(
        device_id=VDP, memory_id=VRAM, format="BGR555", mode="bit15_opaque",
        origin="board_scroll", before="ps1.gpu", width=1024, height=256, visible_width=640)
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
