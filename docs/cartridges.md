# BootHush Cartridge SDK

Build one game file and use it for unattended checks, a native host or
an explicitly requested play session. A `.bhc` contains a portable
[virtual machine](machines.md), its exact wiring and all guest programs.
The Python SDK owns the ZIP. The existing BootHush CLI and C library own
the machine and execute the guest.

For projects that need original media, see [prepared ports](ports.md).
Publish the redistributable `.bhp` and assemble the private `.bhc` in
`BootHush/Builds/` outside Git. Keep games in separate repositories
under `BootHush/Projects/`. They share the SDK in `BootHush/App/sdk/`.

## Try a named console

From a checkout use the CLI from your build. In an extracted Windows SDK,
use `bin/boothush.exe`. Pick a new output directory for each build.

```powershell
$bh = 'out/windows/boothush.exe'
python -B examples/starboard.py $bh out/starboard
python -B sdk/cartridge.py --boothush $bh verify out/starboard/ship.bhc
python -B sdk/cartridge.py --boothush $bh run out/starboard/ship.bhc --ticks 1000000 --until-us 650000 --input out/starboard/buttons.json --inspect-bank dreamcast.main_ram_16m:16:1
```

On Linux use `bin/boothush` in an extracted SDK. For a source build run
`make -f Makefile.linux BOOTHUSH_GUEST_ONLY=ON all board-api` first.

```sh
export BOOTHUSH_EXE=out/linux/boothush
python3 -B examples/starboard.py "$BOOTHUSH_EXE" out/starboard
python3 -B sdk/cartridge.py verify out/starboard/ship.bhc
python3 -B sdk/cartridge.py run out/starboard/ship.bhc --ticks 1000000 --until-us 650000 --input out/starboard/buttons.json --inspect-bank dreamcast.main_ram_16m:16:1
```

Starboard is a virtual console with an Atari 7800 CPU and Dreamcast RAM.
Starship is its first game. The example deletes its loose programs before
testing the cartridge. The guest moves from column 8 to 15 with Right held.
Expect `0f` in RAM, seven frame publications, 14 controller register reads
and a final `run/frame.ppm`. A run stops at a budget. Assert a guest result
as well as the stop reason.

For an explicit Windows playtest run
`python -B sdk/cartridge.py --boothush out/windows/boothush.exe play out/starboard/ship.bhc`.
Add `--gamepad` for controller input. Only `play` requests a window.
The current Linux native CLI has no equivalent window. Embedders on
either system can present frames through the [board API](board-api.md).

## Build your own cartridge

Use Python 3.9+ and a matching BootHush executable and board library.
Keep the Python modules in `sdk/` together. For CMake installs they
live in `share/boothush/`. The SDK looks for `boothush_board.dll` or
`libboothush_board.so` next to the executable or in the sibling `lib/`
directory. Set `BOOTHUSH_BOARD_LIBRARY` explicitly for a separate build.
Use trusted binaries of the same architecture as Python.

Point your game build at the [machine SDK](machine-sdk.md). Compile guest
code and bind it using `write_images`. Stage payloads beside or under
`images.json` with portable relative names. This example assumes the
project's files already exist and `sdk/` is on the Python search path.
The relative `out/` and `dist/` examples are for public game data.
For Desktop projects resolve both beneath the assigned external build directory.

```python
import json
import os
from pathlib import Path
from boothush import BootHush

bh = BootHush(os.environ["BOOTHUSH_EXE"])
game = json.loads(Path("game.json").read_text(encoding="utf-8"))
lock = bh.validate("board/board.lock.json")["lock_sha256"]
output = Path("dist/starship-0.1.0-dev.42.bhc")
output.parent.mkdir(parents=True, exist_ok=True)
info = bh.pack_cartridge(
    output, "board/machine.bhm", "out/game/images.json",
    game_id=game["game_id"], title=game["title"], version=game["version"],
    build=42, channel="dev", expected_lock_sha256=lock,
    extras={"art/cover.png": "art/cover.png", "console/logo.png": "art/system.png"})
print(info["sha256"], info["manifest"].get("console"))
```

The corresponding SDK command takes the same three identity fields from
`game.json`. Provide `--expect-lock` with the reviewed canonical digest to
catch unintended wiring changes. Repeat `--extra` or `--require` as needed.

