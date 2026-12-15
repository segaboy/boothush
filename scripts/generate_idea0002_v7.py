#!/usr/bin/env python3
"""Add two sound CPU routes to the v6 selection, using the existing catalog."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
BOARD = "idea0002-full-v7"
MASTER = "genesis.cpu_m68000"
CATALOG = "catalog-v6.json"
WORKERS = (
    ("neogeo", "neogeo.z80_ram_2k", 2048, "neogeo.fm_ym2610", 64, 0x4000B0),
    ("ngpc", "ngpc.z80_ram_4k", 4096, "ngpc.t6w28_psg", 1, 0x4000B4),
)


def build():
    source = BOARDS / "idea0002-full-v6.selection.json"
    selection = json.loads(source.read_text(encoding="utf-8"))
    if selection["catalog_path"] != CATALOG or selection["guest_abi"]["version"] != 6:
        raise ValueError("Expected the v6 board and catalog")
    selection.update(board_id=BOARD,
                     description="IDEA-0002 v7 adds Neo Geo and NGPC Z80 sound workers to the v6 board")
    abi = selection["guest_abi"]
    abi.update(version=7, m68k_score_mailboxes={})

    def window(master, target, base, size, waits, *, execute=False, read=True):
        mapping = {"master_id": master, "target_id": target, "base": base, "size": size,
                   "target_offset": 0, "allowed_widths": [1], "wait_states": waits,
                   "read": read, "write": True, "exec": execute}
        if master == MASTER:
            mapping["via_id"] = "board.addr_decoder_m68k"
        selection["address_maps"].append(mapping)

    for donor, ram, ram_size, audio, audio_size, host in WORKERS:
        cpu = f"{donor}.cpu_z80a"
        bridge = f"board.bridge_m68k_to_{donor}_z80a"
        abi["m68k_score_mailboxes"][audio] = host
        selection["helpers"].append({
            "instance_id": bridge, "parent_id": "board", "role": "bridge", "is_subfunction": False,
            "backend_kind": "helper_mailbox", "model": f"68000 to {cpu} score mailbox", "revision": "v7",
            "clock_hz": 7670454, "bus_width_bits": 8, "endianness": "big", "timing_model": "bus_clocked",
            "requires": [MASTER, cpu], "hardware_reference": "Custom board command and acknowledgement latches",
            "fidelity_notes": (f"68000 byte 0x{host:06X}. Z80 addresses 0x5000 and 0x5001 alias the same "
                               "port. Reads observe the peer's last write. No FIFO or interrupt."),
        })
        window(MASTER, bridge, host, 1, 2)
        window(cpu, ram, 0, ram_size, 0, execute=True)
        window(cpu, bridge, 0x5000, 2, 1)
        window(cpu, audio, 0x6000, audio_size, 0, read=False)
        route = f"route.v7_{donor}_z80a"
        selection["routes"].extend([
            {"route_id": route + "_command", "from_id": MASTER, "to_id": cpu, "via_id": bridge,
             "kind": "byte_lane_mailbox", "protocol": "cmd_ack_1byte", "wait_states": 2, "width_bits": 8},
            {"route_id": route + "_ack", "from_id": cpu, "to_id": MASTER, "via_id": bridge,
             "kind": "byte_lane_mailbox", "protocol": "cmd_ack_1byte", "wait_states": 1, "width_bits": 8},
            {"route_id": route + "_ram", "from_id": cpu, "to_id": ram,
             "kind": "memory_bus", "protocol": "local_sram", "wait_states": 0, "width_bits": 8},
            {"route_id": route + "_audio", "from_id": cpu, "to_id": audio,
             "kind": "register_bus", "protocol": "audio_mmio", "wait_states": 0, "width_bits": 8},
        ])
    return selection


def materialize(exe, directory):
    # Keep the relative catalog reference portable. Use a private copy for
    # resolution and never regenerate or overwrite any v6 files.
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
        # Compare the whole set before writing anything. Git can translate
        # line endings between Linux and Windows checkouts.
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
