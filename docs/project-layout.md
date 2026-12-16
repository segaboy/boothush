# BootHush game repository v1

One game has one independent Git repository. Its **root `game.json`**
identifies it to Desktop. A developer can rename the repository, move the
checkout or change the title without changing the game's identity.

Starting with a machine from Workshop? Attach the downloaded `.bhm` to
the [project prompt](game-development.md#1-accept-the-workshop-handoff).
For an existing game, [migrate in place](#migrate-an-existing-game).

## Required files

Commit these files on the repository's default branch. Keep their names
and case exact on Windows and Linux.

| Tracked file | What it tells a developer |
| --- | --- |
| `game.json` | Which game this is, what it needs and where its machine and build tool live. |
| `project.lock.json` | Which BootHush revision has been tested and which dependencies to reproduce. |
| `README.md` | How to build and test a clean checkout, supply any original media, find outputs and understand known limits. |
| `AGENTS.md` | Which guide revision to use, which commands to run and which hardware, data and release rules to preserve. |
| `.gitignore` | Which generated files, editor state, secrets and local settings to exclude. |
| File at `machine.path` | The selected machine or the tracked description of a legacy board. New projects use `board/machine.bhm`. |
| File at `build` | The build entry point. New projects use `tools/game.py`. Put arguments and prerequisites in the README. |

Use the [production layout](game-development.md#2-lay-out-the-repository)
for source, board locks, assets, tests, license records, CI and release
documentation. Add these as the game grows. Keep new checkouts under
`Projects/<game>/` and outputs under `Builds/<game_id>/` in the shared
workspace. Neither the workspace nor `Builds/` belongs inside a repository.
Use the shared BootHush SDK and runtime. Keep original media read-only
outside all checkouts, including ignored folders.

## Discovery marker

Desktop checks the signed-in user's own GitHub repositories for a valid
`game.json` at the root of the default branch. A repository name, topic,
nested example or unrelated JSON file cannot opt a game in. Private
repositories require access through the signed-in account. The marker
contains ordinary project metadata and no credentials or local paths.

This example describes a port. For a game that needs no original media,
see [Signal Garden](game-development.md#2-lay-out-the-repository).

```json
{
  "schema_version": "boothush.project.v1",
  "game_id": "org.example.echo",
  "title": "Echo",
  "version": "1.0.0",
  "requires_original_media": true,
  "machine": { "kind": "bhm", "path": "board/machine.bhm" },
  "build": "tools/game.py"
}
```

All seven fields are required. The [JSON Schema](project.schema.json)
describes the marker and exposes the lockfile definition at `#/$defs/lock`.
Use UTF-8 JSON objects with unique keys, each file at most 64 KiB. Projects
can add fields for controls, saves or other game settings. A future
incompatible format needs a new schema version.

- **Identity.** Generate a permanent `game_id` once. Use 1–128 lowercase
  ASCII letters, digits, dots, underscores or hyphens. Start with a letter
  or digit, avoid adjacent dots and never end with a dot. Use the same ID
  in the lockfile, cartridges, ports and saves. Give an independent game
  its own ID, even when two games share a named console.
- **Presentation.** Keep `title` readable and nonblank, at most 128
  characters. Use a three-part numeric `version` such as `0.1.0`. Each
  part has one to nine digits and no leading zeroes except the value zero.
- **Media.** Use a JSON boolean. With `true`, document supported revisions,
  publish only redistributable material and test public builds with synthetic
  fixtures. A [prepared port](ports.md) has its own `port.json`. The flag
  alone cannot prepare a port. Keep every assembled private `.bhc` local.
- **Paths.** Both paths name regular files relative to the project root.
  Use forward slashes, exact spelling and NFC text. Each path allows up
  to 32 components and 240 UTF-8 bytes. Exclude links, drive names, Git
  metadata, absolute paths, `.` or `..` components and reserved Windows names.
  The project field `build` names a file. The separate cartridge and port
  manifests use `build` for a positive integer.

| `machine.kind` | What to put at `machine.path` |
| --- | --- |
| `bhm` | A portable `.bhm` design. Use this for Workshop and any existing game with a machine file. |
| `generator` | A legacy project's tracked machine generator. Record its inputs and expected board identity in the lockfile. |
| `inventory` | A tracked descriptor for a fixed reference board. This can be `project.lock.json` if it identifies the exact inventory and its canonical digest. |

## Lockfile

For a new project awaiting its first engine test, start with this
`project.lock.json`.

```json
{
  "schema_version": "boothush.project-lock.v1",
  "game_id": "org.example.echo",
  "minimum_boothush_revision": null
}
```

Set `minimum_boothush_revision` to the full 40-character lowercase Git ID
of the earliest supported BootHush commit actually tested. Keep the field
present as `null` when unverified and explain what remains in the README.
Record pending changes from a local engine separately in the build report.
Add the exact reproducible build revision, toolchain pins and canonical
board hashes as described in the [hardware contract](game-development.md#3-establish-the-hardware-contract).
Preserve previous pins unless upgrading the dependency deliberately.

## Check a checkout

Run the shared validator from the BootHush source or SDK root. Supply the
game directory as the last argument. These examples assume the normal
source workspace.

```powershell
python -B sdk/project.py check "../Projects/Echo"
```

```sh
python3 -B sdk/project.py check "../Projects/Echo"
```

The check reads project metadata and verifies the required files. It
runs no project code and needs no network, engine or media. Repeat it
on a clean clone to catch files omitted from Git. Run the game's documented
build and tests separately to establish compatibility.

## Migrate an existing game

1. Inspect pending work, the current origin, the game's ID and the last
   tested engine revision. Keep the checkout and its history in place.
2. Add the required fields to existing metadata. Retain authored settings,
   board pins and working commands. Point to the real machine and build
   files. Document any custom tools, missing capabilities or required
   engine patches. Avoid creating empty files just to satisfy a check.
3. Run the check and the documented smoke test. Review the tracked files
   and outgoing history for originals, derived data, saves and credentials.
   Adding an ignore rule leaves previously committed files in history.
4. Keep local development local until publication is requested. For a new
   remote choose the owner, name and public or private visibility explicitly.
   Review the destination and commits before pushing. Merge the marker
   into the default branch if using a feature branch.
5. In Desktop, sign in and find the game in Projects. Select its repository
   to clone or open the checkout. Use Git to commit selected changes and
   **Review push** before sending them. Signing in, finding a repository and
   cloning it never publish changes or run its build.
