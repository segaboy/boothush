#!/usr/bin/env python3
"""Derive the v10 dual-ARM GP0/GP1 board from the immutable v9 selection."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
BOARD = "idea0002-full-v10"
SOURCE = "idea0002-full-v9"
CATALOG = "catalog-v10.json"
GPU = "ps1.gpu"
VRAM = "ps1.vram_1m"
BASE = 0x07000000
CONTROLS = "board.play_controls"


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != "catalog-v6.json" or sel["guest_abi"]["version"] != 9 or
            old["lock_sha256"] != "d5a80c6cb4eab69e650188905501c092498ba95d4cb2a6962e397b6f6539925f"):
        raise ValueError("Expected the v9 board and its existing catalog")
    catalog = json.loads((BOARDS / sel["catalog_path"]).read_text(encoding="utf-8"))
    catalog["catalog_version"] = "10.0"
    gpu = next(i for d in catalog["donors"] for i in d["instances"] if i["instance_id"] == GPU)
    gpu.update(backend_kind="ps1_gpu", timing_model="command_driven",
               fidelity_notes="GP0/GP1 subset via 32-bit board ports. 1024x512 BGR555 in donor VRAM. "
                              "Command processing and display latch do not model GPU cycle or scanline timing.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v10 dual-ARM GP0/GP1 ports with PS1 VRAM scanout")
    sel["guest_abi"].update(version=10, ps1_gpu_base=BASE)
    controls = next(h for h in sel["helpers"] if h["instance_id"] == CONTROLS)
    controls.update(revision="v10", requires=["3do.cpu_arm60", "genesis.cpu_m68000", GPU],
                    fidelity_notes=controls["fidelity_notes"] +
                    " V10 latches 320x240 BGR555 pixels at the GP1 display start on publication.")

    for master in ("snes.addon_st018", "3do.cpu_arm60"):
        sel["address_maps"].append({
            "master_id": master, "target_id": GPU, "base": BASE, "size": 8,
            "target_offset": 0, "allowed_widths": [4], "wait_states": 0,
            "read": True, "write": True, "exec": False,
        })
        sel["routes"].append({
            "route_id": "route.v10_" + master.replace(".", "_") + "_gp0_gp1",
            "from_id": master, "to_id": GPU, "kind": "register_bus",
            "protocol": "ps1_gp0_gp1", "wait_states": 0, "width_bits": 32,
        })
    sel["routes"].extend([
        dict(route_id="route.v10_ps1_vram", from_id=GPU, to_id=VRAM, kind="memory_bus",
             protocol="bgr555_1024x512", wait_states=0, width_bits=16),
        dict(route_id="route.v10_ps1_display", from_id=GPU, to_id=CONTROLS, kind="video_scanout",
             protocol="bgr555_320x240", wait_states=0, width_bits=16),
    ])
    sel["display_modes"].append(dict(device_id=GPU, memory_id=VRAM, mode_name="GP1_320x240_BGR555",
                                     width=320, height=240, bpp=16, overhead_bytes=0))
    sel["output_contracts"]["play_display"] = dict(
        device_id=GPU, memory_id=VRAM, format="BGR555", width=320, height=240,
        origin="gp1_display_start", latch_id=CONTROLS, latch_offset=8)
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
        # Compare all existing files before creating any. Ignore only native
        # newline translation between Windows and Linux Git checkouts.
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
