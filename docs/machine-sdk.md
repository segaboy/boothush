# Generating and testing a custom machine

To package an existing guest for distribution or a headless cartridge
test see the [cartridge SDK](cartridges.md). Keep all three SDK modules
together. `write_machine` accepts `console={"id": "org.example.starboard",
"name": "Starboard"}` as optional display metadata.

Use [sdk/boothush.py](../sdk/boothush.py) from Python 3.9 or later. It uses
the standard library and the BootHush executable. Every run is headless.
For a player that feeds controls and displays the guest one step at a time,
use the [C interface](board-api.md).

Use UTF-8 for the JSON files. The Windows tests exercise spaces and
non-ASCII names in machine, lock, image and evidence paths.

## From checkboxes to a running guest

Run this example from the repository root with the path to your build's
`boothush` executable as the first script argument. It creates temporary
files only. The Atari 7800 CPU executes a short original 6502 program
loaded into Dreamcast main RAM. The observed byte is a guest store.

```python
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, "sdk")
from boothush import BootHush

bh = BootHush(sys.argv[1])
base = Path("boards/idea0002-full-v17.lock.json")
catalog = bh.catalog(base)
chips = {row["instance_id"]: row for row in catalog["instances"]}
cpu, ram = "atari7800.cpu_6502c", "dreamcast.main_ram_16m"
for chip in (cpu, ram):
    assert chips[chip]["implemented"]

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    machine, guest, images = root / "sally.bhm", root / "guest.bin", root / "images.json"
    report = bh.write_machine(machine, base, [cpu, ram], boot_cpu=cpu,
                              base_sha256=catalog["lock_sha256"])
    lock = bh.resolve(machine, root / "sally.lock.json")
    assert report["lock_sha256"] == lock["lock_sha256"]
    # LDA #$5a, STA $0321, JMP $0205
    guest.write_bytes(bytes.fromhex("a9 5a 8d 21 03 4c 05 02"))
    bh.write_images(images, machine, [
        dict(target_id=ram, cpu_id=cpu, path=guest, offset=512, entry_pc=512)
    ])
    result = bh.run(machine, images, ticks=100, inspect=[(ram, 0x321, 1)])
    assert result["inspections"][0]["bytes"] == "5a"
    print(result["status"], result["lock_sha256"])
```

## Contract for a separate machine editor

1. Pick a trusted base lock. Call `catalog(lock)` and group instances by
   `donor_id` and `role`. Keep `instance_id` as the checkbox value.
   `implemented` describes backend availability. Filter on
   `implemented` and `programmable` for boot CPU candidates. Guest code,
   mappings and dependencies still determine what actually runs.
2. Pass the selected IDs as a list or use `"all"`. Pass additional fields
   from the [machine JSON Schema](boothush.machine.v1.schema.json) as
   keyword arguments to `write_machine(destination, base, hardware, **options)`.
   Pass the catalog's `lock_sha256` as `base_sha256` to detect changes
   since the form loaded. If omitted, the SDK obtains the digest at save time.
   The SDK stores paths relative to each output file where possible.
3. `write_machine` runs BootHush validation on a temporary sibling before
   creating the destination, then returns the validation report. Paths
   passed to the SDK use the calling process's working directory. Create
   the parent directory beforehand. `validate(machine)` accepts an existing
   machine or lock. `resolve(machine, destination)` saves the expanded lock
   for review or packaging. Its digest identifies the effective board.
   For a machine document, show `summary.auto_added` and
   `summary.address_maps` after validation so the user can review extra
   dependencies and the actual memory layout before generating guest code.
4. `write_images(destination, machine, images, *, mix_q8=None)` accepts an iterable of
   image descriptor dictionaries and returns the saved manifest. Use
   `target_id`, `path` and the existing guest-specific loader fields.
   A supplied `sha256` must match the image. The SDK records a SHA-256
   per file and binds the manifest to the effective board. The emulator
   checks both when loading. It also checks segment ranges and guest entry
   requirements, which cannot be verified by the form alone. The optional
   `mix_q8` dictionary takes integer gains for `master` and clocked sound
   device IDs. A value of 256 means unity gain.
5. `run(machine, images, *, ticks, timeout_ms=10000, until_us=None,
   replay=None, evidence=None, video_fps=None, inspect=(), strict_full=False, ...)`
   returns the run report. Set a positive tick ceiling. With `until_us`,
   reaching the tick ceiling first is an unsuccessful run. To save evidence,
   supply a new directory path. `video_fps` requires evidence, a raw
   video stream or a live comparison. Pass a
   scheduled input JSON path as `replay` and up to 128
   `(bank_id, byte_offset, byte_count)` inspections of 1–4096 bytes each.
   `strict_full=True` requests the CLI's full backend check.

The SDK refuses to overwrite existing destinations. Catch `BoardError`
for CLI failures and inspect its `returncode`, `report` and `stderr`.
Present `report.get("error_code")`, `dependency_chain` and `remedies`
when supplied. A guest fault or timeout may carry a full run report.
Local file errors, invalid Python arguments and outer process timeouts
raise standard Python exceptions. The process timeout is 30 seconds for
metadata commands, or the guest wall budget plus 30 seconds for runs.
Only load trusted local descriptions and manifests, which can reference
other files on your computer.

