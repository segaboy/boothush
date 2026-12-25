#!/usr/bin/env python3
"""Derive the board with the PS1's motion decoder, its DMA channels and its 24-bit picture, four more buttons
and two motors from v21."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

BOARDS = Path(__file__).resolve().parents[1] / "boards"
SOURCE = "idea0002-full-v21"
BOARD = "idea0002-full-v22"
CATALOG = "catalog-v22.json"
DECODER, DMA = "ps1.mdec", "ps1.dma"
CPU, RAM, GPU, VRAM = "ps1.cpu_r3000a", "ps1.main_ram_2m", "ps1.gpu", "ps1.vram_1m"
ARM60, PVR2 = "3do.cpu_arm60", "dreamcast.pvr2_clx2"
# The PS1's own addresses. The ARM60 sees the main memory where nothing else is.
DECODER_BASE, DMA_BASE, GPU_BASE, RAM_BASE = 0x1F801820, 0x1F801080, 0x1F801810, 0x1C000000
CHANNELS, COMMON = 3, 0x70  # Decoder in, decoder out and GPU, then the control and interrupt words.
SQUARES = 9000              # Macroblocks a second, by Sony's Run-Time Library Overview 4.7.
CONTROLS, MOTORS, MORE = "board.play_controls", 0x05000010, 0x3C00


def digest(value):
    canonical = json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(canonical.encode()).hexdigest()


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_bytes())
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_bytes())
    catalog = json.loads((BOARDS / "catalog-v21.json").read_bytes())
    key = old.pop("lock_sha256")
    if (key != "ab7f217b2fad943873d32202bd4355d7640b356b879c5e22062555b732f71f42"
            or digest(old) != key or digest(catalog) != old["catalog_sha256"]
            or digest(sel) != "bb34332487ebbff8755bff9e13e4defaa625ebd48720ed1ef3bf1a4184a92dfc"):
        raise ValueError("Expected the immutable v21 lock, catalog and selection")

    catalog["catalog_version"] = "22.0"
    ps1, = (donor for donor in catalog["donors"] if donor["donor_id"] == "ps1")
    ps1["citations"].append("Sony Run-Time Library Overview 4.7")
    part = dict(parent_id=CPU, is_subfunction=True, bus_width_bits=32, clock_hz=33868800, endianness="little",
                revision="CXD8530CQ", timing_model="command_driven")
    ps1["instances"] += [
        dict(part, instance_id=DECODER, role="video", backend_kind="ps1_mdec", model="PlayStation motion decoder (MDEC)",
             requires=[CPU, RAM, DMA], hardware_reference="Run-level codes to 16x16 pixel macroblocks",
             fidelity_notes="Quantizer and scale tables, monochrome 4-bit and 8-bit, color 15-bit and 24-bit output at "
                            f"{SQUARES:,} macroblocks a second. Rounding inside the chip is not published."),
        dict(part, instance_id=DMA, role="io", backend_kind="ps1_dma", model="PlayStation DMA channels 0 to 2",
             requires=[CPU, RAM, GPU, DECODER], hardware_reference="Motion decoder in and out, and the GPU",
             fidelity_notes="Blocks by request for the decoder and the GPU's port. Linked lists, chopping, other "
                            "channels and interrupts are not modelled and fault. The CPU keeps the bus."),
    ]
    gpu, = (item for item in ps1["instances"] if item["instance_id"] == GPU)
    gpu["fidelity_notes"] += " V22 adds a 320x240 display in 24-bit color."
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v22 PS1 motion decoder with its DMA channels and 24-bit pictures, "
                           "four more buttons and the motors of a gamepad")
    next(h for h in sel["helpers"] if h["instance_id"] == CONTROLS)["fidelity_notes"] += \
        " V22 adds four buttons at bits 10 to 13 of the mask and takes two motors at +16."
    sel["guest_abi"].update(version=22, ps1_mdec_base=DECODER_BASE, ps1_dma_base=DMA_BASE, ps1_gpu_local_base=GPU_BASE,
                            arm60_ps1_ram_base=RAM_BASE, mdec_macroblocks_per_second=SQUARES,
                            arm60_play_motors=MOTORS, play_more_mask=MORE)
    sel["output_contracts"]["play_display"]["ps1_24bit"] = dict(
        device_id=GPU, memory_id=VRAM, format="RGB888", mode="opaque", origin="gp1_display_start",
        before=PVR2, width=320, height=240, scale=2)

    def window(cpu, target, base, offset, size, widths, read=True):
        sel["address_maps"].append(dict(
            master_id=cpu, target_id=target, base=base, size=size, target_offset=offset,
            allowed_widths=widths, wait_states=0, read=read, write=True, exec=False))

    def route(source, target, kind, protocol, width=32):
        sel["routes"].append(dict(route_id=f"route.v22.{source}.{target}", from_id=source, to_id=target,
                                  kind=kind, protocol=protocol, wait_states=0, width_bits=width))

    window(CPU, DMA, DMA_BASE, 0, 16*CHANNELS, [4])
    window(CPU, DMA, DMA_BASE+COMMON, COMMON, 8, [4])
    window(CPU, DECODER, DECODER_BASE, 0, 8, [4])
    window(CPU, GPU, GPU_BASE, 0, 8, [4])
    window(ARM60, RAM, RAM_BASE, 0, 2 << 20, [1, 2, 4])
    window(ARM60, CONTROLS, MOTORS, 16, 4, [4], read=False)
    route(CPU, DECODER, "register_bus", "ps1_mdec_mmio")
    route(CPU, DMA, "register_bus", "ps1_dma_mmio")
    route(CPU, GPU, "register_bus", "ps1_gp0_gp1")
    route(DMA, RAM, "memory_bus", "ps1_dma_blocks")
    route(DMA, DECODER, "register_bus", "ps1_dma_request")
    route(DMA, GPU, "register_bus", "ps1_dma_request")
    route(ARM60, RAM, "memory_bus", "arm60_ps1_ram")
    route(GPU, PVR2, "video_scanout", "rgb888_320x240_opaque", 16)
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
