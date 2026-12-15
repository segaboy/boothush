#!/usr/bin/env python3
"""Derive a dual-bank 32X direct-color overlay from the immutable v13 board."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
SOURCE = "idea0002-full-v13"
BOARD = "idea0002-full-v14"
CATALOG = "catalog-v14.json"
VDP, PVR = "sega32x.vdp_315_5781", "dreamcast.pvr2_clx2"
STORES = ["sega32x.fb_dram_0_128k", "sega32x.fb_dram_1_128k"]
FB, SIZE, REGS = 0x09000000, 0x20000, 0x09040000


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != "catalog-v13.json" or sel["guest_abi"]["version"] != 13 or
            old["lock_sha256"] != "ddbf40404cd625cb835700bb5807f3c32aaa04a6bff65f0750e6cd8da6489337"):
        raise ValueError("Expected the immutable v13 board and catalog")
    catalog = json.loads((BOARDS / sel["catalog_path"]).read_text(encoding="utf-8"))
    catalog["catalog_version"] = "14.0"
    entries = {i["instance_id"]: i for d in catalog["donors"] for i in d["instances"]}
    entries[VDP].update(
        backend_kind="sega32x_vdp_direct",
        fidelity_notes="Direct-color line table and frame select in the two 128 KiB donor banks. "
                       "The custom ARM bridge stores little-endian 16-bit words in address order. "
                       "PVR2 receives a 128x28 keyed priority layer at 2x scale. No palette or RLE modes.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v14 dual-bank 32X direct-color window into the 640x480 PVR2 display")
    sel["guest_abi"].update(version=14, sega32x_fb0_base=FB, sega32x_fb1_base=FB + SIZE,
                            sega32x_fb_size=SIZE, sega32x_vdp_base=REGS)

    def wire(name, source, target, kind, protocol, bits):
        sel["routes"].append(dict(
            route_id=f"route.v14_{name}", from_id=source, to_id=target,
            kind=kind, protocol=protocol, wait_states=0, width_bits=bits))

    for master in ("3do.cpu_arm60", "snes.addon_st018"):
        name = master.replace(".", "_")
        for index, target in enumerate([*STORES, VDP]):
            control = target == VDP
            sel["address_maps"].append({
                "master_id": master, "target_id": target, "base": REGS if control else FB + index * SIZE,
                "size": 0x20 if control else SIZE, "target_offset": 0,
                "allowed_widths": [2] if control else [2, 4], "wait_states": 0,
                "read": True, "write": True, "exec": False,
            })
            if control:
                wire(f"{name}_vdp", master, VDP, "register_bus", "sega32x_vdp_mmio", 16)
            else:
                wire(f"{name}_fb{index}", master, target, "memory_bus", "sega32x_le_words", 32)
    for index, bank in enumerate(STORES):
        wire(f"vdp_fb{index}", VDP, bank, "memory_bus", "sega32x_direct_words", 16)
        sel["display_modes"].append(dict(
            device_id=VDP, memory_id=bank, mode_name=f"32X_DIRECT_FB{index}_WINDOW",
            width=128, height=28, bpp=16, overhead_bytes=512))
    wire("sega32x_overlay", VDP, PVR, "video_scanout", "sega32x_bgr555_overlay", 16)
    sel["output_contracts"]["play_display"]["sega32x_overlay"] = dict(
        device_id=VDP, memory_ids=STORES, format="BGR555", origin="line_table",
        mode="color_key_priority", width=128, height=28, scale=2)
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
