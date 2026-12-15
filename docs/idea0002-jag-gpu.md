# Atari Jaguar TOM scalar GPU

Board v13 can release a Jaguar GPU program from the 68000. The GPU is an
independent processor with 4 KiB of shared local RAM. The 68000 selects an
entry point and starts each run. The program must explicitly stop itself.
Processor execution uses the locked clock and guest-supplied firmware.

The [TOM GPU register reference](https://asterick.github.io/jag-docs/tom/gpu.html)
describes start, stop, endian selection and the local bus. The
[RISC instruction table](https://asterick.github.io/jag-docs/reference/risc-instruction-set.html)
gives the opcode, operand order, immediate representation and flags.

| Physical address | Interface |
| --- | --- |
| 0xF02100 | G_FLAGS reads expose Z, C, N in bits 0, 1 and 2. |
| 0xF0210C | G_END accepts 7 or 0x00070007 to select big-endian I/O, pixel and instruction order. |
| 0xF02110 | G_PC accepts an even entry point in local RAM while idle. Every start needs a fresh write. |
| 0xF02114 | G_CTRL reads expose version 2 and GPUGO in bit 0. A host write of 1 starts execution. An internal GPU STORE of 0 stops it. |
| 0xF03000 through 0xF03FFF | Shared RAM. The GPU fetches 16-bit instruction words and uses aligned 32-bit loads and stores. |

Host control transfers accept aligned long words or two successive
big-endian 16-bit halves. A high-half write alone cannot start the GPU.
Program code and data survive a stop, as does the register file. G_PC
after a stop is diagnostic only. Reprogram it before the next start.

The scalar decoder implements ADD, ADDQ, SUBQ, AND, OR, NOT, MULT, SHLQ,
SHRQ, SAT8, MOVE, MOVEQ, MOVEI, LOAD, STORE and NOP. MOVEI consumes its
low halfword first. STORE encodes the address register in the first field
and the data register in the second. Quick shifts and arithmetic interpret
a zero count field as 32. SHLQ encodes 32 minus the count. Unknown
instructions and invalid accesses cause a fault.

Each accepted instruction costs one modeled issue cycle, except MOVEI
and local LOAD which each cost three. This is a functional subset. It
omits pipeline interlocks, bus contention, external transfers, interrupts,
the second register bank, vector operations, the blitter and display.
The scheduler parks a halted core until release. A standalone call to
`step()` while stopped returns a 64-cycle wait and accounts for it
separately from execution cycles. Neither case retires an instruction.

Build `boothush_jag_gpu_test` and run
`ctest --test-dir out/guest -R '^board_jag_gpu$' --output-on-failure`.
The test drives both host transfer widths, executes a literal local
program, checks flags and shift edges, restarts after a self-stop and
rejects unsupported operations and out-of-range accesses.
