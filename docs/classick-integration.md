# ClasSICK 0.97 headless integration

The [cartridge SDK](cartridges.md) and optional console names apply to
custom boards. [Polling acceleration and verification suites](cli-reference.md#headless-custom-board-checks)
and the [dual playthrough SDK](machine-sdk.md#dual-playthrough) also
target custom boards. Fixed-profile ClasSICK jobs retain their
existing inputs, clock behavior and capture commands.
For a [portable Desktop](desktop.md) build, use the CLI in
`BootHush/App/bin/` for those jobs. The top-level `BootHush.exe` or
`BootHush` opens the desktop. Existing source-build paths remain valid.

For a live checkout, use [developer mode](desktop.md#work-from-a-source-checkout).
Run `.\BootHush-Dev.ps1 -BuildOnly` or `sh ./BootHush-Dev.sh --build-only`
to print the current engine, SDK, library and output paths as JSON. These
are session inputs for headless game tools. Keep the exact source pins in
the game repository. Desktop Git actions affect the selected game only.
The toolbar's [Update](desktop.md#update-boothush) action changes BootHush
itself. Relaunch a source build and check the pinned runtime before running
the next ClasSICK comparison.

Desktop [GitHub discovery](desktop.md#find-my-github-projects) applies to
[marked game repositories](project-layout.md). Existing firmware checkouts
can still use **Open folder** or the commands below without adding a marker.
For a marked project, `python -B sdk/project.py check <game-folder>` checks
its repository layout. Run the hardware comparisons separately.

The custom board's [activity panel](board-activity.md), keyboard changes and
60-second evidence option are specific to the custom machine. They leave
Mac, PC, NES and x64 run and input contracts unchanged.
The [wide dashboard and focused XInput controls](board-activity.md#wide-view)
also require explicit custom-board options. Existing launchers keep their layout.

For human sessions, the [local launch investigation](human-launch-20261117.md)
records the interrupted M1R6 run and a wrapper that disables PowerShell
telemetry and update checks before startup. Guest input qualification is separate.

The [custom board format](machines.md), [Python SDK](machine-sdk.md) and [board C API](board-api.md) use the custom machine. Keep existing ClasSICK jobs on their named fixed profiles. See the [CLI reference](cli-reference.md) for the original local process API.

ClasSICK is a fixed-profile integration partner. See [project direction](project-direction.md) for the broader platform goals.

The commands below use the Windows build of the BootHush test runner. The local checkout contains the current interface and tests. The usual built executable on this machine is `C:\Repos\boothush\out\windows\boothush.exe`. A checkout and an executable are separate artifacts. Check the source revision with `git -C C:\Repos\boothush rev-parse HEAD`, inspect the executable with `--help` and `--version`, and use `Get-FileHash` to identify its bytes. Rebuild it from the checkout when the source or build provenance is uncertain. See the [build instructions](../README.md#build-and-test) and [complete command reference](cli-reference.md).

For a Macintosh ROM with shared exception handlers, pass
`--until-pc $handler --mac-exception-vector 1` to distinguish a delivered
exception from a guest branch to that handler. `mac_exception.entry_vector`
is numeric at the delivery boundary. Compare `count` across matched stops
to detect earlier exceptions as well. The [exception observation reference](mac-cpu-state.md#exception-vector-at-a-stop)
defines the fields and the treatment of incomplete handler fetches.

To investigate a return or indirect call, first obtain the cycle of a known
ROM boundary with `--until-pc`. With the same executable, ROM, read-only
media and inputs, use that cycle as `--mac-transfer-origin START_CYCLE` on
an ordered PC stop ending at the destination of interest. The last-step
class distinguishes a subroutine return from an indirect jump. The read
addresses can identify a low-memory slot touched shortly before the transfer.
Add `--mac-transfer-writes 1` to check whether the caller initialized a stack
slot before the call. Compare the writes with reads on return. The two
histories omit transferred values and count dropped events separately.
See [transfer observation fields and limits](mac-cpu-state.md#reads-leading-to-a-pc-stop).

To test an installed 286 runtime with a transport floppy attached, pass
`--hard-disk INSTALLED.img --boot-drive hard-disk --floppy TRANSPORT.img`.
The built-in firmware enters the fixed-disk boot sector with DL=80h even if
the floppy also has a boot signature. The guest can use INT 13h drive 00h
to read the transport. Omit `--floppy-out` to keep it write-protected.

The two active-profile builds under
`C:/Repos/.task-temp/boothush-drive-selection-20261119-a` produced identical
`boothush-active.exe` files in `a/` and `b/`, SHA-256
`5fa45b7542409300b7604606a78c81d4ee95e888a57c592a83d0cec43ce1056e`.
`report.json` records the build inputs and commands. `tests.log` records 84
passing test cases and two optional fixture skips. In the dual-signed test,
the fixed-disk guest saved DL=80h, read the exact 512-byte payload from the
floppy and received BIOS status 03h on a write attempt. The default boot
entered the signed floppy with DL=00h. The same build ran the Mac one-shot
retry fixture on raw and tagged DC42 images.

Normal runs are headless and return one JSON result. When launching from Python with redirected output, use `creationflags=subprocess.CREATE_NO_WINDOW` to keep the console hidden. `--window-mouse` uses an invisible owned window with injected messages. `--live` opens a visible window for an explicitly selected interactive session. Neither requires control of unrelated Windows applications.

Native Mac/286 `--cycles` now admits an explicit budget up to 20,000,000,000 with the existing required wall timeout. The [2026-11-18 long-cycle qualification](long-cycle-budgets-20261118.md) identifies the new active-profile executable, parsing and regression checks, and original instruction loops crossing the 32-bit clock. Input/capture/explicit witness limits are unchanged. Earlier integration receipts keep their original executable identities; select and qualify this newer binary explicitly for a longer workload.

`--floppy-out NEW_PATH` opts into private-copy floppy writes and exports only
after a successful bounded run and its requested observations. The source and
existing destination files are protected. The [floppy write qualification](floppy-writes-20261118.md)
defines the Mac GCR-record handshake, DC42/tag preservation, native286 built-in
INT 13h write scope, original roundtrips and failure controls. This enables
provider development; it does not qualify filesystem operations or System Disk
startup by itself.

The owner's 2026-11-16 human-testing requirement is implemented for Mac mouse/keyboard and 286 keyboard/EGA. [Human testing](human-testing.md) describes the launcher, key log, capture workflow, and held-key/focus behavior. Hidden native-window fixtures exercise the input and rendering path; these are automated checks and do not qualify the paired release. Keep the exact emulator and guest hashes, completed human observations, and unresolved defects with the qualification record. The earlier paired review package remains unchanged.

The first actual Mac human round found pointer lag and incomplete boundary
reach. [Relative mouse capture](relative-mouse-20261116.md) adds an explicit
foreground raw-input path with F12 release; ClasSICK separately experiments
with a larger acquisition FIFO. The original human failure is retained and
neither change is a human pass until retested.
The next human round found confinement startup failure (`ClipCursor`, error 5).
The same receipt records the explicit `relative-free` mode for hosts where
confinement is unavailable, precise API diagnostics and pending human retest.
M1R2 reached all corners without closure by owner report and had zero guest
loss/overflow counters, but the owner reported excessive mouse travel. Relative
motion gain and F9/F10 adjustment now support a focused sensitivity retest;
the same receipt retains the failure and exact candidate identities.

Mac and PC guest runs require `--machine`, `--cycles`, and `--timeout-ms`. Each guest starts from reset. A PC may use an original raw floppy or hard disk and the built-in firmware. A Mac requires a 65,536-byte ROM. The separate experimental [NES target](nes.md) uses instruction-bounded `--steps`, two scheduled controllers and stopped CPU/PPU/OAM observations for porting research. ROMs, media, and generated output files stay outside the repository. Snapshot and trace outputs require new paths.

## Current Mac/286 direction

On `mac128k`, after VIA overlay release a guest read at `$03FFF0` reads the
same word as `$01FFF0`. To observe that word with `--inspect`, use physical
offset `0x1fff0:2`. The [128K RAM qualification](mac128k-ram.md) gives the
startup map, public hardware reference, executable hash and regression results.

For ClasSICK's installer and boot-error screens, the original
`scripts/make_diagnostic_font.py` helper supplies a reproducible font for
`--ega-font`; see [EGA diagnostics](ega.md). Text captures otherwise remain
black. Keep the generated font hash with the media and capture receipt.

The owner's 2026-11-14 direction makes native Mac128K and PC/AT 286 the next paired-release targets; x64 work is paused. The [original EGA/keyboard diagnostic](pc286-pair-probe-20261114.md) checks a centered 512x342 canvas and two directional cursor moves with scheduled keys. It does not run ClasSICK or establish a window, parity, human input or physical-hardware behavior. See the [PC/AT profile](pc-at.md) for exact firmware and keyboard limitations.

ClasSICK's separate four-track diagnostic loader test now exercises injected
read failure at each track boundary as well as its successful reads and a
short-read control. Commands, media hashes and observations are in
`C:/Repos/ClasSICK-0.97/docs/development/mac-pc286-shared-parity-20261114.md`.
These checks do not qualify a physical BIOS or a production boot loader.

A separate [keyboard-controlled frame experiment](pc286-keyboard-drag-20261114.md) checks an original rectangular frame through a toggled press, move, release and ignored post-release movement. It tests this modeled device path with synthetic input, not ClasSICK window behavior or physical dragging.

The [Mac-sized bitmap comparison](mac-pc286-bitmap-20261114.md) loads a caller-supplied original PBM into an original 286 test guest and compares all EGA canvas and margin pixels. It is useful for cross-project display experiments, but does not run a ClasSICK renderer or establish behavioral parity.

Not Super Tilt Bro's experimental mouse-title-to-keyboard-play ROM is another headless Mac integration consumer. Its canonical receipt is `C:/Repos/Not-Super-Tilt-Bro/docs/mouse-title-evidence.md`: it records the exact ROM and executable hashes, bounded input schedules, keyboard-fault retry, guest observations and a controlled comparison of mouse-edge intervals. In that particular guest/model combination, delivery of all scheduled transitions did not guarantee that the guest tracked them accurately. Set `BOOTHUSH_STB_TITLE_ROM` to the specifically pinned caller-supplied ROM to opt into the repeatable [integration test](mac-keyboard.md#optional-port-title-integration); it skips if unset. The port's game-informed implementation is not admitted as a ClasSICK input, and the result neither diagnoses a BootHush defect nor qualifies physical hardware or human input.

The current source-matched Windows-built ClasSICK Mac ROM and 286 diagnostic
also match at eight scripted state and pixel checkpoints in BootHush, with a
replayed Mac trace. Faster modeled mouse input still fails; the ready-checked
four-direction investigation and exact identities are in
[the mouse witness guide](mac-mouse-witness.md#windows-native-classick-candidate)
and `C:/Repos/ClasSICK-0.97/docs/development/windows-m68k-toolchain-20261114.md`.
The port separately exercises a Windows-compiled native-C movement fixture;
its [optional integration](mac-keyboard.md#optional-port-native-c-fixture)
is not game completion or ClasSICK implementation input.

## Preserved x86-64 status

BootHush does not yet boot the 64-bit ClasSICK port. The 286 profile cannot run it. A separate read-only, headless `--verify-x64-media` command checks the supplied GPT/FAT32 image and its embedded PE32+ EFI payload; it is not a guest run. The experimental software probe can interpret a limited number of actual EFI instructions without a hypervisor, but does not provide a UEFI context or boot. See [x64 enablement](classick-x64.md) for commands, results, and remaining work.

The separate `--map-x64-media` command now builds and relocates the disk's actual EFI image in host memory, with independently tested mapping bytes and explicit `executed:false`. It does not create a virtual machine or run firmware.

An independently tested, opt-in [PS/2 auxiliary controller model](ps2-auxiliary.md) covers the current ClasSICK startup exchange and mouse reports. It is a device component, not a connected x64 machine or a guest execution test.

An independent x64 page-allocation and memory-map-key state model has synthetic stale-key and exit tests. It is not yet callable by an EFI guest; see the [x64 notes](classick-x64.md).

A separate host-callable x64 experiment serializes that model into bounded byte-buffer descriptors and exercises EFI-style allocation, map, and exit responses. It remains disconnected from a CPU and does not constitute a complete firmware memory map or a guest boot. [Scope and evidence](x64-efi-memory-evidence-20261114.md).

## Correlate the Mac mouse timing

The opt-in `--mouse-witness-detail 1` extends the existing bounded witness with scheduled and accepted input, pending transitions, guard deadlines, CPU interrupt acceptance, SR interrupt-mask changes and instruction context. The first/final mask spans are censored; the [mask probe](mac-mouse-witness.md#cpu-interrupt-mask-observations) retains paired traced/untraced comparisons. Add `--mouse-witness-cpu 1` for opt-in instruction boundaries in a short cycle range, or `--mouse-witness-memory ADDRESS:LENGTH` to include filtered guest RAM writes in the same ordered stream. It retains the existing witness by default and works headlessly with record/replay. See the [correlated mouse witness guide](mac-mouse-witness.md) for exact 2,048- and 4,096-cycle commands, field definitions and limits. A transition while an SCC interrupt is pending is an observation in this model, not a diagnosis or physical-hardware timing result.

For keyboard timeout and malformed-byte paths, `--keyboard-fault` selects a single command occurrence and deterministic stall, missing, delayed, malformed, or disconnected response. Use it with `--keyboard-witness` and inspect fault, trace, input and guest diagnostic status. See [keyboard fault injection](mac-keyboard.md#deterministic-injected-keyboard-faults) for the modes, queue semantics, and pinned ClasSICK guest results.

## Inspect several regions at one stop

For native calling-convention checks, add `--mac-cpu-state 1` to a bounded Mac
run stopped at an identified instruction boundary. The [register guide](mac-cpu-state.md)
defines D/A array order, SR and active A7. ClasSICK now uses this to test its
actual interrupt veneers and selected production interrupt spans; Not Super
Tilt Bro uses it at native movement/jab call boundaries following mouse Start.
These are separate software checks. They do not transfer game code to ClasSICK
or prove physical timing, arbitrary paths or release qualification.

Repeat `--inspect` for each physical range. Up to 16 ranges are allowed, with 4,096 bytes per range and 16,384 bytes total. Overlapping ranges are returned independently in request order. Reads use side-effect-free diagnostic access to Mac RAM or PC conventional RAM and its video aperture. A single range returns the established `memory` object. Multiple ranges return `memory_ranges`, whose entries each contain `address` and hexadecimal `bytes`.

For a PC run with scheduled scancodes, `pc_keyboard_input` accounts for
scheduled delivery, and `pc_keyboard_buffer` snapshots the controller model's
output queue at stop. These are distinct queues and neither substitutes for
guest state inspection. See [PC/AT keyboard accounting](pc-at.md).
For storage experiments the PC profile can fail a selected matching read
occurrence, allowing preflight and post-write verification to be tested
separately; see [PC/AT disk fault injection](pc-at.md).

```powershell
$exe = 'C:\Repos\boothush\out\windows\boothush.exe'
$disk = 'C:\ClasSICK\boothush-headless-20261112-a\pc286-span-final\baseline.img'
& $exe --machine pc286 --floppy $disk --cycles 8000000 --timeout-ms 20000 `
  --until-post 0xa6 --inspect 0x20000:6 --inspect 0x30000:6
```

The retained ClasSICK diagnostic reached POST `0xa6` at cycle 48,849. The two ranges returned `00000044aabb` and `ccdd88000000` in that run. Other builds may have different outcomes.

## Start input when the guest is ready

`--input-after ADDRESS:WIDTH:VALUE` uses a side-effect-free physical-memory check. The first matching CPU boundary becomes offset zero for the scheduled inputs. It accepts direct scheduled mouse events and invisible `--window-mouse` events. An unreached condition at the cycle limit returns `readiness_not_reached`. Timeout and cancellation retain their own statuses. The result includes `input_schedule.ready`, `ready_cycle` when available, and scheduled and accepted counts. The mouse result includes delivered steps and pending transitions.

```powershell
$exe = 'C:\Repos\boothush\out\windows\boothush.exe'
$rom = 'C:\ClasSICK\mac-phase-witness-20261030-a\ci-artifacts\classick-window-live-pair-divisor4-mac\Os-a\classick-loaded-app.rom'
$trace = Join-Path $env:TEMP ('ready-' + [guid]::NewGuid().ToString('N') + '.bhmouse')
& $exe --machine mac128k --rom $rom --cycles 90000000 --timeout-ms 30000 `
  --input-after 0xc30:4:16 --mouse-dcd-invert 3 --mouse-motion 0:32:0 `
  --mouse-record $trace --inspect 0xb00:1024
& $exe --machine mac128k --rom $rom --cycles 90000000 --timeout-ms 30000 `
  --mouse-replay $trace --inspect 0xb00:1024
```

This ROM's SHA-256 is `b6b9072e7f034d1839a15f6782ed6870e2721fb6677eef320201ef772c506f2f`. Readiness occurred at cycle 77,711,848 in the checked run. Readiness addresses and expected values belong to the specific guest build. The recording stores accepted absolute guest cycles and mouse timing parameters. Use the same ROM, media and separately scheduled keyboard input for replay.

The [Mac mouse runbook](classick-097-mouse.md) includes a complete background sequence with two held drags, releases, movement after release, a content click, and fixture-specific diagnostic fields. It also describes the separate visible-window workflow.

## Trace 286 execution

For scheduled 286 keyboard input, inspect `pc_keyboard_input` in the process
JSON. Its accepted count is model admission, while rejected and pending events
identify input that was not admitted before stop; guest state and output still
need separate checks. The source-matched ClasSICK shared-session runner now
checks these counts alongside its guest-state and full-pixel assertions. The
field's exact behavior and stop-boundary rule are in the [PC/AT guide](pc-at.md).

The built-in 286 firmware can deliberately fail a selected floppy read using `--fail-floppy-read C:H:S`. The two-track diagnostic loader begins its payload reads at `0:0:2` and `0:1:1`; choosing either exercises its error branch, while JSON records the number of injections. The [PC/AT guide](pc-at.md) defines status, matching, and limitations. This is a test facility, not a failure of ordinary disk reads.

The corresponding `--fail-hard-disk-read C:H:S` tests valid fixed-disk reads
in the built-in firmware. The newer ClasSICK whole-disk diagnostic has been
checked at each of its actual linked payload reads; see
[hard-disk fault evidence](pc286-hard-disk-fault-20261114.md). This remains a
modeled fault, not a physical or production-loader qualification.
The matching `--fail-hard-disk-write` option tests write refusal; the
generated-disk copy experiment distinguishes a failed write from a failed
read after a completed write, which does not roll back the disk.
`--fail-hard-disk-write-at C:H:S:N` selects one valid write occurrence for
transient-failure experiments. The independent device tests and the
ClasSICK disposable-copy retry experiment are linked from
[hard-disk fault evidence](pc286-hard-disk-fault-20261114.md); neither
qualifies a physical installer or guarantees real disk-write atomicity.
`--fail-hard-disk-reset-at N` can additionally exercise a guest's failure
branch after a synthetic disk reset error. It is independent of read and
write injections and is not a physical reset model.
The `--fail-hard-disk-read-once` variant injects one matching failure so an
original guest can exercise a subsequent reset and retry; see the [PC/AT
guide](pc-at.md). It models no physical media recovery behavior.

The optional witness records CPU steps and hardware interrupt acknowledgements. Supply memory and port filters to include bus accesses, and use a cycle range to limit volume. The file header reports the stop cycle, saved event count and dropped event count. At most 65,536 events are retained. See the [CLI witness description](cli-reference.md#local-process-api) for timing granularity and exception limitations.

```powershell
$exe = 'C:\Repos\boothush\out\windows\boothush.exe'
$disk = 'C:\ClasSICK\boothush-headless-20261112-a\pc286-span-final\baseline.img'
$witness = Join-Path $env:TEMP ('pc286-' + [guid]::NewGuid().ToString('N') + '.txt')
& $exe --machine pc286 --floppy $disk --cycles 8000000 --timeout-ms 20000 `
  --until-post 0xa6 --inspect 0x20000:6 --inspect 0x30000:6 `
  --pc-witness $witness --pc-witness-memory 0x20000:0x10006 --pc-witness-io 0x80:1
```

The retained diagnostic produced the same stopped state with and without the witness. Its checked witness held 10,200 events with zero dropped.

ClasSICK's subsequent original 286 diagnostic can also generate a disposable
whole hard-disk image for this model and run its shared window session from
it. Its host and Mac comparisons, disk identity, boundary controls and
source/specification records are in
`C:/Repos/ClasSICK-0.97/docs/development/mac-pc286-shared-parity-20261114.md`.
It is not an installer or evidence of physical disk geometry or BIOS behavior.

The current [active-profile twin build](active-profile-build-20261115.md)
rebuilds the Mac, 286 and NES components while retaining the separately
identified prebuilt x64 media dependency. Its paired integrations and source
boundaries are recorded there; it is not a distribution-qualified build.

## Display and remaining limits

The opt-in [live pointer observation log](pointer-observation-20261117.md)
separates raw device counts, display-scaled guest vectors and sampled host
movement. M1R5 exposed guest omissions at edge 2048 and an unresolved human
response complaint; prior scheduled-input passes do not close those issues.

Mac and 286 callers can combine `--until-pc ADDRESS --until-pc-after CYCLE`
to inspect a later visit to a known instruction. This supports register/stack
checks after a startup or interaction sequence without modifying guest code.
The [cycle-qualified stop contract](pc-stop-cycle.md) describes boundaries,
refusals and downstream post-recovery game-call evidence.

Add `--until-pc-visits N` to count repeated entries to the installed
286 dispatcher or a known Macintosh trap entry in a single cold run.
An unreachable count still returns the observed total, including zero.

Use `--until-pc-sequence ENTRY:CONTINUATION:ENTRY:CONTINUATION` to observe
several known PCs in order during the same Mac/286 run. It reports each matched
cycle and retains a partial prefix on failure. This is a sole stop predicate,
optionally filtered by `--until-pc-after`; intermediate observations contain
addresses and cycles only. See [ordered PC observations](pc-stop-cycle.md#observe-pcs-in-order)
for bounds, terminal-state exclusions and a ROM service example.

For disk entry, use `--until-mac-ram-steps START:LENGTH:COUNT` to stop just
after modeled CPU steps from the specified low-RAM range. Omit `--inspect`
and trace options when collecting only the numeric PC and step counts.
The [step predicate](pc-stop-cycle.md#mac-low-ram-step-counts) documents
overlay, fault, and interrupt limitations.

Both existing machines can record a bounded headless Y4M video, then use the bundled FFmpeg to make GIF, MP4 or PNG without relying on a system installation. See the [capture guide](headless-capture.md) for complete commands, bundle setup, timing and limits. The x64 profile is not implemented and cannot yet produce frames.

For a public low-memory field, combine a Mac PC stop and
`--mac-transfer-origin CYCLE --mac-transfer-memory ADDRESS:LENGTH`.
Only overlapping data reads and optional writes occupy the bounded history.
This keeps unrelated accesses from evicting the selected field. Literal bus
addresses are retained; RAM mirrors are not collapsed. See the
[transfer filter contract](mac-cpu-state.md#filtering-transfer-accesses).

Mac captures use PBM. PC captures use RGB PPM. EGA graphics capture is available, and `--ega-font PATH` enables a fixed 80×25 text snapshot using a caller-supplied 3,584-byte font. The [EGA reference](ega.md) defines layout and limitations. The [PC/AT profile](pc-at.md) describes 286 hardware and media.

For disk-boot investigation, `--mac-floppy-state 1` adds a side-effect-free
stopped IWM snapshot and six activity counters. It distinguishes internal
media/motor/track state, external selection, returned nibbles, unready or
disabled reads, steps, ignored writes and eject commands. The result is
labeled `modeled_iwm`; counters do not establish successful guest sector
decoding or boot. Original generated fixtures compare the observed and
unobserved run's cycles, registers, loaded RAM and framebuffer. See the
[floppy observation contract](mac-floppy.md#stopped-drive-observations).

For guest disk-error branches, `--mac-floppy-bad-checksum TRACK:SECTOR`
injects a persistent synthetic checksum error into one selected sector's IWM
read stream. The raw/DC42 input remains unchanged. Original guest fixtures
verify rejection and retry, nonmatching selection, and fresh-run recovery
with injection removed; they do not qualify a historical System Disk. The
[checksum-fault contract](mac-floppy.md#synthetic-sector-checksum-failures)
defines zero-based zone geometry and distinguishes altered returned nibbles
from guest-observed errors.

For a startup driver that retries, use `--mac-floppy-bad-checksum-once T:S`
to corrupt one returned nibble. The original boot fixture in
`tests/test_mac_floppy.py` checks its own rejection counter, reads the sector
again, and executes the recovered sector in that same boot.

Mac floppy images start write-protected. See the [Mac floppy notes](mac-floppy.md) for the private snapshot write path. Mac mouse edge spacing and the VBL guard are configurable delivery controls. The model and its timing have not been established against a physical Macintosh. An emulator run alone does not establish physical-hardware behavior or historical System 1 compatibility.

The checked Mac and PC fixtures live in local ClasSICK directories and are optional inputs to BootHush tests. Existing ClasSICK scripts retain their current interface. Update them when they should consume multiple ranges, readiness-relative schedules, or the 286 witness. Run `ctest` with `BOOTHUSH_CLASSICK_LIVE_ROM` set to the intended pinned fixture and inspect its explicit fixture result when verifying the Mac integration.

## Custom raster board

The optional [raster and DMA bridge](raster.md) extends the custom machine.
The existing v17 fixture, fixed Macintosh and 286 interfaces are unchanged.
Tools can use the catalog in `boards/raster-v18` and strict validation to distinguish installed
models from the command and result counters in run evidence.