```sh
python3 sdk/cartridge.py pack dist/starship-0.1.0-dev.42.bhc --machine board/machine.bhm --images out/game/images.json --game game.json --build 42 --expect-lock "$LOCK_SHA" --extra art/cover.png=art/cover.png --extra console/logo.png=art/system.png
```

- `pack_cartridge` takes trusted local sources. By default it follows the
  machine's base reference. For a downloaded design, supply a verified
  local `base=` or `--base`. A conflicting pin fails. Only the copy inside
  the cartridge gets a new relative reference to the enclosed base.
- `verify_cartridge(path)` re-resolves the portable design, compares it to
  the shipped lock, checks file and board hashes and uses `bh_board_open`
  to exercise the real loader through reset without running instructions.
  Both pack and verify return `manifest`, whole-file `sha256` and canonical
  `lock_sha256`. Packing validates the closed file before publishing to a
  fresh destination. Use a hard-link-capable filesystem on Linux.
- `run_cartridge(path, ticks=..., timeout_ms=...)` accepts the same options
  as `BootHush.run`. `play_cartridge(path, gamepad=False)` explicitly requests
  a native play window on supported hosts. Both use the frozen lock offline.
  Pass `save_file=` or `--save-file` to keep the memory that the game's image
  manifest declares as [its save](media-drive.md#image-manifest).
  The SDK command line prints JSON. Treat a nonzero exit as failure.
- `open_cartridge(path)` yields a context with `root`, `board`, `images`,
  `manifest` and both digests. Use `cart.board` and `cart.images` as UTF-8
  path arguments to `bh_board_open` in your own host. Keep the context
  open until the host closes. The files disappear on exit. This is the
  bridge for a C host while the container itself is Python-managed.
- Handle `ValueError` for invalid packages, `BoardError` for CLI diagnostics,
  `OSError` for filesystem and library errors and `subprocess.TimeoutExpired`
  for timeouts. Build success alone does not establish playability. Run
  game-specific assertions before updating a last-passing pointer.

## Console identity and artwork

A designer can put the following top-level property into the `.bhm`.
Keep the ID across renames and across games built for this console.

```json
{
  "console": {"id": "org.example.starboard", "name": "Starboard"}
}
```

The same object works as `console=` on `write_machine`. An older unnamed
design may instead supply the inner object with `pack_cartridge(console=...)`
or `--console console.json`. Conflicting identities fail. A new display
name changes the package digest while preserving the board hash and game
identity. A display name is never a path. Artwork is optional and supplied
explicitly. The SDK transports the files without decoding or generating them.

| Slot | Meaning |
| --- | --- |
| `console/cover.png`, `console/icon.png`, `console/logo.png` | Shared console packaging, library icon and wordmark. Requires a named console. |
| `console/banner.png`, `console/background.png` | Console header and full-screen backdrop. |
| `art/cover.png`, `art/icon.png`, `art/banner.png`, `art/background.png` | The individual game's artwork. |
| `controls.json`, `licenses/`, `tests/*.json`, `game/assets/` | Control labels, notices, replay data and game resources. Extra files are passive data. |

## Format and trust boundary

See the [v1 layout](cartridge-proposal.md#what-ships) and
[production workflow](game-development.md). The writer uses stored ZIP
entries with fixed dates, permissions and order. Readers also accept Deflate
and ZIP64. The root `cartridge.json` lists uncompressed member digests.
The SDK derives device requirements from image bindings and checks extra
`device:<instance_id>` requirements against supported instances. Unknown
required capabilities are rejected. The lock is the playback authority.
Build verification additionally checks the source design against its base.

Use trusted projects and cartridges. SHA-256 detects changes against a
known digest. Anyone can rewrite a manifest. The SDK supplies neither
publisher authentication nor a sandbox for third-party guest code.
Unpacking uses a temporary directory, with limits of 4,096 regular files,
4 GiB per file, 8 GiB expanded total, 8 MiB per metadata document and
8 MiB for the ZIP directory. Allow local space for the expanded contents.
Names are relative NFC UTF-8 with slash separators, at most 240 bytes and
32 components. Links, traversal, conflicting case, device names, duplicate
keys and undeclared members are rejected. Keep saves outside the package.
