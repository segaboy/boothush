# Measuring cycles outside a guest's idle loop

In the [dashboard labels](board-activity.md), supply the instruction address
where a processor starts polling and the first address past its polling loop.
For example, a Z80 program waiting for a mailbox at addresses 32 through 42
could use these labels.

```json
{
  "$panel": {"details": true},
  "genesis.cpu_z80a": {
    "system": "Genesis", "name": "Z80A", "role": "Audio",
    "idle_begin": 32, "idle_end": 43
  }
}
```

Use integer addresses from the guest's current build, including its load
origin. Each active processor can declare one half-open range. Both fields
must be present and satisfy `0 <= idle_begin < idle_end <= 4294967296`.
Update the addresses whenever the code moves.

For each completed dispatch, BootHush charges the selected processor's
modeled cycle delta, including memory wait states, to `idle_cycles` if the
instruction starts within that range or `non_idle_cycles` otherwise.
`--activity-json` reports both totals and the configured bounds under the
processor ID. Clock adjustments made outside dispatch, such as releasing a
gated CPU, do not contribute to either total.

When the wide overview has space below the memory rows, it shows each
profiled processor's modeled MHz and the percentage of counted cycles
outside its loop since the previous frame publication. The first interval
includes boot. A publication made inside a store precedes completion of that
instruction, which counts toward the following interval. A dash means
there were no completed cycles to measure.

The graph spans 60 guest-time buckets of 50 ms each. The newest bucket is
on the right. Each publication contributes its interval's cycle totals to
its current bucket. Empty buckets stay blank. The scale runs from 0 to 100
percent, with a one-pixel minimum for any positive share.

This measure depends on the supplied polling range. Other waits, unmarked
polling loops and initialization count as non-idle. The result cannot establish
useful work, physical CPU utilization or host processor load.

## Accelerating polling loops

By default a label only measures cycles. On a headless custom board,
`--warp-idle --idle-labels labels.json` reads the idle addresses above
without requesting the dashboard. Alternatively pass
`--warp-idle --idle-range genesis.cpu_z80a:32:43`. Repeat `--idle-range`
for other processors. All named processors must be active. Provide
`--ticks`, `--timeout-ms` and a shared `--until-us` deadline for comparisons.

Mark only short loops that wait for an external change. The 68000, Z80
and ungated extra processors can settle after 16 consecutive instructions
inside their declared range without writes, reads with side effects or
observed writes from another processor. BootHush can then advance their
clocks while charging skipped cycles to the idle total. The next scheduled
event, a possible change from another processor or the next tick of a
polled 60 Hz counter bounds the jump. Inputs and observed writes break
the wait. Polling the microsecond timer prevents a jump.

An idle 68000 loop that only reads immutable boot ROM and the 60 Hz
clock can advance to its next timer or input boundary even while a worker
is busy. Reading ordinary RAM or a device cancels that optimization. A
worker may follow the primary timer boundary when its readable windows
are isolated from other writers. Possible shared writes, unsupported
devices and aliases keep the conservative scheduling barrier.

Do not label delay loops with register countdowns, arithmetic work or
code whose result depends on how many times a loop runs. The scheduler
cannot prove that a supplied range is safe. A bad range can change the
outcome even when the guest never faults. Check `warp.jumps` and
`warp.cycles` for actual use, then compare inspected bytes with an
ordinary run at the same guest time. Instruction totals, poll counts,
trace rows and exact wake timing may differ. Leave warp off when testing
those properties. Use [media skipping](cli-reference.md#headless-custom-board-checks)
separately when the test only needs guest state.
