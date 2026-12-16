# BootHush Cartridge (.bhc)

**Design proposal for review · December 16, 2026**

Build once. Test the cartridge headlessly, play it on a Windows or Linux
workstation, then install those same bytes on a BootHush console. Each game
can bring a different machine. The console supplies the emulator.

The [cartridge SDK](cartridges.md) now implements the v1 container through
a Python adapter and the native board runtime. See that guide for working
commands. The Workshop interface, native console and distribution policy
below remain design proposals.

## Decisions to make

| Decision | Recommendation | Reason |
| --- | --- | --- |
| Name | BootHush Cartridge, `.bhc` | Pairs with BootHush Machine, `.bhm`. A cartridge carries both software and hardware. |
| Container | ZIP with stored or Deflate entries and ZIP64 support | Existing tools can inspect it. Large media can remain uncompressed for seeking. |
| Launch | One default launch per cartridge | A player presses Play. Multiple processors can each load their own code in one launch. |
| Compatibility | Freeze the wiring at build time and instantiate it at launch | A new default CPU or memory size cannot silently change a shipped game. |
| Development | One format with `dev` and `release` channels | A development build exercises the same loader and can coexist with the release. |
| Distribution | Allow local unsigned homebrew. Reserve publisher signatures for a distribution channel. | A developer can test a new project offline. Authenticated updates can be added separately. |

## What ships

| Entry | Purpose |
| --- | --- |
| `cartridge.json` | Small UTF-8 manifest at the root. The library can read the title, identity, version, compatibility and optional artwork before launching anything. |
| `board/machine.bhm` | Editable [machine definition](machines.md). Rewrite its base reference to `base.lock.json` inside the archive. Preserve the original project's file. |
| `board/base.lock.json` | Pinned reference inventory for rebuilding v1 machines offline. Include it once. The v17 example costs about 34 KB compressed. |
| `board/board.lock.json` | Self-contained, resolved board. This is what the player instantiates. |
| `game/images.json` | Existing guest image manifest. Binds images to the board's canonical hash, specifies load targets and processor entry points, and can configure the audio mix. |
| `game/…` | Every referenced program, data bank and required asset. Share one binary across multiple instances when appropriate. |
| `console/` | Optional artwork for a named console, shared across games. Keep its identity separate from `game_id` and the hardware hash. |
| Optional | `art/cover.png`, `art/icon.png`, `controls.json` with logical button labels, `licenses/`, and `tests/` for input replays and expected observations. |

Keep the game read-only. Store saves outside it by player profile, stable
game ID and channel, with a separate save-format version. Renaming the
file or installing an update keeps progress. Back up saves before migration.
Keep user settings, device mappings, captures and emulator binaries outside
the cartridge. Include only redistributable media.

### Example manifest

These digests are from the Windows ship experiment below. The capability
names in `requires` illustrate the proposed compatibility check.

```json
{
  "schema_version": "boothush.cartridge.v1",
  "game_id": "org.boothush.example.ship",
  "title": "ship",
  "version": "0.1.0",
  "build": 1,
  "channel": "dev",
  "machine": "board/machine.bhm",
  "lock": "board/board.lock.json",
  "images": "game/images.json",
  "requires": [
    "boothush.board_lock.v1",
    "boothush.guest_images.v1",
    "board.player_io.v1"
  ],
  "sha256": {
    "board/base.lock.json": "c3848760cd04819e3ac61c35953de753b5742fe4194c0e767db3e9141f0c9309",
    "board/board.lock.json": "c3bf9f60bb50f759e4203eb0ccf203066e0b886cb4c1e698ffa1aca1afbf7221",
    "board/machine.bhm": "a13ce7fc18912dd6c83c76ad004e77a531f990cfbb4cd73982827c300f571937",
    "game/images.json": "5a2378e5d7c599f0b91f5218dc94eacb243fb5246055608be1f7d1a7ce974b0b",
    "game/ship.bin": "719ba98186ea086e1ab269ebee5f6cb840b8c20e2d22ff9d5ab221329b7aca58",
    "tests/buttons.json": "380249f6fe51ca911cf24ddfe694cef091cceaadd7254b0d4af42b7bcd031d0c"
  }
}
```

## Compatibility and launch rules

1. **Build.** Pin the catalog and resolver revision. Resolve the machine,
   validate all boot paths and required devices, and bind the images to
   the resulting lock. Recheck the packaged machine against that lock.
   Sort entries and fix timestamps for repeatable builds.
