#!/usr/bin/env python3
"""Add PCE video backends without changing earlier reference locks."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
SOURCE = "idea0002-full-v17"
BOARD = "idea0002-full-v18"
CATALOG = "catalog-v18.json"


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != "catalog-v17.json" or sel["guest_abi"]["version"] != 17 or
            old["lock_sha256"] != "ccd62e0b46571c147eb3a003a2752845d5a98f9e26393ccba72623d0a9082c54"):
        raise ValueError("Expected the immutable v17 board and catalog")
    catalog = json.loads((BOARDS / sel["catalog_path"]).read_text(encoding="utf-8"))
    catalog["catalog_version"] = "18.0"
    entries = {i["instance_id"]: i for d in catalog["donors"] for i in d["instances"]}
    entries["pce.vdc_huc6270"].update(backend_kind="pce_vdc",
        fidelity_notes="BAT background and scroll with 64 KiB VRAM. Byte registers. No PCE sprites or raster timing.")
    entries["pce.vce_huc6260"].update(backend_kind="pce_vce",
        fidelity_notes="512 nine-bit color entries. Frame snapshot, no dot clock timing.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v18 PCE video devices available for custom routing")
    sel["guest_abi"]["version"] = 18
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
