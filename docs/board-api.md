# Embedding a custom board

For trusted `.bhc` files, the [cartridge SDK](cartridges.md) exposes
verified temporary paths through `BootHush.open_cartridge`. Keep the
context open while using `bh_board_open` on those paths. The C function
itself accepts the lock and images paths. ZIP handling stays in the SDK.

The [board.h](../include/boothush/board.h) C interface is version 1. A C
or C++ host can use the installed SDK by pointing `CMAKE_PREFIX_PATH` at
the installation prefix and linking the exported target.

```cmake
find_package(BootHushBoard 1 CONFIG REQUIRED)
add_executable(host main.c)
target_link_libraries(host PRIVATE BootHush::board)
```

On Windows ship `boothush_board.dll` with the host. The import library is
used at link time. In a BootHush source build the static `boothush_board`
target uses the C++ linker, Moira and the system libraries used by the CLI.
Run `ctest --test-dir <build> -R board_public_api --output-on-failure`
to exercise the C host fixture. On Linux `make -f Makefile.linux board-api`
builds the shared library and C test.

These calls never open a window, poll input devices, play audio, sleep for
presentation or write evidence files.
The host owns presentation, input mapping, pacing and capture. A developer
can run the same calls offline with no display or sound device.

Check `bh_board_api_version() == BH_BOARD_API_VERSION` before opening a
session. Pass a local machine description (`boothush.machine.v1`, normally
`.bhm`) or validated board lock, plus the corresponding guest images JSON.
The resolver, lock hash check, image loader and runtime are shared with
the custom-board CLI. The images manifest must bind the resolved
`lock_sha256` through `board_lock_sha256`. Treat these files as trusted
local inputs. They can reference other files.

## Minimal host loop

This C example holds forward for 250 ms when supported and drains the
audio without playing it. The [C test](../tests/board_api.c) also reads RGB
and physical memory, checks input in the guest, and compares two instances.

```c
#include <boothush/board.h>
#include <stdio.h>

int simulate(const char *machine, const char *images) {
    bh_board *b = NULL;
    char error[512];
    bh_board_state s = {0};
    int16_t pcm[2048];
    size_t count;
    if (bh_board_api_version() != BH_BOARD_API_VERSION) return 1;
    bh_board_result r = bh_board_open(machine, images, &b, error, sizeof error);
    if (r != BH_BOARD_OK) {
        fprintf(stderr, "%s\n", error);
        return 1;
    }
    s.size = sizeof s;
    r = bh_board_get_state(b, &s);
    for (uint64_t us = 10000; r == BH_BOARD_OK && us <= 500000; us += 10000) {
        if (s.button_mask & BH_BOARD_FORWARD)
            r = bh_board_set_buttons(b, us <= 250000 ? BH_BOARD_FORWARD : 0);
        if (r == BH_BOARD_OK) r = bh_board_run_until(b, us, 10000000, 5000);
        if (r == BH_BOARD_OK) r = bh_board_get_state(b, &s);
        if (r == BH_BOARD_OK && s.audio_rate)
            r = bh_board_read_pcm(b, pcm, sizeof pcm / sizeof pcm[0], &count);
    }
    if (r != BH_BOARD_OK)
        fprintf(stderr, "board result %d %s\n", (int)r, bh_board_last_error(b));
    bh_board_close(b);
    return r != BH_BOARD_OK;
}
```

Each open creates an independent heap session. Serialize calls and close
each live handle once. A null close is harmless. The API supports multiple
interleaved sessions. Parallel calls from multiple threads are untested.
No pointers into guest RAM, video or audio buffers escape the implementation.

## Time and input

- Set `state.size = sizeof state` before querying. State includes lock
  identity, available controls, frame dimensions, audio rate, counters,
  last successful deadline and actual dispatch boundary.
- Pass an increasing **absolute** guest deadline in microseconds. The
  interval ends before the first dispatch with a timestamp greater than or
  equal to the deadline. An instruction started earlier can complete beyond
  the deadline. `boundary_ns` identifies the next dispatch. `ticks` counts
  scheduler steps across processors. No clock resets on a subsequent call.
- Supply nonzero per-call limits of at most one second of guest progress,
  one billion ticks and 60 seconds of wall time. The runtime checks wall
  time periodically. It cannot interrupt an instruction in progress.
- `bh_board_set_buttons` replaces the held input word immediately. A zero
  word releases all controls. Combine constants with bitwise OR, checking
  `button_mask` first. The guest reads the latest word on its next controls
  access. Transitions between reads can be missed. To switch at guest
  time T, run until T, set the word and resume. `controls_reads` counts
  bus reads. For the byte-wide `board.player_io` bridge, a low-byte read
  latches both bytes. The next high-byte read completes the same sample
  even if the host has since changed buttons. Check a guest observation
  to establish the effect.
