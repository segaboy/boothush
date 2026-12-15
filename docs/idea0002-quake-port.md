# IDEA-0002 Quake I Source Port Build & Verification

Start with the [two-stage v10 campaign](idea0002-tideworks.md) and
[guest-only build](idea0002-operator-guide.md). The
[v7 score and gate commands](idea0002-music.md) still exercise the 35-master Sluice
guest with a compiled ST018 visibility worker that switches the original
score on gate activation. The full compiled engine remains open. Host
references mentioned below are historical and excluded from this workflow.

## Provenance

- **Upstream**: `https://github.com/id-Software/Quake` commit `bf4ac424ce754894ac8f1dae6a3981954bc9852d` (GPL-2.0).
- **Port subtree**: [ports/quake-idea0002/](../ports/quake-idea0002/) (standalone from BootHush; no proprietary PAKs or maps included).
- **Implemented upstream slice**:
  - `WinQuake/sv_phys.c` dry walking, gravity and stair stepping inform
    the v9 Q8 movement code in [sluice_play_sim.c](../ports/quake-idea0002/sluice_play_sim.c).
    The [ST018 rasterizer](../ports/quake-idea0002/st018_render.c) is original.
  - `WinQuake/model.c` (`Mod_DecompressVis`, `Mod_LeafPVS`) -> [pvs_worker.c](../ports/quake-idea0002/pvs_worker.c) and 68000 guest routine `Quake_DecompressVis_Checked` in [build_sluice_guest.py](../ports/quake-idea0002/build_sluice_guest.py).
  - `WinQuake/r_main.c` (`R_MarkLeaves`) -> [pvs_worker.c](../ports/quake-idea0002/pvs_worker.c) and 68000 guest routine `Quake_R_MarkLeaves`.

## Build & Verify Host Reference Oracle

Built automatically as CTest target `quake_pvs_reference` (`boothush_quake_pvs_reference_test`):

```powershell
ctest --test-dir $build --output-on-failure -R '^quake_pvs_reference$'
```

Verifies exact vectors (Area A `05 00 02 80`, Area B `02 00 03`, controlled 1-bit `01 00 02 80`, null vis `FF FF FF FF`), malformed rows (`05 00`, `00 00`, `00 05`) with intact canaries and zero partial publication, 200 randomized valid rows, non-multiples of 8, last-bit, `R_MarkLeaves` visframe reuse, roundtrip A→B→A revisit, and cyclic parent link detection.

## Build Guest Images from Locked Hardware Contract

```powershell
python ports\quake-idea0002\build_sluice_guest.py --output out\sluice_guest
```

Consumes [boards/idea0002-full-v1.generated.json](../boards/idea0002-full-v1.generated.json) and emits:
- `m68k_sluice.bin` + `m68k_sluice.disasm.txt` (Genesis 68000 boot/PVS/R_MarkLeaves/VDP/SPC dispatcher)
- `a2600_sluice.bin` (Atari 2600 6507 RIOT input sampler, cartridge latch producer, TIA HUD & ratchet audio)
- `spc700_sluice.bin` (SNES SPC700 driver + BRR gate-impact waveform + ARAM echo)
- `dc_pvs_bank1.bin` (Dreamcast 16 MiB SDRAM Bank 1 PVS rows)
- `sluice.map.json` (symbol addresses, RAM layout, SHA-256 hashes)
- `images.json` (manifest strictly bound to `board_lock_sha256`)

## Custom ClasSICK Character WAD2 (`build_classick_wad.py`)

Build a standard Quake I `WAD2` archive featuring the five ClasSICK cast members (**CuRT Watts**, **Dot Reed**, **Chip Shipley**, **Wes Weaver**, **Seymour Ports**), the working ClasSICK wordmark, and original *Sluice* textures from a local `ClasSICK-Assets` checkout:

```powershell
python ports\quake-idea0002\build_classick_wad.py `
  --assets-repo C:\Repos\ClasSICK-Assets `
  --output out\classick-wad\classick_quake.wad `
  --preview-dir out\classick-wad
```

- **18 standard `WAD2` lumps**: `palette` (256-color custom 1984/CRT palette, index 255 transparent), `face1`–`face5` (24×24 `qpic_t` Quake status-bar character faces), `w_curt`/`w_dot`/`w_chip`/`w_wes`/`w_seymour`/`w_logo`/`w_sluice_wall`/`w_sluice_gate` (64×64 and 128×32 4-level `miptex_t` world textures), `classick_logo` (160×32 `qpic_t`), `menu_monitor` (16×16 `qpic_t`), `conback` (160×100 cast console backdrop), and `conchars` (128×128 font grid).
- **Provenance**: Writes `classick_quake.wad.manifest.json` pinning the `ClasSICK-Assets` commit SHA, asset IDs (`AST-0001`, `AST-0002`, `AST-0010`, `AST-0017`, `AST-0038`, `AST-0043`, `AST-0059`), input SHA-256s, and GPL-3.0-or-later license. Generated `.wad` binaries are ignored by Git.
- **Verification**: Validated by freestanding C `wad_loader.c` (`quake_wad_loader` CTest) and executed live on the locked `idea0002-full-v1` board in `tests/test_idea0002_classick_wad.py`, where the emulated Motorola 68000 parses the little-endian `WAD2` archive across Dreamcast 16 MiB SDRAM Banks 2–3 and uploads `face1`–`face5` directly to Genesis 315-5313 VDP VRAM/CRAM.
