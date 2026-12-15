#!/usr/bin/env python3
"""Derive a PVR2 tile accelerator from the immutable v15 board."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
SOURCE = "idea0002-full-v15"
BOARD = "idea0002-full-v16"
CATALOG = "catalog-v16.json"
PVR, VRAM = "dreamcast.pvr2_clx2", "dreamcast.vram_8m"
WORDS, FIFO = 0x0D000000, 0x10000000


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != "catalog-v15.json" or sel["guest_abi"]["version"] != 15 or
            old["lock_sha256"] != "9c832de6bd705f9b07819cbb9d1bcb6582bc0522360e10eb9dbf7039d6f3de3b"):
        raise ValueError("Expected the immutable v15 board and catalog")
    catalog = json.loads((BOARDS / sel["catalog_path"]).read_text(encoding="utf-8"))
    catalog["catalog_version"] = "16.0"
    entries = {i["instance_id"]: i for d in catalog["donors"] for i in d["instances"]}
    entries[PVR].update(
        backend_kind="pvr2_ta",
        fidelity_notes="RGB565 scanout and a tile accelerator subset. The ARM masters share a "
                       "TA FIFO and a 32-bit aperture to the existing 8 MiB VRAM. VRAM list DMA "
                       "and keyed RGB565 composition over PS1 are custom board functions.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v16 PVR2 tile accelerator with dual ARM FIFO and VRAM access")
    sel["guest_abi"].update(version=16, pvr2_vram_base=WORDS, pvr2_fifo_base=FIFO)

    def wire(name, source, target, kind, protocol, bits):
        sel["routes"].append(dict(
            route_id=f"route.v16_{name}", from_id=source, to_id=target,
            kind=kind, protocol=protocol, wait_states=0, width_bits=bits))

    for master in ("3do.cpu_arm60", "snes.addon_st018"):
        name = master.replace(".", "_")
        for target, base, size in ((VRAM, WORDS, 8 << 20), (PVR, FIFO, 32)):
            sel["address_maps"].append({
                "master_id": master, "target_id": target, "base": base, "size": size, "target_offset": 0,
                "allowed_widths": [4], "wait_states": 0, "read": target == VRAM, "write": True, "exec": False,
            })
        wire(f"{name}_vram", master, VRAM, "memory_bus", "pvr2_vram32", 32)
        wire(f"{name}_fifo", master, PVR, "register_bus", "pvr2_ta_fifo", 32)
    wire("pvr2_render", PVR, VRAM, "memory_bus", "pvr2_ta_render", 64)
    wire("pvr2_list", VRAM, PVR, "memory_bus", "pvr2_ta_list_dma", 64)
    sel["output_contracts"]["play_display"]["pvr2_ta_overlay"] = dict(
        device_id=PVR, memory_id=VRAM, format="RGB565", mode="color_key",
        after="ps1.gpu", before="saturn.vdp1", list_source="mmio_vram_dma")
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
