#!/usr/bin/env python3
"""Derive the auxiliary buses and local memory views from the immutable v18 raster board."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

BOARDS = Path(__file__).resolve().parents[1] / "boards"
SOURCES = BOARDS / "raster-v18"
SOURCE = "idea0002-full-v18"
BOARD = "idea0002-full-v19"
CATALOG = "catalog-v19.json"
ARM = "3do.cpu_arm60"
AUX = (
    ("gameboy.addon_mbc3", 0x18000000, 65536, [1]),
    ("gameboy.addon_mbc7", 0x18010000, 65536, [1]),
    ("nes.addon_mmc3", 0x18020000, 65536, [1]),
    ("snes.addon_obc1", 0x18030000, 8192, [1]),
    ("snes.addon_dsp2", 0x18032000, 2, [1]),
    ("snes.addon_srtc", 0x18032010, 2, [1]),
    ("snes.addon_sdd1", 0x18032100, 64, [4]),
    ("genesis.vdp_315_5313", 0x18040000, 16, [2, 4]),
    ("atari2600.tia_co10444", 0x18040100, 128, [1]),
    ("atari2600.riot_6532", 0x18040200, 32, [1]),
    ("atari2600.addon_sara_ram_128b", 0x18040300, 128, [1]),
)
# Index is the ARM telemetry channel. Keep donor order stable.
HISTORIES = (
    "atari2600.cbs_ram_plus_256b",
    "atari2600.starpath_ram_6k",
    "colecovision.adam_ram_64k",
    "genesis.svp_dram_128k",
    "intellivision.ecs_ram_2k",
    "jaguar.jerry_local_ram_8k",
    "n64.addon_expansion_rdram_4m",
    "nes.fds_chr_ram_8k",
    "nes.fds_prg_ram_32k",
    "nes.mmc5_exram_1k",
    "pce.addon_arcade_ram_2m",
    "pce.cd_work_ram_64k",
    "pce.super_system_ram_192k",
    "ps1.pocketstation_sram_2k",
    "ps1.spu_ram_512k",
    "saturn.addon_backup_512k",
    "saturn.addon_ram_cart_1m",
    "saturn.addon_ram_cart_4m",
    "segacd.pcm_ram_64k",
    "snes.bs_psram_512k",
    "snes.bs_sram_32k",
)


def digest(value):
    canonical = json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(canonical.encode()).hexdigest()


def build():
    sel = json.loads((SOURCES / f"{SOURCE}.selection.json").read_bytes())
    old = json.loads((SOURCES / f"{SOURCE}.lock.json").read_bytes())
    catalog = json.loads((SOURCES / "catalog-v18.json").read_bytes())
    key = old.pop("lock_sha256")
    if (key != "3ffda29e6cf10cde6b824031c2abb7d08448b92483a528f7a4ecb7dfd695e8b2"
            or digest(old) != key or digest(catalog) != old["catalog_sha256"]
            or digest(sel) != "ed66e1d57640e553e2e214fc7997c0e8e50a0f59c76e401505aaa4c09cc2f034"):
        raise ValueError("Expected the immutable v18 lock, catalog and selection")

    catalog["catalog_version"] = "19.0"
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v19 cartridge buses, instrument planes and history banks")
    sel["guest_abi"].update(version=19, aux_base=0x18000000, history_base=0x19000000, history_stride=4096)
    entries = {i["instance_id"]: i for i in old["instances"]}
    banks = [(b, 0x19000000 + 4096 * i, 256, [1]) for i, b in enumerate(HISTORIES)]
    for target, base, size, widths in (*AUX, *banks):
        memory = entries[target]["backend_kind"] == "memory_bank"
        sel["address_maps"].append(dict(
            master_id=ARM, target_id=target, base=base, size=size,
            target_offset=0, allowed_widths=widths, wait_states=0, read=True, write=True, exec=False))
        sel["routes"].append(dict(
            route_id=f"route.v19.{ARM}.{target}", from_id=ARM, to_id=target,
            kind="memory_bus" if memory else "register_bus", protocol="aux19_mmio",
            wait_states=0, width_bits=max(widths)*8))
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