2. **Inspect.** Version the cartridge, machine, runtime capabilities, game
   and saves independently. Generate required capabilities from the lock
   and guest requirements. Reject unknown required features with a precise
   reason. Allow optional metadata to evolve.
3. **Verify.** The manifest lists every other entry by SHA-256 of its
   uncompressed bytes. Separately compare the lock's **canonical** hash to
   `board_lock_sha256` in the image manifest. Check file sizes, count and
   total expansion limits before allocating. Require portable relative
   paths throughout, including nested manifests. Reject traversal, links,
   case collisions, duplicate keys and unlisted files. Do not run host
   scripts, launch commands or plug-ins supplied by a cartridge.
4. **Play.** Validate the lock against installed, versioned backends.
   Instantiate its devices and connections offline through the same core
   used by the CLI, Python SDK and C host. No catalog lookup or automatic
   rewiring at launch. Keep regression cartridges across updates. A frozen
   board describes wiring. Preserving behavior also requires compatible
   device implementations and timing tests.
5. **Update.** Verify the new package before replacing an installation.
   Hashes detect corruption. Require separate publisher verification for
   automatic updates, since anyone can choose a game ID or recompute hashes.

## Board designer and the handoff to a new repository

Publish a versioned snapshot from `--board-catalog` with GitHub Pages.
Offer a **Name your console** field. Generate a stable ID once, preserve
it on rename, and put both values in the machine's `console` object.
Offer an optional art prompt using the name, chosen hardware and the
designer's visual direction. Let users supply or generate a console logo,
cover, icon, banner and background for reuse across multiple games.
Use the [SDK artwork slots](cartridges.md#console-identity-and-artwork).

Start with every chip off. Selecting a system preset adds its normal
CPU set, selects its primary boot CPU and shows the added dependencies.
Manual selection starts with the first eligible CPU as the suggested boot
CPU. Show the chosen boot CPU explicitly whenever there are several.

Offer quantity, private RAM per instance, shared banks, clocks, automatic
wiring and advanced manual routes. Show total memory, unresolved ports
and a separate display selector. Provide **Download .bhm** and **Copy
project prompt**. Include the pinned inventory digest and its immutable
source in the prompt so a fresh checkout can obtain the exact base.

For repeated chips, evolve the [machine format](machines.md) independently.
Separate a model from a named instance. Expand six SH-4s and five LR35902s
into eleven stable identities. Each needs its own execution state, reset
policy, memory mapping and program binding. The designer can suggest wiring,
but must surface conflicts. A Game Gear-sized display preset and the real
Game Gear video chip should have separate choices. Label unsupported designs
clearly and prevent them from being packaged as playable.

A new 486 or PS2 processor would require a tested backend, bus behavior,
reset rules and scheduling. Publish a new catalog revision when ready.
Existing cartridges keep their original devices and routes.

### Workshop prompt

Use the [game repository guide's prompt](game-development.md#1-accept-the-workshop-handoff)
and pin the link to the exact guide revision. The guide owns project
layout, build commands, testing and promotion from development to stable.

Proposed commands are `boothush pack .`, `boothush verify game.bhc`,
`boothush test game.bhc` and `boothush play game.bhc`. Only play opens
a window. The console uses the same loader through the C API.

## Evidence and release criteria

Temporary ZIP experiments on Windows used the existing local BootHush
binary and examples from checkout `85d4fb1`. Each test compared a loose
run to a fresh unpacked copy. The editable machine resolved to the same
board hash. Removing the editable machine and base from the launch path
still allowed playback from the lock. All three incorrect board hashes
were rejected before execution.

| Example | Result after unpacking |
| --- | --- |
| Ship | Seven frames published, 14 controller register reads, every sampled frame matched. |
| Six-processor relay | All five exchanges matched and the final byte was `46` hex, the letter F. |
| NES with Genesis sound | Both audio stems and the final mix matched byte for byte. |

These checks used trusted examples and an external ZIP step. Direct loading,
untrusted package handling, interactive play and Linux parity remain untested
by this experiment. The current SH-4 backend has one slot and the v17
Game Gear VDP lacks an implementation.

For every update, produce Windows and Linux builds from the same commit.
Require identical capability reports and the same cartridge suite on both
before publishing either. Test the same input, observed guest results,
video, audio, save migration, invalid packages and missing capabilities.
Verify equivalent interactive controllers, presentation and audio on both
hosts separately. Today's [Linux limitations](linux-build.md) are part of
the parity work.
