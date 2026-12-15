#!/usr/bin/env python3
"""Derive the v11 PVR2 scanout and PS1 overlay board without rewriting v10."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
SOURCE = "idea0002-full-v10"
BOARD = "idea0002-full-v11"
CATALOG = "catalog-v11.json"
PVR = "dreamcast.pvr2_clx2"
VRAM = "dreamcast.vram_8m"
GPU = "ps1.gpu"
PS1_VRAM = "ps1.vram_1m"
LATCH = "board.play_controls"
BASE = 0x08000000


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != "catalog-v10.json" or sel["guest_abi"]["version"] != 10 or
            old["lock_sha256"] != "19e550bd61975f976b59750e822ac9e2ff08c5bf6cbe1c2a3c5fb5935698c129"):
        raise ValueError("Expected the immutable v10 board and catalog")
    catalog = json.loads((BOARDS / sel["catalog_path"]).read_text(encoding="utf-8"))
    catalog["catalog_version"] = "11.0"
    pvr = next(i for d in catalog["donors"] for i in d["instances"] if i["instance_id"] == PVR)
    pvr.update(backend_kind="pvr2_display", timing_model="command_driven",
               fidelity_notes="RGB565 framebuffer scanout subset. PS1 color keying is board glue. "
                              "No tile accelerator, polygon engine or cycle-accurate video timing.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v11 dual-ARM PVR2 640x480 scanout with a PS1 overlay")
    sel["guest_abi"].update(version=11, pvr2_base=BASE)
    controls = next(h for h in sel["helpers"] if h["instance_id"] == LATCH)
    controls.update(revision="v11", requires=["3do.cpu_arm60", "genesis.cpu_m68000", GPU, PVR],
                    fidelity_notes=controls["fidelity_notes"].split(" V10 latches")[0] +
                    " V11 publishes a 640x480 RGB565 base with an optional keyed BGR555 overlay.")
    # Keep the v8/v9 ARM VRAM windows and the v10 GP0/GP1 apertures. Replace
    # the direct PS1-to-latch path, so every published frame goes through PVR2.
    sel["routes"] = [r for r in sel["routes"] if r["route_id"] != "route.v10_ps1_display"]
    for master in ("3do.cpu_arm60", "snes.addon_st018"):
        sel["address_maps"].append({
            "master_id": master, "target_id": PVR, "base": BASE, "size": 0x2000,
            "target_offset": 0, "allowed_widths": [4], "wait_states": 0,
            "read": True, "write": True, "exec": False,
        })
        sel["routes"].append(dict(
            route_id="route.v11_" + master.replace(".", "_") + "_pvr2", from_id=master,
            to_id=PVR, kind="register_bus", protocol="pvr2_mmio", wait_states=0, width_bits=32))
    sel["routes"].extend([
        dict(route_id="route.v11_pvr2_vram", from_id=PVR, to_id=VRAM, kind="memory_bus",
             protocol="rgb565_640x480", wait_states=0, width_bits=64),
        dict(route_id="route.v11_ps1_overlay", from_id=GPU, to_id=PVR, kind="video_scanout",
             protocol="bgr555_640x480_keyed", wait_states=0, width_bits=16),
        dict(route_id="route.v11_pvr2_display", from_id=PVR, to_id=LATCH, kind="video_scanout",
             protocol="rgb565_640x480", wait_states=0, width_bits=16),
    ])
    sel["display_modes"] = [d for d in sel["display_modes"] if d["device_id"] != GPU]
    sel["display_modes"].extend([
        dict(device_id=GPU, memory_id=PS1_VRAM, mode_name="GP1_640x480_BGR555_OVERLAY",
             width=640, height=480, bpp=16, overhead_bytes=0),
        dict(device_id=PVR, memory_id=VRAM, mode_name="PVR2_640x480_RGB565",
             width=640, height=480, bpp=16, overhead_bytes=0),
    ])
    sel["output_contracts"]["play_display"] = dict(
        device_id=PVR, memory_id=VRAM, format="RGB565", width=640, height=480,
        origin="fb_r_sof1", latch_id=LATCH, latch_offset=8,
        overlay=dict(device_id=GPU, memory_id=PS1_VRAM, format="BGR555", width=640, height=480,
                     origin="gp1_display_start", mode="color_key"))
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