- `bh_board_set_axes` replaces a stick and two triggers in the same way, on
  boards with [analog controls](aica.md#analog-controls). Other boards give
  `BH_BOARD_UNSUPPORTED`. It extends API v1, so check the symbol when you
  load an older library.
- `bh_board_get_motors` reads what a guest wants from the
  [motors of a gamepad](mdec.md#motors-of-a-gamepad), the heavy one in bits
  7:0 and the light one in bits 15:8. Read it after each step. It is zero a
  quarter of a second of guest time after the guest's last write, and a
  stopped session gives zero. Boards without this port give
  `BH_BOARD_UNSUPPORTED`. This is another extension of API v1.
- The API exposes the board's digital play bus when its guest processor
  is active. The CLI's optional relative look extension, scripted input
  files and OS input are separate.

## Fast runs and test setup

The following calls extend API v1. Use a matching header and library.
For dynamic loading, check these symbols individually because older v1
libraries also report version 1. Configure before the first step or
between completed calls. Keep the same guest deadline and wall and tick
limits as in an ordinary test.

- `bh_board_set_idle_range(b, cpu_id, begin, end)` replaces the active
  processor's [polling range](idle-profile.md#accelerating-polling-loops).
  Specify instruction addresses with `0 <= begin < end <= 2^32`. Invalid
  bounds give `BH_BOARD_INVALID_ARGUMENT`. An inactive CPU gives
  `BH_BOARD_UNSUPPORTED`.
- `bh_board_set_run_flags(b, flags)` replaces the complete mask. Combine
  `BH_BOARD_RUN_WARP_IDLE`, `BH_BOARD_RUN_SKIP_AUDIO` and
  `BH_BOARD_RUN_SKIP_VIDEO` with bitwise OR. `BH_BOARD_RUN_SKIP_MEDIA`
  combines the two media flags. Pass zero for normal execution. Unknown
  bits give `BH_BOARD_INVALID_ARGUMENT`. Warp needs a valid range for
  each eligible CPU that should skip polling.
- `bh_board_write_bank(b, bank_id, offset, bytes, length)` copies a
  nonempty physical byte range directly into the session's bank. No CPU
  mapping, bus operation, MMIO behavior or source file write occurs.
  Unknown banks give `BH_BOARD_UNSUPPORTED` and a span outside the bank
  gives `BH_BOARD_OUT_OF_RANGE`. Check the result by reading the same
  range back. Keep injected fixture state separate from guest behavior
  established through buttons and replay.

Skipping audio suspends PCM delivery and its drain check. Previously
queued samples remain available. Skipping video allows paired composition
to wait until a picture is needed. A deferred picture can reflect register
changes since publication. Use a fresh ordinary session to check audio,
publication-time pixels and exact instruction or bus activity.

## Observation and backpressure

- `bh_board_read_bank` copies a nonempty range of the named physical bank
  in stored byte order. No MMIO, address remapping, bus waits or writes
  occur. Decode the bytes using the guest's declared layout.
- `bh_board_read_rgb24` copies the latest guest publication, tightly packed
  top-to-bottom RGB, three bytes per pixel. Until one exists the result is
  `BH_BOARD_NO_FRAME`. Compare `publications` and `last_publication_ns`
  to detect repeated or skipped displays. Bank reads reflect the current
  stop, which may be later than that image. The byte bridge expands its
  320 × 240 RGB332 surface to the same RGB24 host format.
- `bh_board_mount_save(b, path)` binds a UTF-8 host file to the memory named
  by the image manifest's `save` entry. Call it once before the first run.
  `bh_board_commit_save(b)` writes that memory atomically. Closing the board
  does not. See [the media drive](media-drive.md#image-manifest).
- `bh_board_read_pcm` drains signed native-endian 16-bit samples at
  44,100 Hz. `audio_channels` in the state is 1, or 2 on a board with a
  stereo source such as [All chips v21](aica.md), where left and right
  alternate. Capacity, count and `audio_pending` are 16-bit **values**, so a
  stereo pair counts as two. The shared mixer emits the common prefix of
  clocked sources, retaining any leading stem's tail until the others catch
  up. Position audio by cumulative pairs or mono samples divided by 44,100.
  A close discards remaining data, including unmatched tails. No final
  WAV-style zero padding is added.
- For either media call, pass a null buffer with capacity zero to query
  the count. A short buffer returns `BH_BOARD_BUFFER_TOO_SMALL` with the
  required count and leaves data untouched. A missing interface returns
  `BH_BOARD_UNSUPPORTED`. Boards without a play bus expose zero dimensions
  and no digital controls. A board without clocked audio reports rate zero.
- Drain after each step. With one second or more of pending sound the next
  run returns `BH_BOARD_DRAIN_AUDIO` before executing. Drain and retry the
  same deadline. The queue holds at most two seconds, 88,200 values for each
  channel. A mixer failure or excess in a step stops the session with
  `BH_BOARD_AUDIO_FAULT`.
  `trace_dropped` concerns the runtime's bounded diagnostic trace only.

## Failures

On open failure the handle is null. The optional caller buffer holds a
terminated diagnostic when its capacity is nonzero. Argument, range,
unsupported, short-buffer, no-frame and drain results are recoverable.
A failed execution budget, guest fault, mixer failure or exception during
execution can leave a partly executed interval. `terminal_result` records
the reason. Further steps and input return that same result. Inspect state
and memory before closing and reopening. `bh_board_last_error` returns a
borrowed terminal diagnostic valid until close, or an empty string for
a runnable session. Return codes are authoritative for recoverable errors.
