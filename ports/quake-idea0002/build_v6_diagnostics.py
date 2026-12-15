"""Build or run the original IDEA-0002 v6 cartridge and audio diagnostic.

The 68000 copies values through the mapped hardware. Two independent audio
workers run concurrently. BootHush generates every observation and WAV file.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

from guest_asm import Asm68k
from v6_audio import add_audio_workers


ROOT = Path(__file__).resolve().parents[2]
LOCK = ROOT / "boards" / "idea0002-full-v6.lock.json"
WORK = "genesis.work_ram_64k"
TILT = "board.mbc7_tilt_input"
PRG = "nes.mmc3_prg_rom_256k"
MMC_RAM = "nes.mmc3_prg_ram_8k"
OBC_RAM = "snes.obc1_ram_8k"
TICKS = 300000


def ram_windows(lock):
    """Resolve all direct 68000 expansion RAM windows in address order."""
    windows = sorted((w for w in lock["address_maps"]
                      if w["master_id"] == "genesis.cpu_m68000" and 0x500000 <= w["base"] < 0xC00000),
                     key=lambda w: w["base"])
    banks = {i["instance_id"]: i for i in lock["instances"]}
    if not windows or len({w["target_id"] for w in windows}) != len(windows):
        raise ValueError("expected distinct expansion memories")
    for w in windows:
        bank = banks[w["target_id"]]
        if (bank["backend_kind"] != "memory_bank" or not w["read"] or not w["write"]
                or 1 not in w["allowed_widths"] or w.get("alias_mask") or w.get("bank_count")
                or w.get("target_offset", 0) or w["size"] != bank["usable_bytes"]
                or w["size"] < 2 or w["base"] + w["size"] > 0xC00000):
            raise ValueError(f"expected full direct byte access to {w['target_id']}")
    return windows


def _program(lock):
    windows = ram_windows(lock)
    base = {w["target_id"]: w["base"] for w in lock["address_maps"]
            if w["master_id"] == "genesis.cpu_m68000"}
    work = base[WORK]
    mmc = base["nes.addon_mmc3"]
    mbc = base["gameboy.addon_mbc7"]
    obc = base["snes.addon_obc1"]
    dsp = base["snes.addon_dsp2"]
    rtc = base["snes.addon_srtc"]
    asm = Asm68k()
    asm.reset_vectors(work + 0xFFFC, "start")
    asm.label("start")

    # Latch a synthetic tilt reading. Its low five bits select an 8 KiB PRG
    # page using MMC3 register 6. Store the observable intermediate values.
    for offset, value in ((0, 0x0A), (0x4000, 0x40), (0xA000, 0x55), (0xA010, 0xAA)):
        asm.move_b_imm_abs(value, mbc + offset)
    asm.move_b_abs_dn(mbc + 0xA020, 0)
    asm.move_b_dn_abs(0, work)
    asm.move_b_imm_abs(6, mmc + 0x8000)
    asm.move_b_dn_abs(0, mmc + 0x8001)
    asm.move_b_abs_dn(mmc + 0x8000, 0)
    asm.move_b_dn_abs(0, work + 1)

    # Store the PRG page tag through OBC1's indexed port. Read the direct
    # SRAM alias and use DSP-2 command 6 to reverse a two-pixel row.
    asm.move_b_imm_abs(1, obc + 0x1FF5)
    asm.move_b_imm_abs(7, obc + 0x1FF6)
    asm.move_b_dn_abs(0, obc + 0x1FF0)
    asm.move_b_abs_dn(obc + 0x181C, 0)
    asm.move_b_dn_abs(0, work + 2)
    for value in (15, 6, 1):
        asm.move_b_imm_abs(value, dsp)
    asm.move_b_dn_abs(0, dsp)
    asm.move_b_abs_dn(dsp, 0)
    asm.move_b_dn_abs(0, work + 3)

    # The two supported tilt vectors yield 2 or 5 seconds on 2001-01-01.
    # Collect the marker and all thirteen date, time and weekday digits.
    for value in (14, 4, 13, 14, 0):
        asm.move_b_imm_abs(value, rtc + 1)
    asm.move_b_dn_abs(0, rtc + 1)
    for value in (0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 10, 13):
        asm.move_b_imm_abs(value, rtc + 1)
    for i in range(14):
        asm.move_b_abs_dn(rtc, 0)
        asm.move_b_dn_abs(0, work + 4 + i)

    # Compute first + 1 modulo 256 in each independent aperture. Send
    # each last-byte readback through MMC3 PRG RAM so it also appears
    # in the cartridge trace, then collect the replies in 68000 work RAM.
    asm.move_b_imm_abs(0x80, mmc + 0xA001)
    for i, window in enumerate(windows):
        first = window["base"]
        last = first + window["size"] - 1
        asm.move_b_abs_dn(first, 0)
        asm.addq_l(1, 0)
        asm.move_b_dn_abs(0, last)
        asm.move_b_abs_dn(last, 0)
        asm.move_b_dn_abs(0, mmc + 0x6000 + i)
    for i in range(len(windows)):
        asm.move_b_abs_dn(mmc + 0x6000 + i, 0)
        asm.move_b_dn_abs(0, work + 0x100 + i)
    asm.move_l_imm_abs(0x56364F4B, work + 18)  # V6OK
    asm.label("done")
    asm.bcc("bra", "done")
    return asm.link()


def build_v6_diagnostics(out_dir):
    """Create a fresh directory containing only synthetic guests and their manifest."""
    lock = json.loads(LOCK.read_text(encoding="utf-8"))
    code = _program(lock)
    # Tag each 8 KiB bank with its index in reversed nibble order.
    prg = b"".join(bytes([((i & 15) << 4) | (i >> 4)]) * 8192 for i in range(32))
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=False)
    image = {"schema_version": "boothush.guest_images.v1", "board_id": lock["board_id"],
             "board_lock_sha256": lock["lock_sha256"], "images": []}
    for target, name, data in (("genesis.boot_rom_128k", "m68k_v6.bin", code),
                               (PRG, "mmc3_tags_v6.bin", prg)):
        with (out_dir / name).open("xb") as stream:
            stream.write(data)
        image["images"].append({"target_id": target, "path": name, "offset": 0})
    add_audio_workers(image, out_dir)
    for segment in image["images"]:
        segment["sha256"] = hashlib.sha256((out_dir / segment["path"]).read_bytes()).hexdigest()
    manifest = out_dir / "v6.images.json"
    with manifest.open("x", encoding="utf-8") as stream:
        json.dump(image, stream, indent=2)
        stream.write("\n")
    return manifest


def diagnostic_args(manifest, evidence, *, change_bank=None, alternate_tilt=False, mute=None):
    """Build a bounded BootHush invocation with an optional single-bank intervention."""
    windows = ram_windows(json.loads(LOCK.read_text(encoding="utf-8")))
    if change_bank is not None and change_bank not in {w["target_id"] for w in windows}:
        raise ValueError(f"unknown expansion memory {change_bank}")
    args = ["--machine", "custom", "--board", LOCK, "--images", manifest,
            "--ticks", TICKS, "--timeout-ms", 10000, "--evidence", evidence,
            "--overlay", f"{TILT}:0:{'e5' if alternate_tilt else 'e2'}81d081",
            "--inspect-bank", f"{WORK}:0:22", "--inspect-bank", f"{WORK}:256:{len(windows)}",
            "--inspect-bank", f"{OBC_RAM}:0x181c:1", "--inspect-bank", f"{MMC_RAM}:0:{len(windows)}"]
    for i, window in enumerate(windows):
        bank = window["target_id"]
        seed = (0xFF - 7 * i) & 255
        if bank == change_bank:
            seed ^= 0x40
        args.extend(["--overlay", f"{bank}:0:{seed:02x}", "--inspect-bank", f"{bank}:0:1",
                     "--inspect-bank", f"{bank}:{window['size'] - 1}:1"])
    if mute:
        args.extend(["--mute-audio", mute])
    return args


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--boothush", type=Path)
    parser.add_argument("--evidence", type=Path)
    args = parser.parse_args()
    if bool(args.boothush) != bool(args.evidence):
        parser.error("pass --boothush and --evidence together to run the guest")
    manifest = build_v6_diagnostics(args.out_dir)
    if not args.boothush:
        print(manifest)
        return 0
    run = subprocess.run([str(args.boothush), *map(str, diagnostic_args(manifest, args.evidence))],
                         timeout=30, capture_output=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    sys.stdout.buffer.write(run.stdout)
    sys.stderr.buffer.write(run.stderr)
    return run.returncode


if __name__ == "__main__":
    raise SystemExit(main())
