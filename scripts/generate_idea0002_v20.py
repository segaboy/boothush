#!/usr/bin/env python3
"""Derive the media drive board from the immutable v19 board."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

BOARDS = Path(__file__).resolve().parents[1] / "boards"
SOURCE = "idea0002-full-v19"
BOARD = "idea0002-full-v20"
CATALOG = "catalog-v20.json"
ARM = "3do.cpu_arm60"
DRIVE = "board.media_drive"
BASE = 0x1A000000
# Index is the guest's TARGET register value. Append only.
TARGETS = (
    "3do.dram_2m", "3do.vram_1m", "dreamcast.main_ram_16m", "dreamcast.vram_8m",
    "dreamcast.audio_ram_2m", "ps1.main_ram_2m", "ps1.vram_1m", "ps1.spu_ram_512k",
    "saturn.work_ram_low_1m", "saturn.work_ram_high_1m", "saturn.vdp1_vram_512k",
    "saturn.vdp2_vram_512k", "saturn.addon_ram_cart_4m", "n64.rdram_4m",
    "n64.addon_expansion_rdram_4m", "jaguar.dram_2m",
)


def digest(value):
    canonical = json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(canonical.encode()).hexdigest()


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_bytes())
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_bytes())
    catalog = json.loads((BOARDS / "catalog-v19.json").read_bytes())
    key = old.pop("lock_sha256")
    if (key != "cede2a10eb89029444576d3810c07b36f9e513cb8bd707bdae4d1ea8fed1a7cc"
            or digest(old) != key or digest(catalog) != old["catalog_sha256"]
            or digest(sel) != "b7e1e7e047e0e80ffe6d25be12ce49e05068687c22d5f65e414ec8d22fd5fbf0"):
        raise ValueError("Expected the immutable v19 lock, catalog and selection")

    catalog["catalog_version"] = "20.0"
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v20 media drive with DMA and guest save commits")
    sel["guest_abi"].update(version=20, media_base=BASE, media_sector_bytes=2048, media_seek_ns=8000000,
                            media_sector_ns=250000, media_save_ns=10000000, media_targets=list(TARGETS))
    sel["helpers"].append(dict(
        instance_id=DRIVE, parent_id="board", model="Board media drive", revision="v20",
        role="bridge", backend_kind="media_drive", is_subfunction=False, clock_hz=0,
        bus_width_bits=32, endianness="little", timing_model="bus_clocked", requires=[ARM],
        hardware_reference="Custom board storage. Not a model of any donor's disc controller.",
        fidelity_notes="Read-only 2048-byte sectors with bus-master DMA. An 8 ms seek and 250 us per "
                       "sector come from the board clock. The save command commits the declared battery range."))
    sel["address_maps"].append(dict(
        master_id=ARM, target_id=DRIVE, base=BASE, size=64, target_offset=0,
        allowed_widths=[4], wait_states=0, read=True, write=True, exec=False))
    sel["routes"].append(dict(route_id=f"route.v20.{ARM}.{DRIVE}", from_id=ARM, to_id=DRIVE,
                              kind="register_bus", protocol="media20_mmio", wait_states=0, width_bits=32))
    for target in TARGETS:
        sel["routes"].append(dict(route_id=f"route.v20.{DRIVE}.{target}", from_id=DRIVE, to_id=target,
                                  kind="memory_bus", protocol="media20_dma", wait_states=0, width_bits=32))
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
