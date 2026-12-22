#!/usr/bin/env python3
"""Derive the dual ARM raster apertures and local bank routes from immutable v17.

This board shares its ID with the PC Engine video board in boards/. Its files
stay in boards/raster-v18 so both locks keep their published hashes.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

BOARDS = Path(__file__).resolve().parents[1] / "boards"
OUTPUT = BOARDS / "raster-v18"
SOURCE = "idea0002-full-v17"
BOARD = "idea0002-full-v18"
CATALOG = "catalog-v18.json"
BASE, STRIDE = 0x12000000, 0x100
MASTERS = ("3do.cpu_arm60", "snes.addon_st018")
SCU_DEST = "saturn.vdp1_vram_512k"

# Slot order is guest ABI. The banks are existing stores shared with their
# original owners, including the RDP and VI views of the same RDRAM.
SOCKETS = {
    "3do.madam": ("3do.vram_1m", "Unpacked RGB555 cel row into interleaved VRAM"),
    "atari5200.antic": ("atari5200.ram_16k", "Mode E playfield index fetch"),
    "atari5200.gtia": ("atari5200.ram_16k", "Playfield hue and luminance selection"),
    "atari7800.maria": ("atari7800.sram_4k", "160A direct graphics with line RAM transparency"),
    "colecovision.vdp_tms9928a": ("colecovision.vram_16k", "Graphics II pattern and color row"),
    "gameboy.ppu_dmg": ("gameboy.vram_8k", "Two-plane background row with BGP shade lookup"),
    "gamegear.vdp_lcd": ("gamegear.vram_16k", "Mode 4 tile row with optional 12-bit palette"),
    "gbc.ppu_cgb": ("gbc.vram_16k", "Banked tile row with flip and palette attributes"),
    "intellivision.stic_8900": ("intellivision.gram_512b", "GRAM card foreground and background"),
    "jaguar.tom_asic": ("jaguar.dram_2m", "16-bit blitter logical function on two phrases"),
    "lynx.suzy_blitter": ("lynx.dram_64k", "Literal four-bit sprite row with pen mapping"),
    "n64.rdp": ("n64.rdram_4m", "16-bit or 32-bit fill cycle in RDRAM"),
    "n64.vi": ("n64.rdram_4m", "RGB scanout samples from RDRAM"),
    "neogeo.lspc2_video": ("neogeo.vram_68k", "FIX character row from staged pattern data"),
    "nes.ppu_2c02": ("nes.vram_2k", "Background pattern row and attribute quadrant lookup"),
    "ngpc.k2ge_video": ("ngpc.vram_16k", "Packed scroll plane character row"),
    "odyssey2.vdc_8244": ("odyssey2.ram_ext_128b", "Single sprite row from staged shape data"),
    "pce.vce_huc6260": ("pce.vram_64k", "Nine-bit color palette lookup"),
    "pce.vdc_huc6270": ("pce.vram_64k", "Four-plane background tile row"),
    "saturn.scu": ("saturn.work_ram_high_1m", "Bounded direct DMA from high work RAM to VDP1 VRAM"),
    "segacd.asic_315_5548": ("segacd.word_ram_256k", "Affine stamp samples in Word RAM"),
    "sms.vdp_315_5124": ("sms.vram_16k", "Mode 4 tile row with optional six-bit palette"),
    "snes.ppu1_5c77": ("snes.vram_64k", "Planar background tile row"),
    "snes.ppu2_5c78": ("snes.vram_64k", "Palette and five-bit component color math"),
    "wsc.sphinx_video": ("wsc.sram_64k", "Packed or planar four-bit tile row"),
}
BACKENDS = {name: "raster_" + name.replace(".", "_") for name in SOCKETS}


def digest(value):
    canonical = json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
    return hashlib.sha256(canonical.encode()).hexdigest()


def build():
    sel = json.loads((BOARDS / f"{SOURCE}.selection.json").read_bytes())
    old = json.loads((BOARDS / f"{SOURCE}.lock.json").read_bytes())
    catalog = json.loads((BOARDS / "catalog-v17.json").read_bytes())
    key = old.pop("lock_sha256")
    if (key != "ccd62e0b46571c147eb3a003a2752845d5a98f9e26393ccba72623d0a9082c54"
            or digest(old) != key or digest(catalog) != old["catalog_sha256"]
            or digest(sel) != "12fe8a49375be312c4416dbd471b6ef334cbd2ca4e8dea1d0fc96fd773c87675"):
        raise ValueError("Expected the immutable v17 lock, catalog and selection")
    missing = sorted(i["instance_id"] for i in old["instances"] if i["backend_kind"] == "unimplemented")
    if list(SOCKETS) != missing:
        raise ValueError("Raster socket order differs from the v18 ABI")

    catalog["catalog_version"] = "18.0"
    entries = {i["instance_id"]: i for d in catalog["donors"] for i in d["instances"]}
    sel.update(board_id=BOARD, catalog_path=CATALOG,
               description="IDEA-0002 v18 dual ARM raster, palette and DMA command windows")
    sel["guest_abi"].update(version=18, raster_base=BASE, raster_stride=STRIDE)

    def wire(source, target, kind, protocol):
        sel["routes"].append(dict(
            route_id=f"route.v18.{source}.{target}", from_id=source, to_id=target,
            kind=kind, protocol=protocol, wait_states=0, width_bits=32))

    for slot, (device, (bank, operation)) in enumerate(SOCKETS.items()):
        part = entries[device]
        part.update(backend_kind=BACKENDS[device], fidelity_notes=(
            f"{operation}. Partial synchronous model via the custom ARM command bridge. "
            "Native register timing and full console operation are outside this model."))
        for target in ([bank, SCU_DEST] if device == "saturn.scu" else [bank]):
            if entries[target]["backend_kind"] != "memory_bank":
                raise ValueError(f"Expected writable local bank {target}")
            if target not in part["requires"]:
                part["requires"].append(target)
            wire(device, target, "memory_bus", "raster_local")
        for master in MASTERS:
            sel["address_maps"].append(dict(
                master_id=master, target_id=device, base=BASE + STRIDE * slot, size=STRIDE,
                target_offset=0, allowed_widths=[4], wait_states=0, read=True, write=True, exec=False))
            wire(master, device, "register_bus", "raster_le32")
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
    parser.add_argument("--out-dir", type=Path, default=OUTPUT)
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
