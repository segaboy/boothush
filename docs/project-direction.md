# BootHush project direction

BootHush is a headless emulator and development platform for fixed machines and custom mainboards. Two developers can run different combinations of CPUs, memory, graphics and sound from the same build. An automated test supplies inputs and checks guest behavior. A console shell can use the same machine and program while owning presentation, sound output and player controls.

## Mainboard development

- **One inventory per reference revision.** A project can select the full board, whole donors or individual components. Keep previous locks reproducible. New parts belong in a new reference revision, with executable backends, documented limits and tests. A future 486 can enter the catalog when its implementation is ready. No donor list belongs in a form or game.
- **One runtime for both uses.** Keep bounded headless runs available on Windows and Linux. Preserve explicit opt-in Windows playtesting. The [C interface](board-api.md) allows another application to supply buttons and consume video and PCM without creating a BootHush window.
- **An independent designer.** The future graphical editor can read the live catalog, emit the [machine file](machines.md) using the [Python SDK](machine-sdk.md), and display resolved connections and missing backends. Design time, image generation and guest execution stay separate.
- **Evidence for every claim.** Verify a chip's work through guest results, traffic, timing or output. A model may be partial. A programmer still writes the target code and decides how to divide the work. A multi-console custom board does not automatically run arbitrary software from each donor console.

ClasSICK, the port projects and [custom board games](board-projects.md) exercise different parts of this platform. Preserve their existing run and capture contracts.

## Intended development workflow

The long-term workflow should let a developer:

1. Identify a project, its source and target platforms, build artifacts, and the exact versions and settings used. Integrate with build tools where useful; distinguish a build failure from an emulator or guest failure.
2. Run supported source and target guests headlessly with bounded execution, supplied images, reproducible input, and clear stop or fault results. An explicitly requested interactive session can complement automated testing.
3. Capture the evidence needed to understand a behavior: guest state, memory and device activity, screenshots, recordings, and timing information within documented limits.
4. Express comparable scenarios across machines using platform-appropriate input and observations. Comparisons may need adapters for different resolutions, coordinate systems, pixel formats, byte order, clocks, or data layouts. They must retain the original evidence and identify transformations.
5. Compare expected behavior, investigate differences, change the software, and rerun the checks. A matching result should report exactly what was compared and under which backend and timing assumptions; it is not automatic proof of equivalence or physical-hardware compatibility.

This is the intended direction, not a description of all current commands. Supporting a new machine requires a real execution and device profile, original or appropriately licensed test materials, and tests demonstrating the advertised behavior. The availability of source code, tools, firmware, and media depends on the project; BootHush should give actionable errors when required inputs or capabilities are absent.

## Design priorities

- Keep unattended work headless, bounded and compatible with an available desktop. Do not take control of the user's physical input devices for automated runs. Make visible or host-interactive modes explicit.
- Keep source and target platform details in their machine and device profiles. Share orchestration, input scheduling, artifacts, diagnostics, capture and comparison where real cases justify a stable interface; do not assume all machines share a CPU, address space, timing model or display.
- Treat images and recordings as inputs, preserve original media by default, and write snapshots and captures to explicit new destinations. Identify the emulator build, machine profile, inputs and relevant settings in reproducible reports.
- Make trace limits, dropped events, incomplete input, timeouts, and unsupported features visible. Distinguish direct device input, window messages, host input and replay. State when replay or timing guarantees are unknown.
- Support comparison at a useful semantic level as well as byte or pixel level. Different hardware can produce equivalent behavior with different internal representations, so comparison rules must be explicit and testable.
- Use original generated fixtures and appropriately licensed project materials. Keep third-party dependencies and their provenance visible. Do not silently obtain firmware or substitute another emulator for a missing BootHush feature.
- Evolve from working vertical slices and preserve existing interfaces unless a justified change is documented and tested. Avoid designing a universal abstraction ahead of demonstrated needs.

## Current implementation and immediate work

The fixed profiles include Macintosh 128K, PC/AT 286 and an experimental [NES target](nes.md). The separate custom profile accepts both portable machine descriptions and resolved locks. See the [README](../README.md) for runnable guest examples, [CLI reference](cli-reference.md) for the fixed profiles and [integration guide](classick-integration.md) for ClasSICK. Timing and replay results characterize a particular emulator model and build.

As of the owner's 2026-11-14 direction, ClasSICK's immediate paired target is Mac128K and native 286, with x64 work paused. Investigate Mac mouse behavior and support the 286 PC/AT boot, EGA, input and storage work needed to test that pair headlessly. The x64 software probe and other partial foundations remain preserved, but they do not boot a guest and are not the current workstream. See the [ClasSICK integration guide](classick-integration.md).

The owner's 2026-11-16 direction also requires human testing where needed or requested. The [human session workflow](human-testing.md) provides an explicitly selected native Mac mouse/keyboard window or 286 keyboard/EGA window, with bounded execution and retained evidence. Automated tests remain hidden. A human session complements scripted checks; its observations and disposition must be recorded separately before it can support release qualification.

The [Windows and Linux builds](../README.md#build-and-test) share board definitions. Platform-specific host features and optional verification media are documented separately. A full standalone SNES or 3DO profile would require further device work and qualification beyond the individual components present on a custom board.
