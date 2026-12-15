#!/usr/bin/env python3
"""Derive the v9 ST018 polygon routes from the immutable v8 board."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
BOARD = "idea0002-full-v9"
SOURCE = "idea0002-full-v8"
CATALOG = "catalog-v6.json"
WORKER = "snes.addon_st018"


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != CATALOG or sel["guest_abi"]["version"] != 8 or
            old["lock_sha256"] != "e9c56bafb8274e3813445859cd2b8088bee9d8e4788184ceb7477b1bd6aa0a23"):
        raise ValueError("Expected the v8 board and its existing catalog")
    sel.update(board_id=BOARD,
               description="IDEA-0002 v9 ST018 shared geometry, video, scratch RAM and jump input")
    abi = sel["guest_abi"]
    abi.update(version=9, play_jump_mask=512)
    controls = next(h for h in sel["helpers"] if h["instance_id"] == "board.play_controls")
    controls.update(revision="v9", fidelity_notes=controls["fidelity_notes"] +
                    " V9 adds jump at bit 9 of the control mask.")

    # Only the ST018 sees these additional windows. Each route addresses its
    # donor's existing backing store. The worker boots in local ST018 RAM.
    for name, target, base, length in (
        ("st018_dram", "3do.dram_2m", 0x02000000, 2 << 20),
        ("st018_vram", "dreamcast.vram_8m", 0x04000000, 8 << 20),
        ("st018_scratch", "dreamcast.main_ram_16m", 0x06000000, 1 << 20),
    ):
        abi[name + "_base"] = base
        abi[name + "_size"] = length
        sel["address_maps"].append({
            "master_id": WORKER, "target_id": target, "base": base, "size": length,
            "target_offset": 0, "allowed_widths": [1, 2, 4], "wait_states": 0,
            "read": True, "write": True, "exec": False,
        })
        sel["routes"].append({
            "route_id": "route.v9_" + name, "from_id": WORKER, "to_id": target,
            "kind": "memory_bus", "protocol": name, "wait_states": 0, "width_bits": 32,
        })
    return sel


def materialize(exe, directory):
    (directory / CATALOG).write_bytes((BOARDS / CATALOG).read_bytes())
    prefix = directory / BOARD
    selection = prefix.with_suffix(".selection.json")
    selection.write_text(json.dumps(build(), sort_keys=True, indent=2) + "\n",
                         encoding="utf-8", newline="\n")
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
