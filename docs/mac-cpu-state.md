# Stopped Macintosh CPU observations

## Exception vector at a stop

`--mac-exception-vector 1` adds a `mac_exception` object. For example, a
generated ROM that executes one illegal instruction and stops at the first
instruction of its handler reports:

```json
{"mac_exception":{"count":1,"last_vector":4,"entry_vector":4}}
```

`count` accumulates synchronous 68000 exceptions from reset. `last_vector`
is null until the CPU has stacked the exception frame and fetched the handler.
`entry_vector` gives the vector only at that delivery boundary. After the next
CPU step it returns to null, including when a branch lands on the handler
again. Reset, hardware IRQs and BootHush machine faults do not increment
the count. An unmapped handler fetch leaves the delivery incomplete.
The observer adds no guest register values, memory bytes or addresses.

The runner samples at the existing stop boundaries. In the current CPU timing
profile an odd data-word access can deliver vector 3 in zero modeled cycles.
A cycle-based PC stop can pass over that entry, then see a self-branch at the
same address. In that case the count increases and `last_vector` is 3 while
`entry_vector` is null. An instruction-count stop on the faulting RAM code
can sample the earlier boundary directly.

Use the same ROM, read-only disk, inputs and executable when comparing counts
at two stops. A larger count at the second stop establishes an intervening
delivery. A numeric `entry_vector` identifies how execution reached that
specific boundary. The option works with both `--until-pc` and
`--until-pc-sequence` and has no stop condition of its own.

On 2026-11-23 the two Windows active-profile builds produced SHA-256
`03e611545c3ece7c98a66a6dd3a1014a93fde675f94a8f03523c6a2130bed6cb`.
The build inputs and test log are in
`C:/Repos/.task-temp/boothush-mac-exception-20261123-b/`.
With `BOOTHUSH_EXE` set to that executable, the following command in
`tests/` passed 45 tests and skipped two optional external-fixture cases.

```powershell
python -B -m unittest -v test_mac_exception_vector test_pc_sequence test_mac_cpu_state test_boot test_pc286
```

Generated ROMs exercise address error, illegal instruction and Line A at a
shared handler, an ordinary jump after RTE, successive exceptions, an
incomplete handler fetch, and VIA interrupts with valid and odd vectors.
Each successful observation was also run with the option omitted and the
rest of the JSON compared, including the cycle count and PC.

## Reads leading to a PC stop

`--mac-transfer-origin START_CYCLE` works with a Macintosh `--until-pc`
or `--until-pc-sequence` stop. Choose the cycle of the instruction at which
the observation should begin. The first CPU step starting at or after that
cycle is step 1. This generated example loads a longword from RAM address
0x580 at step 1, then reaches the destination by jumping through an address
register at step 2.

```json
{"from_cycle":100,"steps":2,"kind":"jmp_indirect","reads":[{"step":1,"address":1408,"width":2},{"step":1,"address":1410,"width":2}],"dropped":0}
```

The `mac_transfer` field holds this object at a successful PC stop. A stop
before the observation starts has zero steps, empty reads and a null kind.
An unreached target, timeout or machine fault yields a null object.

| Field | Interpretation |
| --- | --- |
| `kind` | The final CPU step at the stop. Jumps and calls distinguish `jmp_direct`, `jmp_indirect`, `jmp_pc_relative` and their `jsr_` counterparts. Other classes are `rts`, `rte`, `rtr`, `bsr`, `branch`, `exception`, `interrupt` and `other`. A conditional branch can fall through. |
| `reads` | The last 32 successful CPU data-space bus reads in time order. Rows contain only the relative step, logical bus address and width in bytes. A 68000 longword produces two word reads. Stack and vector-table accesses are included. Instruction fetches and PC-relative operands fetched in program space are excluded. |
| `dropped` | Number of earlier data reads omitted from the observation. |

With `--mac-transfer-writes 1`, the same object includes `writes` and
`writes_dropped`. They describe the last 32 successful CPU data-space writes
in chronological order, using the same step, logical address and byte-width
fields. The write ring has its own capacity. Stack pushes and exception
frame writes can appear. The report omits the values written.

The observer reuses the CPU's prefetch queue and function-code pins. It
performs no guest bus access of its own. Read addresses and step order can
establish that a slot was accessed during the interval. They cannot prove
which read supplied a register used in a later instruction. For an IRQ
handler with an odd address the CPU can deliver an address error and execute
the first handler instruction in one step. Such a mixed step is `other`.
A delivery that consumes zero modeled cycles can be followed by a handler
step before the PC stop samples again. In this case, the last-step class
describes that handler step, with the vector reads grouped under an earlier
step number.

On 2026-11-24, two Windows active-profile builds matched at SHA-256
`9615e7142b3e5e78a71090302dac8d8b09c638d21881f0d7c81677d2e27228a6`.
The input hashes, commands and test output are retained under
`C:/Repos/.task-temp/boothush-transfer-origin-20261124-a/`.
Set `BOOTHUSH_EXE` to the built executable and run from `tests/`:

```powershell
python -B -m unittest -v test_mac_transfer_origin test_mac_exception_vector test_pc_sequence test_mac_cpu_state test_boot test_pc286
```

53 tests passed, with two optional fixture skips. The authored zero-target
case read an unrelated byte, loaded a longword from a different RAM slot and
called through an address register. The observer distinguished the two reads
by step and classified the final call. The suite also verified stack reads
at RTS, RTE and RTR, exact window edges and chronological retention on overflow.

