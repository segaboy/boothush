#!/usr/bin/env python3
"""Derive v12 paired SH-2 shared RAM and the R3000A COP2 interface from v11."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
SOURCE = "idea0002-full-v11"
BOARD = "idea0002-full-v12"
CATALOG = "catalog-v12.json"
GTE = "ps1.gte_cop2"
MIPS = "ps1.cpu_r3000a"
BASE = 0x06000000
PAGE = 0x10000
EXCHANGE = 0x100


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != "catalog-v11.json" or sel["guest_abi"]["version"] != 11 or
            old["lock_sha256"] != "2913bf3d2b8a95f7390cf92f6e307e3b470d4cf2a7ffca25ff7d882a58ca1a6b"):
        raise ValueError("Expected the immutable v11 board and catalog")
    catalog = json.loads((BOARDS / sel["catalog_path"]).read_text(encoding="utf-8"))
    catalog["catalog_version"] = "12.0"
    gte = next(i for d in catalog["donors"] for i in d["instances"] if i["instance_id"] == GTE)
    gte.update(backend_kind="ps1_gte", timing_model="command_driven",
               fidelity_notes="COP2 GPF vector color multiply only with MTC2/MFC2 and CFC2 FLAG, "
                              "synchronous 5-cycle execution, no CP0 status model.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v12 paired SH-2 donor RAM windows and R3000A COP2 GPF")
    sel["guest_abi"].update(
        version=12, sh2_secondary_base=BASE, sh2_secondary_offset=PAGE, sh2_secondary_size=PAGE,
        sh2_master_exchange=BASE + 2*PAGE - EXCHANGE, sh2_secondary_exchange=BASE + PAGE - EXCHANGE,
        sh2_exchange_size=EXCHANGE)
    # Preserve each primary's full existing map. Its firmware uses physical page
    # zero. Each secondary boots from page one of its own donor's physical RAM.
    for donor, ram in (("saturn", "saturn.work_ram_high_1m"), ("sega32x", "sega32x.sdram_256k")):
        sel["address_maps"].append({
            "master_id": donor + ".cpu_sh2_slave", "target_id": ram, "base": BASE, "size": PAGE,
            "target_offset": PAGE, "allowed_widths": [1, 2, 4], "wait_states": 0,
            "read": True, "write": True, "exec": True,
            "notes": "Second 64 KiB page. Last 256 bytes reserved for the big-endian SH-2 exchange.",
        })
        for side in ("master", "slave"):
            sel["routes"].append(dict(
                route_id=f"route.v12_{donor}_sh2_{side}_ram", from_id=f"{donor}.cpu_sh2_{side}",
                to_id=ram, kind="memory_bus", protocol="sh2_shared_ram", wait_states=0, width_bits=32))
    sel["routes"].append(dict(route_id="route.ps1_gte_cop2", from_id=MIPS, to_id=GTE,
                              kind="coprocessor", protocol="mips_cop2", wait_states=0, width_bits=32))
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