To repeat the checks, run
`python -B tests/test_machine_sdk.py PATH_TO_BOOTHUSH`. It includes
individual resolution checks for each implemented programmable CPU in
the v17 catalog. The guest execution tests cover the Atari CPU paired
with Dreamcast RAM and an NES guest on the existing v10 lock.

## Headless checks

Both `run` and `run_cartridge` accept these additional keyword arguments.

- Set `warp_idle=True` with `idle_labels=path` or
  `idle_ranges=[(cpu_id, begin, end)]`. Use [polling loop addresses](idle-profile.md)
  from this build. `skip_audio=True`, `skip_video=True` and `skip_media=True`
  request the corresponding headless options. `single_steps=True` runs
  every instruction by itself, for the same result in more time.
- Set `video_rgb=path` for a raw RGB24 recording and
  `video_rgb_256=True` for 256 × 224 output. Pass `overlays=[(bank, offset, bytes_or_hex)]`,
  `capture_seconds=N`, `video_from_us=N` and `coalesce_polls=True` to customize guest runs directly from Python.
  For a live comparison, pass `compare_snes=directory`, optionally `snes_ranges=["title:0:3:60"]`,
  `snes_audio=True`, `snes_report=path`, `snes_diff_dir=dir`, `snes_csv=path`, and
  optional parity gates `min_psnr=28.0`, `max_mae=6.0`, `min_audio_corr=0.99`. Inspect `result["snes_comparison"]`
  (including `worst_frame_psnr_db`, `p95_frame_mae`, `p99_frame_mae`, `mean_channel_bias_rgb`, `thresholds`, `worst_diff_bmp` and `csv_path`).

For [offline comparisons and parallel cases](cli-reference.md#headless-custom-board-checks),
call the methods below on a `BootHush` instance. Each returns a JSON
object as a dictionary and accepts an outer `timeout` in seconds
(default 120). Catch `BoardError` to read a failed suite's `report`.

```python
dump = bh.inspect_snes(reference, hash_streams=True, report=inspection_path)
comparison = bh.compare_snes(reference, port_rgb, port_width=320, port_height=240,
                             snes_ranges=["title:0:3:60"], port_wav=mix_wav,
                             snes_audio_first=0, snes_audio_count=60,
                             snes_diff_dir=diff_dir, snes_csv=csv_path,
                             min_psnr=28.0, max_mae=6.0, min_audio_corr=0.99,
                             report=metrics_path)
checks = bh.verify_suite(suite_path, jobs=2, filter="ship", exclude="slow", repeat=2, fail_fast=True,
                         report=report_path, junit=junit_path, timeout=180)
inline = bh.verify_cases(cases, jobs=2, exclude="slow", repeat=2, timeout=180)
```

The frame dimensions default to 256 × 224. Omit `port_wav` and the
audio bounds for a video-only check. Paths in suite arguments use
the caller's working directory.

### Dual playthrough

Use `bh.dual_playthrough(source_argv, port_argv, timeout=120)` to run a
trusted source emulator and a custom board together. The SDK connects
the source's binary stdout directly to the board's stdin through an OS
pipe. It launches both commands without a shell. Supply the source
executable and its arguments in the first list. In the second, supply
custom board options only. The SDK adds `--machine custom` and
`--compare-snes -`. Both processes use the caller's working directory.

For example, configure the source adapter to emit 60 consecutive frames
starting at frame zero and map the same controller actions to each guest.
Use the frame timing and button layout of each platform when preparing
`source_argv` and `port_input`.

```python
result = bh.dual_playthrough(
    source_argv,
    ["--board", machine, "--images", images, "--input", port_input,
     "--ticks", 50000000, "--timeout-ms", 30000, "--until-us", 1001000,
     "--warp-idle", "--idle-labels", labels,
     "--snes-range", "opening:0:0:60", "--snes-audio"],
    timeout=45,
)
opening = result["snes_comparison"]["segments"]["opening"]
print(opening["frames_compared"], opening["mean_abs_channel_error_0_to_255"])
print(result["dual_playthrough"]["wall_seconds"])
```

For each frame write 256 × 224 packed RGB24 pixels in row order, then
735 stereo S16LE sample pairs at 44.1 kHz. Include the audio block even
for video-only comparisons. Write diagnostics to stderr. The SDK keeps
the final 4,096 bytes as UTF-8 in `dual_playthrough.source_stderr` and
records `source_stderr_truncated` and `source_exit_code`. Keep reports
private if diagnostic text includes local paths.

The single wall-clock timeout in seconds covers both processes. A
`subprocess.TimeoutExpired` stops the pair. A failed runner, invalid
manifest or incomplete comparison raises `BoardError`. Check its
`report` for native diagnostics and the source exit code. A successful
comparison means the requested measurements ran. Apply game-specific
thresholds to the recorded metrics to decide whether a difference is a
regression.