## Filtering transfer accesses

`--mac-transfer-memory ADDRESS:LENGTH` requires `--mac-transfer-origin` and
the same Macintosh PC-stop predicate. Supply a nonempty range entirely within
the 24-bit bus. One range is supported; duplicates and overflow are refused.
An access is retained if any byte overlaps the half-open range. A partially
overlapping word remains a complete word event with its original address.
Addresses are literal bus addresses: mirrored RAM aliases are distinct.

The optional `memory_filter` object reports `address` and `length`. Only
matching accesses consume the separate 32-event read/write rings, so `dropped`
and `writes_dropped` count matching events lost to those rings. CPU step counts
and final transfer classification still cover the entire cycle window. The
filter does not prevent a bus access, read device contents or alter execution;
no accessed values appear in this diagnostic. Omitting it keeps the prior
output and retention behavior.

For example, `--mac-transfer-memory 0x220:2 --mac-transfer-writes 1` selects
the two literal low-memory bytes at $0220 during an already specified window.
This is an emulator observation, not proof of a guest service or hardware fidelity.

### Verification, 2026-12-11

The active-profile twins at `ports-20261211-a/boothush-twins-final` under
the external task-output directory match SHA-256
`b1bc722406ee0fb0d4eb62721f7d823a25fa37bee61b60e9c5a0c1287481a489`.
The builder pins source/tool identities and retains the existing x64 media
archive unchanged. The checkout's earlier CMake/x64 work remains outside this
change. This is an active-profile build, not a source-complete distribution.
An earlier twin attempt differed because the CLI help changed between its two
builds; it was rejected. The fresh final pair passed the source-stability check.

From `tests`, with `BOOTHUSH_EXE` set to the final twin, the six-module command
above ran 59 tests: 57 passed and two optional ClasSICK fixtures were skipped.
Two new filter methods check partial-word overlap, exact byte boundaries,
unrelated-read overflow, empty results, malformed ranges and duplicate options.
Filtered and unfiltered runs have identical remaining JSON results. Logs remain
in `ports-20261211-a/boothush-tests.log` outside Git.

The same executable passed Tilt's title-state checks across 114,838 CPU steps
and its 15 gameplay scenarios. ClasSICK's paired SetApplBase controls and
selected-disk observations use it as well; each project owns its detailed receipt.

## Register snapshot

`--mac-cpu-state 1` adds one `cpu` object to the normal Mac JSON result:

```json
{"pc":4194560,"sr":9984,"d":[0,0,0,0,0,0,0,0],"a":[0,0,0,0,0,0,0,16384]}
```

This is an illustrative layout, not a captured result. `d` lists D0-D7 and
`a` lists A0-A7 as unsigned 32-bit values; `sr` is the complete 16-bit status
register. `pc` is the stopped instruction-boundary PC. A7 is the currently
active stack, not both supervisor and user stack pointers. No prefetch,
microinstruction or exception-internal state is claimed. Invalid values and
duplicate options are refused; the option belongs only to the Mac runner.

```powershell
& $bh --machine mac128k --rom $rom --cycles 1000000 --timeout-ms 5000 --until-pc $ownBoundary --mac-cpu-state 1
```

Every command resets the guest. To compare two boundaries, repeat the same
image, executable, configuration and scheduled inputs with the two stops.
Check both actual stop results and cycles; a timeout or unreached boundary
is not a successful observation. Input schedules can be timing-sensitive.

The C API `mac128k_read_cpu_state(machine, state)` rejects null pointers and
copies the CPU's existing public register getters. It does not execute an
instruction, read a device, modify registers or alter emulated timing. Call
it only when the machine is stopped; concurrent access is not supported.
Moira remains the separately licensed CPU dependency. Only its public getter
interface was needed for this adapter; this is not an independent CPU model.

## Verification, 2026-11-16

The source change is based on `60a4cc85e06ed3baa21eb301daeb1f5fce53b2aa`.
The active-profile twin build is retained outside Git in
`C:/Repos/.task-temp/boothush-cpu-state-active-20261116-a/report.json`.
Both executable copies have SHA-256
`a4c51633e9ee1a2a935eae270f54959d2d72f5ea3f6bd8c5a085264904d0edd7`.
The report pins source inputs, compiler and exact commands. It reuses the
previously built paused x64 archive without developing or rebuilding that lane.

With `BOOTHUSH_EXE` set to that executable, from `tests`:

```powershell
python -B -m unittest test_mac_cpu_state test_mouse_witness_cli test_cpu_mask_probe test_pc286 test_pc286_devices test_pc286_pair_canvas
```

50 tests ran: 48 passed, two optional external-fixture cases skipped.
`focused-tests.log` in that build directory retains the result. Three new
test methods exercise all 16 register sentinels, PC, five SR/CCR/IPL patterns,
malformed options and PC refusal. An observed/unobserved pair compares the
entire remaining JSON and frame bytes. Fixtures are original instruction
sequences, not Apple code. Default output remains unchanged.

Downstream canonical receipts live in
`C:/Repos/ClasSICK-0.97/docs/development/windows-m68k-toolchain-20261114.md`
and `C:/Repos/Not-Super-Tilt-Bro/docs/native-call-preservation.md`.
They identify actual ROMs, native compiler contracts, registers, stack checks,
deliberately corrupted controls and limits. Those results establish their
sampled software behavior within BootHush, not physical hardware, full OS or
game compatibility, or release qualification.
