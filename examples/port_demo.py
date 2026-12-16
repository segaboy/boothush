"""Produce an original sample project, a .bhp and its separate synthetic media."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import shutil

import player
from boothush import BootHush
from port import pack_port

ROOT = Path(__file__).resolve().parents[1]


def demo(bh, output):
    output = Path(output).resolve()
    if any((parent / ".git").exists() for parent in (output, *output.parents)):
        raise ValueError("Choose a fresh demonstration directory outside Git")
    output.mkdir(parents=True, exist_ok=False)
    project = output / "Starship"
    board = project / "board"
    board.mkdir(parents=True)
    base = board / "base.lock.json"
    shutil.copyfile(ROOT / "boards" / "idea0002-full-v17.lock.json", base)
    identity = {"id": "org.example.starboard", "name": "Starboard"}
    report = bh.write_machine(board / "machine.bhm", base, [player.CPU, player.RAM],
                              board_id="player-example", boot_cpu=player.CPU, console=identity,
                              player=dict(cpu=player.CPU, memory=player.RAM,
                                          offset=player.FRAME, port=player.PORT))
    game = project / "game"
    game.mkdir()
    data = player.image()
    media = data[player.FRAME:]
    data[player.FRAME:] = bytes(len(media))
    (game / "ship.bin").write_bytes(data)
    (output / "Starfield.bin").write_bytes(media)
    manifest = dict(
        schema_version="boothush.port.v1", game_id="org.boothush.example.ship", title="Starship",
        version="0.1.0", build=1, board_lock_sha256=report["lock_sha256"],
        images=[dict(target_id=player.RAM, cpu_id=player.CPU, entry_pc=player.ENTRY,
                     path="ship.bin", sha256=sha256(data).hexdigest())],
        media=[dict(label="Starfield.bin", size=len(media), sha256=sha256(media).hexdigest(),
                    imports=[dict(image="ship.bin", source_offset=0, target_offset=player.FRAME,
                                  length=len(media))])])
    (project / "port.json").write_bytes(json.dumps(manifest, sort_keys=True, indent=2).encode("utf-8"))
    pack_port(project, output / "Starship.bhp")
    (output / "README.txt").write_text(
        "BootHush Desktop sample\n\n"
        "Extract this entire directory outside Git. In Build cartridge, choose Open .bhp\n"
        "and select Starship.bhp, or choose Project folder and select Starship.\n"
        "Select Starfield.bin as the original media. Build & verify, then choose Play.\n"
        "Use WASD to move, Space to change the ship's color, and Esc to exit.\n\n"
        "All code and media in this demo come from the original BootHush ship example.\n"
        "The star field is the external media. Only the assembled game contains it.\n",
        encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("boothush")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    demo(BootHush(args.boothush), args.output)
