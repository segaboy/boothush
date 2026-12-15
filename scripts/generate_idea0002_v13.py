#!/usr/bin/env python3
"""Derive v13 halted RSP and Jaguar GPU workers from the immutable v12 board."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from generate_idea0002_lock_artifacts import ROOT, generate

BOARDS = ROOT / "boards"
SOURCE = "idea0002-full-v12"
BOARD = "idea0002-full-v13"
CATALOG = "catalog-v13.json"
RSP, VR4300 = "n64.rsp", "n64.cpu_vr4300"
GPU, M68K = "jaguar.tom_gpu", "jaguar.cpu_m68000"


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_text(encoding="utf-8"))
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_text(encoding="utf-8"))
    if (sel["catalog_path"] != "catalog-v12.json" or sel["guest_abi"]["version"] != 12 or
            old["lock_sha256"] != "d92063f878f9091225a2ced97f51fbc2dfaeda1e054fb9c59bf8cb9ddb6aa361"):
        raise ValueError("Expected the immutable v12 board and catalog")
    catalog = json.loads((BOARDS / sel["catalog_path"]).read_text(encoding="utf-8"))
    catalog["catalog_version"] = "13.0"
    entries = {i["instance_id"]: i for d in catalog["donors"] for i in d["instances"]}
    entries[RSP].update(
        backend_kind="n64_rsp_scalar", toolchain_contract="boothush-asmrsp-v1", reset_vector_address=0,
        fidelity_notes="Halted at reset. Scalar instruction subset with separate 4 KiB IMEM and DMEM. "
                       "SP_STATUS release by VR4300. No vector unit, SP DMA or RDP implementation.")
    entries[GPU].update(
        backend_kind="jaguar_gpu", toolchain_contract="boothush-asmjaguar-v1", reset_vector_address=0xF03000,
        fidelity_notes="Halted at reset. Big-endian Jaguar GPU instruction subset in 4 KiB local RAM. "
                       "68000 controls the GPU through the register aperture. Other TOM units remain unsupported.")
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v13 RSP scalar and Jaguar GPU local execution with producer control")
    sel["guest_abi"].update(version=13, rsp_imem_base=0, rsp_dmem_base=0x1000,
                            vr4300_sp_dmem=0x04000000, vr4300_sp_status=0x04040010,
                            jaguar_gpu_ram_base=0xF03000, jaguar_gpu_regs=0xF02100,
                            coprocessor_exchange_offset=0xF00)

    def connect(master, target, base, size, protocol, widths, execute=False, write=True):
        sel["address_maps"].append({
            "master_id": master, "target_id": target, "base": base, "size": size,
            "target_offset": 0, "allowed_widths": widths, "wait_states": 0,
            "read": True, "write": write, "exec": execute,
        })
        sel["routes"].append(dict(
            route_id=f"route.v13_{protocol}", from_id=master, to_id=target,
            kind="register_bus" if target in (GPU, RSP) else "memory_bus",
            protocol=protocol, wait_states=0, width_bits=16 if master == M68K else 32))

    # RSP fetch and load/store ports occupy separate windows in BootHush's
    # flat bus. Each local address retains its 12-bit offset on the real bank.
    connect(RSP, "n64.rsp_imem_4k", 0, 0x1000, "rsp_fetch", [4], execute=True, write=False)
    connect(RSP, "n64.rsp_dmem_4k", 0x1000, 0x1000, "rsp_data", [1, 2, 4])
    connect(VR4300, "n64.rsp_dmem_4k", 0x04000000, 0x1000, "vr4300_sp_dmem", [1, 2, 4])
    connect(VR4300, RSP, 0x04040010, 4, "vr4300_sp_status", [1, 4])
    connect(GPU, "jaguar.tom_local_ram_4k", 0xF03000, 0x1000, "tom_gpu_local", [1, 2, 4], execute=True)
    connect(M68K, "jaguar.tom_local_ram_4k", 0xF03000, 0x1000, "jaguar_m68k_gpu_ram", [1, 2, 4])
    connect(M68K, GPU, 0xF02100, 0x20, "jaguar_gpu_control", [2, 4])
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
