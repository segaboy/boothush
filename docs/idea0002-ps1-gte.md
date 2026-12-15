# R3000A local GTE subset

The custom board can wire a PlayStation GTE to the R3000A through its
32-bit COP2 register interface. This is a command-driven unit. The parent
CPU schedules each command, so counting a second independent clock stream
would double-count the work. The v10 and v11 profiles have no such wiring.
An unwired core and the big-endian VR4300 continue to fault on COP2.

The [PSX-SPX GTE reference](https://psx-spx.consoledev.net/geometrytransformationenginegte/)
documents the COP2 encodings, saturation rules, transfer delay and GPF
command. This independent implementation covers a small color-vector path.

| Instruction | Behavior |
| --- | --- |
| MTC2 / MFC2 | Access RGBC (6), IR0–3 (8–11), RGB0–2 (20–22) and MAC1–3 (25–27). IR writes truncate to 16 bits and reads sign-extend. |
| CFC2 | Read the error flags at control register 31. |
| GPF | Function 0x3D multiplies each signed IR component by signed IR0. Bit 19 selects a 12-bit arithmetic right shift. Bit 10 selects the zero lower bound for IR saturation. |

GPF writes the three MACs, independently saturates IRs and eight-bit color
channels, copies the RGBC code byte and advances the RGB FIFO. Flag 31
excludes IR3 and color clipping. Each command takes five synchronous
cycles on the parent modeled clock. Transfers take two cycles. MFC2 and
CFC2 expose the previous GPR value to one subsequent instruction, and
an intervening GPR write to that destination wins. No CP0 status enable,
instruction overlap, memory transfers, interrupts, other GTE commands
or full pipeline hazards are modeled. Unsupported forms fault.

Run `ctest --test-dir out/guest -R '^board_gte$' --output-on-failure`
after building `boothush_gte_test`. Tests check disabled profiles, opcode
and register rejection, both shift modes, signed readback, load delays,
saturation flags, FIFO movement, cycle accounting and reset behavior.
