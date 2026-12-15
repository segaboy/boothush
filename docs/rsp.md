# Custom board scalar signal processor

IDEA-0002 v13 pairs a big-endian VR4300 producer with a separate
`n64.rsp` execution context. Its `n64_rsp_scalar` backend retires
instructions supplied by the guest image. There is no built-in job,
microcode or reply. Earlier contracts retain their previous RSP status.

| Master | Address | Target |
| --- | --- | --- |
| VR4300 | `0x04000000..0x04000fff` | Shared DMEM |
| VR4300 | `0x04040010..0x04040013` | SP_STATUS, big-endian register |
| RSP | PC `0..0xffc` | Instruction fetch from the 4 KiB IMEM image |
| RSP | Scalar data addresses | 4 KiB DMEM, mapped at local bus offset `0x1000` |

Reset loads the entry PC and sets HALT. A producer can write data before
writing command 5 to SP_STATUS. The byte at register offset 3 carries
the low bits. A program ending in BREAK latches BROKE and HALT, and the
next release resumes at the following instruction. A convenient cyclic
program puts J 0 and a delay-slot NOP immediately after BREAK. A producer
can read HALT before consuming results. Program counters and scalar data
addresses wrap independently at 4096 bytes. Halfword and word transfers
use consecutive bytes in big-endian order, including across the boundary.

| Bit | Read flag | Write command |
| --- | --- | --- |
| 0 | HALT | Clear HALT |
| 1 | BROKE | Set HALT |
| 2 | Zero | Clear BROKE |

Setting both HALT command bits preserves the current HALT state. Other
commands fault. This interface omits interrupts, DMA, semaphore, signals,
single stepping and CPU access to the PC. Program installation uses the
image loader. The custom mapping does not provide the N64 memory system.

## Instruction coverage

* Scalar ALU includes fixed and variable SLL, SRL and SRA, arithmetic
  ADD(U), SUB(U), ADDI(U), logic AND, OR, XOR, NOR, ANDI, ORI, XORI, LUI
  and comparisons SLT(U), SLTI(U). Arithmetic wraps without exceptions.
* BEQ, BNE, BLTZ, BGEZ, BLEZ, BGTZ, J and JR have one delay slot. Nested
  branches fault. BREAK halts execution. No link branches are implemented.
* LB, LBU, LH, LHU, LW, SB, SH and SW use the local data bank only.
* The backend has no vector engine, COP0, HI/LO, multiply or divide.
  Unsupported opcodes fault with the instruction address and word.
* One cycle per retired scalar instruction is a scheduling estimate.
  The board omits halted RSP instances from dispatch. In standalone
  core tests a halted step advances the configured standby interval
  without retiring instructions.
  This model omits pipeline stalls, pairing and hardware timing.

Reference for the scalar instruction formats and SP_STATUS command bits
is the [SGI RSP Programmer's Guide](https://ultra64.ca/files/documentation/silicon-graphics/SGI_Nintendo_64_RSP_Programmers_Guide.pdf),
particularly chapter 4 and the scalar instruction reference. The
[N64 development notes](https://github.com/mikeryan/n64dev/blob/master/docs/n64ops/rcp.txt)
give additional context for the split instruction and data banks.

## Component regression

From the source root with a C++20 compiler in PATH, use an isolated
temporary directory for the test executable.

```powershell
clang++ -std=c++20 -Wall -Wextra -Werror -static -Isrc tests/test_board_rsp.cpp -o "$env:TEMP\test_board_rsp.exe"
& "$env:TEMP\test_board_rsp.exe"
```

The embedded synthetic program handles all 256 input bytes. The test
also checks halt and resume in a delay slot, no retirement during
standby, DMEM endianness and wrap, IMEM wrap, unsupported control bits
and instructions, and reset after a fault. It exercises the core through
memory callbacks in isolation from the board scheduler.
