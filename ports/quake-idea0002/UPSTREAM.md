# Quake I Source Port for BootHush IDEA-0002

## Upstream provenance

- **Upstream repository**: https://github.com/id-Software/Quake
- **Pinned commit SHA**: `bf4ac424ce754894ac8f1dae6a3981954bc9852d`
- **License**: GNU General Public License Version 2 (GPL-2.0), per upstream `gnu.txt` and `readme.txt`.
- **Ported upstream functions (first vertical slice)**:
  - `WinQuake/model.c` lines 115–153: `Mod_DecompressVis`
  - `WinQuake/model.c` lines 155–160: `Mod_LeafPVS`
  - `WinQuake/r_main.c` lines 491–519: `R_MarkLeaves`

## V8 Tideworks

The ARM60 guest links the C PVS worker and a GPL v2 fixed-point port in
`tideworks_bsp.c`. The sources below are from the same pinned id Software
revision. Git blob IDs identify the files inspected.

* `WinQuake/world.c` (`e1acfea50ce85949e5f00a3350d90c45520d8e9c`) supplied the
  `SV_HullPointContents` traversal, including its plane tie rule.
* `WinQuake/model.c` (`e3bd9fb3737aa1bcf2ebbdb470b80f59b03a750b`) supplied
  `Mod_PointInLeaf` and the clipnode loading logic. The port bounds all
  arrays and rejects backwards child links.
* `WinQuake/bspfile.h` (`308902632bce3a50a6edf7ce873293b31b74f372`) defines
  BSP29 disk records. The generated level uses positive axial X/Y planes
  with integral distances. It lacks polygon geometry and lighting.
* `WinQuake/pr_edict.c` (`544e01a15acadbe1c3a9fcffd8677f69642378f4`),
  `WinQuake/pr_exec.c` (`4f2aa363e62850676a62c8eeeb2ddf1f903b8f17`) and
  `WinQuake/pr_comp.h` (`b237ed5f21234e8877dd8acdd7c1db91089ff8c0`) supplied
  the program layout, loader and interpreter semantics for `tideworks_vm.c`.
  The port preserves statement-relative jumps, float word copies, integer
  truth tests and three-word returns. Only two direct leaf functions are
  accepted. The custom ABI marker, 64-statement execution budget, operand
  checks and original interaction bytecode are specific to this game.

The grid renderer, entity reader, encounter, board driver, HUD and score are
original. The WAD builder records the local ClasSICK-Assets inputs and their
license. The v8 builder extracts a palette, wall, gate and portrait at build
time and adds original indexed art. Use the resulting package locally.
No rights to distribute a combined binary and art bundle are asserted.

## V9 Tideworks 3D

The dry walking path in `sluice_play_sim.c` adapts the ordering of gravity,
movement and grounded stair assistance from `SV_Physics_Client`,
`SV_AddGravity` and `SV_WalkMove` in id Software's
[`WinQuake/sv_phys.c`](https://github.com/id-Software/Quake/blob/bf4ac424ce754894ac8f1dae6a3981954bc9852d/WinQuake/sv_phys.c)
(blob `e13c0e443dccc8b3843f87b7ba6c472024d29c6d`, GPL v2). The fixed
15 Hz step, dimensions, jump impulse, flat footprint and axial tests are
local decisions. Swept collision, slopes and water physics remain open.

`tideworks_faces.py` and `surface.c` use the BSP29 disk layouts identified
above with original rectangular geometry and external texture sheets.
`st018_render.c` is an original guest rasterizer. No proprietary level,
texture or sound data were used. The [arrangement credits](../../docs/idea0002-music.md)
cover the public-domain Grieg theme and the new instrumentation.

## V10 Tideworks GPU

`st018_gpu.c` and `gpu_hud.c` are original guest implementations. They
consume the v9 level and the existing artwork. The lettering, display
layout, projection, polygon subdivision and GP0 command builders were
written for this board. The [GPU reference](../../docs/idea0002-ps1-gpu.md)
documents hardware research and model limits. No PS1 BIOS or third-party
GPU implementation is used.

## Deliberate deviations from upstream

1. **Per-worker scratch**: Removed the `static byte decompressed[MAX_MAP_LEAFS/8]` shared buffer so multiple workers can decompress PVS rows concurrently without races.
2. **Explicit bounds checking**: Added `in_len`, `out_cap`, `numleafs`, and `max_parent_hops` parameters. Malformed compressed streams (truncated zero-run pair like `05 00`, zero-length run like `00 00`, overlong expansion like `00 05` on a 4-byte row, invalid leaf count, insufficient output capacity, or cyclic BSP parent pointers) return explicit error codes with sentinel guards intact and no partial result published.
3. **Target guest execution**: Because no Windows-native `m68k-unknown-elf-gcc` cross-compiler is present in the local toolchain, `build_sluice_guest.py` assembles a direct, line-mapped 68000 translation of `pvs_worker.c` (`Quake_DecompressVis_Checked`, `Quake_R_MarkLeaves`) alongside the Atari 2600 6507 input/TIA kernel and SNES SPC700/S-DSP sound driver, consuming the exact locked hardware addresses from `boards/idea0002-full-v1.generated.json` and emitting binary images, symbol maps, and disassembly listings.
4. **External game data**: No proprietary Quake PAKs, maps, textures, or sounds are included or fetched. All fixtures and *The Sluice* scene are original test data.
