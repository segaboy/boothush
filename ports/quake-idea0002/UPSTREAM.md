# Quake I Source Port for BootHush IDEA-0002 (`idea0002-full-v1`)

## Upstream provenance

- **Upstream repository**: https://github.com/id-Software/Quake
- **Pinned commit SHA**: `bf4ac424ce754894ac8f1dae6a3981954bc9852d`
- **License**: GNU General Public License Version 2 (GPL-2.0), per upstream `gnu.txt` and `readme.txt`.
- **Ported upstream functions (first vertical slice)**:
  - `WinQuake/model.c` lines 115–153: `Mod_DecompressVis`
  - `WinQuake/model.c` lines 155–160: `Mod_LeafPVS`
  - `WinQuake/r_main.c` lines 491–519: `R_MarkLeaves`

## Deliberate deviations from upstream

1. **Per-worker scratch**: Removed the `static byte decompressed[MAX_MAP_LEAFS/8]` shared buffer so multiple workers can decompress PVS rows concurrently without races.
2. **Explicit bounds checking**: Added `in_len`, `out_cap`, `numleafs`, and `max_parent_hops` parameters. Malformed compressed streams (truncated zero-run pair like `05 00`, zero-length run like `00 00`, overlong expansion like `00 05` on a 4-byte row, invalid leaf count, insufficient output capacity, or cyclic BSP parent pointers) return explicit error codes with sentinel guards intact and no partial result published.
3. **Target guest execution**: Because no Windows-native `m68k-unknown-elf-gcc` cross-compiler is present in the local toolchain, `build_sluice_guest.py` assembles a direct, line-mapped 68000 translation of `pvs_worker.c` (`Quake_DecompressVis_Checked`, `Quake_R_MarkLeaves`) alongside the Atari 2600 6507 input/TIA kernel and SNES SPC700/S-DSP sound driver, consuming the exact locked hardware addresses from `boards/idea0002-full-v1.generated.json` and emitting binary images, symbol maps, and disassembly listings.
4. **External game data**: No proprietary Quake PAKs, maps, textures, or sounds are included or fetched. All fixtures and *The Sluice* scene are original test data.
