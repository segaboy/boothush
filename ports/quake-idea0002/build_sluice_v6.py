#!/usr/bin/env python3
"""Build Sluice or its standalone score for v6 or v7."""
import argparse
import hashlib
import json
from pathlib import Path

from guest_asm import Asm68k
from score_instruments import DEVICE_IDS, SPC_ARAM, SPC_ARAM_OFFSET, SHARED_SPC_DIR, SHARED_SPC_DIR_OFFSET
from score_instruments import SHARED_SPC_BRR, SHARED_SPC_BRR_OFFSET
from undertow import DURATION_US, STATE, compose, emit_player, score_ports, sluice_music

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "boards/idea0002-full-v6.lock.json"


def build_v6(directory, *, preview=False, wad_path=None, version=6):
    """Build into a new directory so no earlier inputs can be silently replaced."""
    if version not in (6, 7):
        raise ValueError("unsupported board version")
    prefix = f"idea0002-full-v{version}"
    contract = json.loads((BOARD.parent / f"{prefix}.generated.json").read_text(encoding="utf-8"))
    lock = json.loads((BOARD.parent / f"{prefix}.lock.json").read_text(encoding="utf-8"))
    if (lock["lock_sha256"] != contract["board_lock_sha256"] or lock["guest_abi"] != contract["guest_abi"]
            or lock["board_id"] != contract["board_id"] or contract["guest_abi"]["version"] != version):
        raise ValueError("generated contract does not match board")
    directory.mkdir(parents=True, exist_ok=False)
    if preview:
        if wad_path is not None:
            raise ValueError("standalone score has no WAD")
        a = Asm68k()
        a.reset_vectors(0x10fffc, "main")
        a.label("main")
        a.bsr("music_poll")
        # Spend most idle cycles in a bounded arithmetic instruction on the real core.
        # Frequent polling keeps ahead of the 29.3 ms minimum packet spacing.
        a.moveq(20, 5)
        a.label("delay")
        a.move_l_imm_dn(54321, 0)
        a.w(0x80fc, 7, text="DIVU.W #7,D0")
        a.dbra(5, "delay")
        a.bcc("bra", "main")
        emit_player(a, contract["guest_abi"], False)
        (directory / "undertow.rom").write_bytes(a.link())
        manifest = dict(schema_version="boothush.guest_images.v1", board_id=contract["board_id"],
                        board_lock_sha256=contract["board_lock_sha256"],
                        images=[dict(target_id="genesis.boot_rom_128k", path="undertow.rom")])
        samples = [("loop.brr", SPC_ARAM_OFFSET, SPC_ARAM)]
    else:
        from build_sluice_v5_addons import build_all_v5
        base = build_all_v5(directory, wad_path, contract_v6=contract, music=sluice_music)
        manifest = json.loads(base.read_text(encoding="utf-8"))
        samples = [("directory.bin", SHARED_SPC_DIR_OFFSET, SHARED_SPC_DIR),
                   ("loop.brr", SHARED_SPC_BRR_OFFSET, SHARED_SPC_BRR)]
    boot = next(i for i in manifest["images"] if i["target_id"] == "genesis.boot_rom_128k")
    if version == 7:
        from score_z80 import WORKERS, add_z80_workers, configure_genesis
        from score_dsp import configure_dsp
        from score_spc import configure_spc
        if set(contract["guest_abi"]["m68k_score_mailboxes"]) != set(WORKERS):
            raise ValueError("wrong Z80 sound routing")
        mailbox_parts = score_ports(contract["guest_abi"])
        boot["extra_audio_ids"] = [i for i in DEVICE_IDS if i not in mailbox_parts]
        add_z80_workers(manifest, directory)
        configure_genesis(manifest, directory)
        configure_dsp(manifest, directory)
        configure_spc(manifest, directory, contract["guest_abi"])
        samples = []  # The SPC700 program supplies both BRR loops.
    else:
        boot["extra_audio_ids"] = DEVICE_IDS
    # Fixed ensemble balance. Leave room for the live gate sample and CPU-owned
    # voices in the interactive mix. No dynamics tracking or host normalization.
    manifest["mix_q8"] = {
        "master": 1792 if preview else 320,
        "3do.clio_dspp": 218, "n64.ai": 230, "snes.dsp_sdsp": 295 if preview else 200,
        "sega32x.pwm_audio": 180, "ps1.spu": 448, "atari2600.tia_audio": 125,
        "atari7800.tia_audio": 210, "nes.addon_vrc7": 372, "sms.addon_ym2413": 372,
        "genesis.fm_ym2612": 320, "genesis.psg_sn76489": 144, "nes.apu_2a03": 192,
    }
    for filename, offset, payload in samples:
        (directory / filename).write_bytes(payload)
        manifest["images"].append(dict(target_id="snes.aram_64k", path=filename, offset=offset, data_only=True))
    for image in manifest["images"]:
        image["sha256"] = hashlib.sha256((directory / image["path"]).read_bytes()).hexdigest()
    score = dict(title="Undertow", meter="15/16", bpm=128, duration_us=DURATION_US, state_address=STATE,
                 gate_entry_pulse=240, columns=["pulse", "source", "midi", "hold_pulses", "level"], notes=compose())
    (directory / "score.json").write_text(json.dumps(score, indent=2) + "\n", encoding="utf-8")
    output = directory / ("undertow.images.json" if preview else f"sluice_v{version}.images.json")
    output.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--preview", action="store_true")
    parser.add_argument("--version", type=int, choices=(6, 7), default=6)
    parser.add_argument("--wad", type=Path)
    args = parser.parse_args()
    print(build_v6(args.out_dir, preview=args.preview, wad_path=args.wad, version=args.version))
