# Cycle-qualified instruction stops

`--until-pc ADDRESS --until-pc-after CYCLE` stops at the first instruction/CPU
step boundary whose physical PC matches and whose absolute modeled cycle is
at least CYCLE. It works on Mac128K and PC286. It does not pause at CYCLE if
the PC differs, count calls, change input timing, or modify the guest. Every
run still resets the guest; use identical images and input schedules when
comparing two boundaries. NES does not accept this new option.

CYCLE is an unsigned integer, including zero, no greater than `--cycles`.
The option requires `--until-pc` (or the ordered sequence below) and cannot
repeat, including repeated zero.
The default is zero, retaining the existing stop behavior. Normal cancellation,
fault, timeout, halt, replay and cycle limits remain. An unreached PC returns
the existing unsuccessful predicate result. At a matching cycle-limit boundary,
the existing condition-before-budget ordering still applies.

For a before/after call check, first find the desired call after a chosen
cycle. Use that observed before-call cycle as the lower bound for the return
PC run; this avoids selecting a previous iteration's return. Confirm the
actual stop, register/stack/frame state, and call order.

## Count visits to a known PC

For Mac128K and PC286, `--until-pc ADDRESS --until-pc-visits N` stops on
the Nth eligible CPU boundary at the supplied address. A loop can visit the
same address multiple times. With `--until-pc-after CYCLE`, counting begins
at that cycle, inclusively. N is a positive unsigned 32-bit count. The
ordinary PC stop retains its original first-match behavior and output.

The optional JSON object `pc_visits` contains `address`, `target`, `count`,
`first_cycle` and `last_cycle`. The cycle fields are zero until the first
match. The count includes a matching reset boundary. Live input polling
at the same cycle counts once. A terminal fault or 286 halt adds no visit,
even if HLT leaves the PC pointing at the requested address. Partial counts
are reported when the guest halts or exhausts its budget. A matching visit
observes a CPU boundary before execution and does not establish that the
instruction there completed. Only the address and cycle clock are sampled.

For example, an installed 286 workload can stop on its third entry to a native
dispatcher by passing `--until-pc $DispatcherPC --until-pc-visits 3`.

## Observe PCs in order

`--until-pc-sequence A:B:C` observes one ordered sequence within a single
Mac128K or PC286 run. Supply 1–32 colon-separated unsigned 24-bit addresses
(decimal or `0x` hexadecimal). The next expected address matches the first
eligible CPU boundary at that PC; unrelated boundaries are ignored without
resetting earlier progress. At most one sequence entry matches each distinct
modeled cycle, so adjacent repeated addresses require later visits. A reset
boundary may count. Terminal faults and 286 HLT do not add a match. Addresses
use the selected profile's normal `pc` value; this does not normalize aliases.

For example, after determining the addresses in your own ROM, require two
service entries and their caller continuations in one run:

```powershell
$sequence = ('0x{0:x}:0x{1:x}:0x{0:x}:0x{1:x}' -f $ServicePC, $ContinuationPC)
& $exe --machine mac128k --rom $rom --floppy $disk --cycles 4000000 --timeout-ms 5000 --until-pc-sequence $sequence
```

This is the sole stop predicate: do not combine it with `--until`, `--until-pc`,
`--until-pc-visits`, `--until-post` or `--until-mac-ram-steps`. Optional
`--until-pc-after CYCLE` ignores all earlier boundaries, inclusively enabling
matching at CYCLE and later. Its existing unsigned32/budget bound applies.
The list option cannot repeat. NES does not accept it.

The optional JSON `pc_sequence` object has `addresses` (the whole request),
`count` (matched prefix length), and `cycles` (one absolute modeled cycle per
matched entry). Unmatched entries have no cycle value. Successful completion
reports `condition_met`, stops before executing the last matching address,
and retains normal final-state output. A halt, fault, cancellation, timeout or
cycle limit retains the matched prefix and the usual unsuccessful exit code.
Condition-before-cycle-budget ordering remains unchanged. No guest bytes or
register snapshots are collected at intermediate points; `--mac-cpu-state 1`
still describes only the final stopped state.

This checks ordering of PC observations, not instruction retirement, exact
call/return pairing, absence of intervening calls, or physical execution.
Repeated stopped-CPU dispatch boundaries with advancing modeled cycles can
count. It neither resumes another process nor substitutes for assessing the
guest's result. Original Mac call/return and 286 CALL/RET fixtures in
`tests/test_pc_sequence.py` cover repeated addresses, reset, ordering, inclusive
thresholds, partial progress, budget equality and terminal HLT exclusion.

