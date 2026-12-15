#!/usr/bin/env python3
"""Derive the v8 ARM60 play interface from the immutable v7 board."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
BOARD = "idea0002-full-v8"
SOURCE = "idea0002-full-v7"
CATALOG = "catalog-v6.json"
ARM = "3do.cpu_arm60"
M68K = "genesis.cpu_m68000"
CONTROLS = "board.play_controls"


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != CATALOG or sel["guest_abi"]["version"] != 7 or
            old["lock_sha256"] != "62768bfca2d17bb9a0e51f3a713b553d995a5b5369d8ad778796b0eeaf911ddf"):
        raise ValueError("Expected the v7 board and its existing catalog")
    sel.update(board_id=BOARD,
               description="IDEA-0002 v8 shared play controls, frame publishing and little-endian ARM60")
    sel["guest_abi"].update(version=8, arm60_vram_base=0x04000000, arm60_play_controls=0x05000000,
                            arm60_timer_us=0x05000004, arm60_frame_publish=0x05000008,
                            arm60_genesis_ram_base=0x06000000, m68k_play_controls=0x4000C0)

    # Replace just the catalog CPU instance. Keep its clock, identity, RAM and
    # toolchain, declaring the changed strap explicitly in this selection.
    arm = next(i for i in old["instances"] if i["instance_id"] == ARM)
    arm.update(endianness="little",
               fidelity_notes="Custom board ARM60 configured little-endian for v8. The v7 donor is big-endian.")
    sel["exclude_instances"].append(ARM)
    sel.setdefault("extra_instances", []).append(arm)
    sel["helpers"].append({
        "instance_id": CONTROLS, "parent_id": "board", "role": "bridge", "is_subfunction": True,
        "backend_kind": "helper_bridge", "model": "Play controls and display publish port", "revision": "v8",
        "clock_hz": arm["clock_hz"], "bus_width_bits": 32, "endianness": "little",
        "timing_model": "bus_clocked", "requires": [ARM, M68K, "dreamcast.vram_8m"],
        "hardware_reference": "Custom board input, timing and frame publication glue",
        "fidelity_notes": ("ARM60 reads a control mask at +0 and guest microseconds at +4. "
                           "A word write at +8 publishes a frame. The 68000 reads mask halves high first."),
    })

    def window(name, target, base, size, widths, *, offset=0, master=ARM, read=True, write=True):
        mapping = {"master_id": master, "target_id": target, "base": base, "size": size,
                   "target_offset": offset, "allowed_widths": widths, "wait_states": 0,
                   "read": read, "write": write, "exec": False}
        route = {"route_id": "route.v8_" + name, "from_id": master, "to_id": target,
                 "kind": "register_bus" if target == CONTROLS else "memory_bus", "protocol": name,
                 "wait_states": 0, "width_bits": max(widths) * 8}
        if master == M68K:
            mapping["via_id"] = route["via_id"] = "board.addr_decoder_m68k"
        sel["address_maps"].append(mapping)
        sel["routes"].append(route)

    window("arm60_shared_vram", "dreamcast.vram_8m", 0x04000000, 8 << 20, [1, 2, 4])
    window("arm60_play_input", CONTROLS, 0x05000000, 8, [4], write=False)
    window("arm60_publish", CONTROLS, 0x05000008, 4, [4], offset=8, read=False)
    window("arm60_shared_ram", "genesis.work_ram_64k", 0x06000000, 65536, [1, 2, 4])
    window("m68k_play_input", CONTROLS, 0x4000C0, 4, [2], master=M68K, write=False)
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
