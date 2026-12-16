# Build a cartridge from a prepared port

A BootHush Port (`.bhp`) contains precompiled guest programs, a pinned
machine and a description of the original media needed to complete the
game. Supply your original file separately. The result is a private,
self-contained [cartridge](cartridges.md) (`.bhc`).

## Build and test

1. Choose a trusted `.bhp` or a local project folder with `port.json` at
   the root. A source repository without this preparation needs a developer
   build first. You can also select `port.json` directly.
2. Select your original media file where it already lives, outside all Git
   checkouts and outside the project folder. Its file size and SHA-256 must
   match a supported revision. Changing a filename cannot fix a mismatch.
3. Choose a **new** output in an existing directory outside the project
   and Git. For example, keep `Projects/Echo` and `Builds/Echo.bhc` under
   the same workspace. Keep the workspace itself outside a Git checkout.
4. Test the resulting cartridge. The assembler verifies it through guest
   reset. A [bounded replay](cartridges.md#try-a-named-console) or explicit
   playtest checks actual behavior.

No media library, source compiler or project-specific installer is needed.
The assembler opens original media read-only. It processes the selected
file locally and uses temporary staging under the output directory. It does
not record the selected path, alter the source project or retain a media
cache. A failed build leaves the last passing cartridge alone. A successful
cartridge has `private_media: true` in its manifest. This flag is a warning.
The file itself contains the imported bytes. Keep it private.

### Command line

From an extracted Windows SDK with a prepared project at `Projects/Echo`,
external original media at `D:\Media\echo.dat` and an existing `Builds`
directory, run the following.

```powershell
$env:BOOTHUSH_EXE = (Resolve-Path bin/boothush.exe).Path
python -B sdk/port.py inspect Projects/Echo
python -B sdk/port.py build Projects/Echo D:\Media\echo.dat Builds/Echo.bhc
python -B sdk/cartridge.py verify Builds/Echo.bhc
```

On Linux the same commands work with `python3` and `bin/boothush`. This
example uses a `.bhp` directly.

```sh
export BOOTHUSH_EXE="$PWD/bin/boothush"
python3 -B sdk/port.py inspect Echo.bhp
python3 -B sdk/port.py build Echo.bhp "$HOME/Media/echo.dat" Builds/Echo.bhc
python3 -B sdk/cartridge.py verify Builds/Echo.bhc
```

## Prepare a project for other people

The developer compiles their own guest code ahead of time, reserving
zero-filled slots for the private bytes. Keep the original files, working
copies, generated private content and private outputs **outside Git**.
For this workflow that rule replaces any project layout using an ignored
media folder under a checkout.

| Public input | Purpose |
| --- | --- |
| `port.json` | One `boothush.port.v1` manifest with game metadata, expected wiring, guest templates and supported revisions. |
| `board/machine.bhm` | Editable [machine definition](machines.md). Set `base` to `base.lock.json` and pin its `base_sha256`. |
| `board/base.lock.json` | The exact inventory for resolving this design. |
| `game/*.bin` | Redistributable guest templates with empty slots. Subdirectories are allowed. |
| Optional `extras` | Explicit table of archive paths and SHA-256 values for game or console artwork, `controls.json` and text notices in `licenses/`. |

Distribute the prepared folder as a separate export, or use the SDK to
create the public archive from the declared inputs alone. Do not commit
generated guest binaries to the BootHush source repository.

```sh
python3 -B sdk/port.py pack Projects/Echo Builds/Echo.bhp
```

The packer needs no original media. Unlisted files in a checkout are
ignored. Extra files in a closed `.bhp` are rejected. As with cartridges,
choose a fresh destination. On Linux use a filesystem with hard-link support.

### Working example

The [synthetic Echo tests](../tests/test_port.py) use an original 6502
program. This example uses the first of two supported revisions.

```json
{
  "schema_version": "boothush.port.v1",
  "game_id": "org.example.echo",
  "title": "Echo",
  "version": "1.0.0",
  "build": 2,
  "board_lock_sha256": "8c3aaaa3efe73971019076591bafadbe70c0e2186ac3dcc9855e1c4ee755ad48",
  "images": [{
    "path": "guest.bin",
    "sha256": "2b1a68abb88e5b510b666618472415ae667847d8eb3aa10b0a36e2e4b86f2c16",
    "target_id": "dreamcast.main_ram_16m",
    "cpu_id": "atari7800.cpu_6502c",
    "offset": 512,
    "entry_pc": 512
  }],
  "media": [{
    "label": "Revision A",
    "size": 10,
    "sha256": "2b5d7f6b58a0f1d282d0f989dbda02a18ad96deb207b91fa1139e2ccd06a5980",
    "imports": [{
      "image": "guest.bin",
      "source_offset": 6,
      "target_offset": 16,
      "length": 4
    }]
  }]
}
```

The public `game/guest.bin` contains `ad 10 02 8d 21 03 4c 06 02` followed
by eleven zero bytes. The synthetic ten-byte input contains
`64 65 6d 6f 2d 41 db ce a5 ff`. The recipe copies the last four bytes to
offset 16 in the staged template. With the image loaded at 512, the guest
reads the first imported byte from address `$0210` and writes `db` to
`$0321`. The second test revision produces `18` at that address.

### Contract and limits

- Game ID, version, positive build number and optional `channel` (`dev`
  by default or `release`) follow the cartridge rules. The optional console
  identity comes from the machine. The port pins the resolved board's
  canonical `lock_sha256`, independently of the inventory pin.
- Use the SDK's guest image descriptors, including SHA-256 of the **public**
  template. Paths in `images` and `imports` are relative to `game/`.
  Use zero-based byte offsets within files. A guest load offset is separate.
  Each media revision specifies the exact original size and whole-file
  SHA-256. Only one revision is selected per build.
- Limit revisions to 32, imports per revision and image descriptors to 1,024
  each, and original size to 64 GiB. Templates are limited to 256 MiB each
  and 512 MiB combined. Each copy must fit its input and existing target.
  Target ranges in one revision cannot overlap. Distinct reserved slots
  across all revisions may total up to 512 MiB. The cartridge ZIP limits
  also apply. Use regular files without links and portable slash paths.
- V1 supports exact byte copies. There is no scripting language, asset
  decoder, patch runner, compiler or remote fetch. Unsupported projects
  require preparation by their developers. Use trusted code and prepared
  ports. Hash checks and empty slots cannot establish authorship, prove
  redistribution rights or detect every form of derived content.
- In Python, `inspect_port(source)` checks the package and returns the
  manifest. `pack_port(folder, destination)` returns that manifest after
  creating the archive. `build_port(bh, source, media, destination)` takes
  a [BootHush SDK instance](machine-sdk.md) and returns the final cartridge
  manifest, its SHA-256 and the resolved lock hash. Build checks the native
  runtime and resolved hardware. Inspection and packing check data only.
