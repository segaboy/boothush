# Board projects and device guides

See [custom machines](machines.md) to assemble a board or the [operator guide](idea0002-operator-guide.md) for fixed guest contracts.

## Tideworks

**[Tideworks](https://github.com/segaboy/Tideworks)** is the independent
three-stage game for the locked v10 board. Build it in a sibling checkout.
Its Windows package uses **Space** to jump and **E** to interact. The
[board monitor](board-activity.md) shows live CPU and bank activity
beside the 4:3 game. F2 toggles the display. For v10 guests with a pitch
control, [`--look-controls`](idea0002-operator-guide.md#vertical-look-on-v10)
enables keyboard and drag input for looking up and down. Default replay masks are unchanged.
The [original two-stage guest](idea0002-tideworks.md) stays in this
repository as a frozen compatibility fixture for the v8-v10 tests.
Develop new levels, guest features, art and music in Tideworks.

For an exact 16:9 Windows client with a 4:3 game and a 4:9 panel, enable
[`$panel.details`](board-activity.md#wide-view) in the dashboard labels.
This adds guest jobs, GPU counters, memory traffic and the full CPU roster.
Use `--gamepad` with `--play-window` to opt into focused XInput controls.

## Graphics and scheduling

See the [PS1 GTE register subset](idea0002-ps1-gte.md) for the
R3000A's opt-in COP2 color path and its modeling limits.
The [Jaguar TOM scalar GPU](idea0002-jag-gpu.md) runs local programs
started by the 68000 on v13. The [scalar RSP](rsp.md) runs from
separate IMEM and DMEM. The v12 and v13 contracts add shared SH-2 pages
for both secondary processors. Their full-board locks retain the v10
instance IDs. Neither a registered interface nor a clock advance proves
that a chip returned a useful result.
The v14 [32X display](idea0002-32x-vdp.md) adds a keyed direct-color
window from two guest-controlled framebuffer banks.
The v15 [Saturn VDP1](idea0002-saturn-vdp1.md) draws RGB555 sprites
from guest command lists. Its shaded, double-buffered layer sits between
the PS1 and 32X layers in the 640x480 composite.
The v17 [Saturn VDP2 bitmap](idea0002-operator-guide.md#saturn-bitmap-background-on-v17)
adds a scrolling direct-color layer between PVR2 scanout and the PS1 scene.
The [PS1 GPU](idea0002-ps1-gpu.md) accelerates indexed opaque and solid
spans while preserving masked writes and observed memory traffic.
The v16 [PowerVR2 tile renderer](idea0002-pvr-tiles.md) accepts
guest polygon lists through an ARM FIFO or the board's VRAM DMA path.
Its keyed RGB565 layer sits above the PS1 scene and below Saturn sprites.
See [PVR2 windows and submission](idea0002-operator-guide.md#powervr2-rendering-on-v16)
for the register and memory layout. The [headless performance checks](idea0002-operator-guide.md#checking-scheduling-and-video-optimizations)
cover clock arbitration, video writes, indexed PS1 textures and the RGB565 overlay.

## Guest evidence and music

For the experimental multi-console board, see the [operator guide](idea0002-operator-guide.md)
and [qualification record](idea0002-progress.md). Configure a fresh build with
`-DBOOTHUSH_GUEST_ONLY=ON` to run these guests exclusively through BootHush.
The custom machine has its own lock, guest image and evidence contracts.
The v7 Sluice guest uses a [compiled ARM visibility worker](../ports/quake-idea0002/ST018-PVS.md)
to control a gate and a change in [Undertow](idea0002-music.md), an
original looping score. Six sound CPUs and a 68000 play 36 sources.
BootHush captures separate stems and a gain-adjustable mono mix.
The [long scene test](idea0002-music.md#run-through-the-loop)
checks the return to the gate theme. The optional `--coalesce-polls`
trace mode counts repeated input and sound-port reads.
