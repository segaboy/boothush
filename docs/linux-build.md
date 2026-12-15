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

BootHush's Windows build is unchanged. This page covers a second, headless build for Linux hosts, so that
developers and automation can run the Mac 128K, 286 PC and NES profiles on a Linux workstation, VM or CI
runner without Windows or Wine.

## What it is

`Makefile.linux` compiles the same emulator sources as the CMake build, using GCC or Clang and GNU Make.
CMake is not required. A small Win32 compatibility layer in `platform/linux/shim/` supplies the Windows APIs
that `src/main.c`, `src/video_capture.c` and the SHA-256 code in `src/x64_media.cpp` call: file I/O, timers,
the Ctrl+C handler and SHA-256. The `wmain` entry point is wrapped by a UTF-8 `main`. The CLI, option set and
JSON output are the Windows ones. No emulator source changed. Outside `platform/linux/`, only
`scripts/run_human_session.py` (a file hash that also works on Python 3.10) and the Windows-only test skips differ: two tests
skip on Linux for Windows named events, and two run on both hosts through the headless test window below.

```sh
make -f Makefile.linux -j4          # writes out/linux/boothush (set OUT=DIR to build elsewhere)
out/linux/boothush --version
make -f Makefile.linux -j4 check    # 15 C++ unit tests, then the Python suite against that binary
```

Needs GCC 11 or later with C++20, GNU Make and Python 3.10 or later for the tests. Use a writable
`BOOTHUSH_TEST_TMP`.

## Tested state

On Ubuntu 22.04 with GCC 11.4 and Python 3.10, `make check` passed: 15 C++ unit tests (device, x64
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