The 2026-11-22 active-profile twins in
`C:/Repos/.task-temp/boothush-pc-sequence-20261122-a` are byte-identical,
SHA-256 `20c4e0e49372554e43c1409704ff51b54aca7f285cb93685dc5bb6c808905569`.
`report.json` records before/after build inputs and commands (report SHA-256
`da7ac465c39e43af2dcd619366589921f8c65461f04119707fb3f63be25e0366`).
These rebuild the active profiles while retaining the pinned x64 media archive;
the unrelated pre-existing CMake/x64 working changes were preserved. This is
not a source-complete distribution build or physical/proprietary-media test.
`tests.log` records 66 cases: 62 passed, two unsupplied optional fixtures and
two explicitly disabled long-run cases skipped. Test inputs are hashed before
and after in that directory. Reproduce from `tests` with `BOOTHUSH_EXE` set:

```powershell
python -B -m unittest -v test_pc_sequence test_run_controls test_mac_cpu_state test_pc286 test_boot test_long_cycles test_mac_ram_alias
```

## Verification, 2026-11-16

See also the Mac low-RAM step predicate below for observing execution after a
disk loader transfers control.

Original Mac and 286 looping fixtures verify ignored early visits, zero/default
equivalence, inclusive thresholds and a changing guest counter. Mac also checks
full stopped-state equality against an ordinary cycle-budget control, and an
unreachable later PC. Invalid, missing, repeated and out-of-budget arguments
are rejected. No external ROM is needed.

Active-profile twins in
`C:/Repos/.task-temp/boothush-pc-after-active-20261116-a/report.json` have
SHA-256 `8860227d991a6c6d252815019c2458a1b0af3cae49306ce43e7fdaff5dd04e3b`.
The source/tool hashes and commands are retained there. As in the existing
active-profile build, the paused x64 archive is linked unchanged; this is
not a source-complete distribution build. No x64 work was resumed.

`focused-tests-final.log` in that directory records 60 tests: 58 pass and two
optional fixture cases skip. The initial run exposed a test expectation error:
an unmet PC predicate correctly exits 1 at the cycle limit; the assertion was
corrected, with no implementation change. Reproduce from `tests` with
`BOOTHUSH_EXE` set to the twin:

```powershell
python -B -m unittest test_run_controls test_mac_cpu_state test_mouse_witness_cli test_cpu_mask_probe test_pc286 test_pc286_devices test_pc286_pair_canvas
```

The port independently verifies two movement calls after both players have
jumped out of side-attack recovery, plus ten existing call sites and three
bad-callee controls. See its `docs/recovery-jump-evidence.md`. ClasSICK's fresh
286 session and Mac paired comparison are recorded in
`C:/Repos/ClasSICK-0.97/docs/development/input-followup-20261116.md`.
These are software observations, not physical timing, a complete game, or
paired-release qualification.

## Mac low-RAM step counts

`--until-mac-ram-steps START:LENGTH:COUNT` returns after the requested
number of modeled CPU steps that begin inside the half-open range
`[START, START + LENGTH)`. Use it to check a disk loader's transfer of
control when only addresses and counts should be collected. Choose the
known entry address and a length of two for a single aligned 68000 entry PC.
The regular `pc` field is the next CPU boundary after the last step.
For example, this observes one step at guest address 0x100c:

```powershell
& $exe --machine mac128k --rom $probe --floppy $disk --cycles 4000000 --timeout-ms 5000 --until-mac-ram-steps 0x100c:2:1
```

Only low RAM within 128 KiB counts, with the reset ROM overlay disabled.
Time in ROM, including the low-address ROM alias during reset, contributes
zero. Visits can recur across branches or returns. `mac_ram_steps` records
the requested address, length and target, the number of matching CPU steps
started and returned, and the first and last matching starting PC. Those PC
fields are zero until the first match. The observation reads no guest bytes.
The count is at CPU dispatch boundaries and can include exception processing
or repeated stopped-CPU steps. It cannot establish that a particular opcode
retired. A modeled bus fault or CPU halt during a matching step stops the
run before that step counts as returned. A missed target reports the normal
unsuccessful run status and partial counts. Choose this as the sole stop
predicate. Cycle and wall-clock limits still apply.

The original raw disk fixture in `tests/test_mac_floppy.py` reads an
executable sector into RAM. After a transient checksum fault, the first
entry step returns with PC eight bytes past its start. A persistent checksum
fault leaves zero matching steps. The CPU fixtures also exercise range exits,
later re-entry, a synchronous fault, and the low-address ROM overlay. Healthy
stops match the complete CPU state and modeled cycle of ordinary PC stops.

The 2026-11-19 active-profile twins under
`C:/Repos/.task-temp/boothush-ram-step-20261119-a` produced executable
SHA-256 `c709c7f10b5f8e2a908cc2f06a74192269073dda52e8aa4f7d23a80dac89ac28`.
The directory contains `report.json` with build inputs and `tests.log`
with 88 passed cases and two optional fixture skips.
