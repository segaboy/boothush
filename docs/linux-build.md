# Native Linux build (headless)

For IDEA-0002 guest qualification use a fresh output directory and run
`make -f Makefile.linux BOOTHUSH_GUEST_ONLY=ON OUT=out/linux-board -j4 check`.
This excludes the alternate NES core and standalone host PVS and WAD executables.
The Windows CMake equivalent is `-DBOOTHUSH_GUEST_ONLY=ON`. Both paths check
for an old host WAD test helper beside the emulator. The Python suite exercises
the custom board through the built CLI. Use a sibling ClasSICK-Assets checkout
for the artwork-dependent Sluice builders. See the [board guide](idea0002-operator-guide.md).
The Linux check also runs the v10 [GPU probes](idea0002-ps1-gpu.md).
The headless Tideworks video replay uses generated artwork. It returns
skip code 77 if Clang or ld.lld is unavailable, unless an explicit
`BOOTHUSH_ARM_LLVM_BIN` override was supplied.

Linux and Windows build from the same branch. The native Linux CLI includes custom boards and the fixed Mac 128K, PC/AT and NES profiles. Use `make -f Makefile.linux -j4 all board-api` for the CLI, `out/linux/libboothush_board.so` and the C host fixture. Link a host with `-Iinclude -Lout/linux -lboothush_board` and make the shared library available to the runtime loader. See the [C API](board-api.md) and [machine examples](../README.md#try-a-board). The host supplies graphics and audio presentation for an embedded session.

## What it is

`Makefile.linux` compiles the same emulator sources as the CMake build, using GCC or Clang and GNU Make.
CMake is not required. A small Win32 compatibility layer in `platform/linux/shim/` supplies the Windows APIs
that `src/main.c`, `src/video_capture.c` and the SHA-256 code in `src/x64_media.cpp` call: file I/O, timers,
the Ctrl+C handler and SHA-256. The `wmain` entry point is wrapped by a UTF-8 `main`. The CLI, option set and
JSON output use the same guest contracts. Tests for Windows host features are platform-specific.

```sh
make -f Makefile.linux -j4
out/linux/boothush --board-validate boards/atari-dreamcast.bhm
make -f Makefile.linux -j4 BOOTHUSH_GUEST_ONLY=ON PYTHON_TEST_TIMEOUT=600 check
```

Use a fresh build directory, GNU Make, a C++20 compiler and Python 3.10+.
The ARM guest fixture needs Clang and ld.lld. The automated Linux job uses
Ubuntu 24.04 and packages the emulator, shared library and examples.

## Native board verification

The [first package run](https://github.com/segaboy/boothush/actions/runs/49642746703)
built the CLI and shared board library on Ubuntu 24.04. The C host test
matched two schedules at 300 ms with 13,230 PCM samples and 230,400 RGB
bytes. The job ran the machine, catalog and original board checks and
uploaded `boothush-linux-x86_64`. The outer ZIP contains a tar.gz archive
to preserve the executable bit. Extract both layers and run
`python3 -B examples/machine_guests.py bin/boothush mips-16bit relay --run`
from the resulting directory. Choose a new directory instead of `relay`
on the next run.

This job checks the board interfaces on Linux. For the larger suite,
run the guest-only check at the top of this page.

## Earlier fixed-profile verification

Before custom-board integration, on Ubuntu 22.04 with GCC 11.4 and Python 3.10, `make check` passed: 15 C++ unit tests (device, x64
model, NES CPU and the public NES C API) and 253 Python tests, 35 of them skipped (2 are the Windows-only
tests below). It built the working tree that included the x64 firmware-model sources. The NES reference
test (which needs `third_party/agnes`) is not wired into `Makefile.linux`. Guest results from this build are
results of a Linux developer build. They are not the qualified Windows builds that ClasSICK scripts
identify by SHA-256, and those scripts do not accept it.

## Not available on Linux

- `--live`, `--live-mouse` and the PC keyboard window. The visible live-window functions return
  "unavailable", so these options report an error. Scheduled guest input (`--mouse-motion`,
  `--mouse-button`, `--key`) is unaffected.
- `--cancel-event`, which names a Windows event. Use the process timeout or a signal (SIGINT or SIGTERM
  reach the same stop handler as Ctrl+C).
- Capture conversion with FFmpeg (`--frame`/`--video` conversion that shells out beside the executable).
  Raw capture output is unaffected.
- `--x64-capability`, which asks the Windows Hypervisor Platform. It reports that the library is missing.

## Dashboard captures

`--dashboard-bmp` and `--dashboard-frames` work on Linux since 2026-12-24, so a
replay can be filmed [beside its CPU and memory panel](board-activity.md) without
Windows, a display or an installed font. `platform/linux/shim/panel_gdi.h` stands in
for the few GDI calls that the panel uses and draws boxes, one line of text and the
scaled guest frame into a bitmap in memory. Its letters are
[outlines of openly licensed fonts](../third_party/panel-fonts/README.md). The live
panel of `--play-window --dashboard` still needs the Windows window.

```sh
make -f Makefile.linux out/linux/tests/panel_gdi_test && out/linux/tests/panel_gdi_test
BOOTHUSH_EXE="$PWD/out/linux/boothush" python3 -B tests/test_board_activity.py
```

The first test covers clipping, letters, alignment and scaling. The second runs a guest
and compares every guest pixel of the capture with the published frame.

## Headless test window

`--window-mouse` works on Linux. `platform/linux/live_stub.c` keeps the invisible Macintosh test window in
memory: the same 512-event queue, press and release acceptance rules, pointer anchoring and per-pixel motion as
the Win32 window procedure, for the one-pixel-per-guest-pixel window that `--window-mouse` creates. There is no
operating-system window, no foreground, capture or focus handling, and no relative-mouse mode. Only that
hidden window exists; a visible or scaled window is still unavailable. Results are labelled
`injected_window_messages` as on Windows, and they are results of a Linux developer build.

## Windows-only tests

Tests that need Windows named events (`test_cancel_before_readiness`, `test_cancellation_event`) are skipped
when `os.name` is not `nt`. The invisible-window tests (`test_window_ready_and_unreached`,
`test_invisible_window_drag_records_and_replays`) run on Linux and Windows.
