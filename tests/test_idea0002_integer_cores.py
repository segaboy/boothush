"""Original integer and delay-slot guests, run only on BootHush custom boards."""
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / "boards" / "idea0002-full-v5.lock.json"
SH4 = "dreamcast.cpu_sh4"
ARM = "snes.addon_st018"
PS1 = "ps1.cpu_r3000a"
N64 = "n64.cpu_vr4300"
SH2 = "saturn.cpu_sh2_master"
# Bank, byte order, entry point and native opcode width.
PROFILES = {
    SH4: ("dreamcast.main_ram_16m", "<", 0x0c000000, "H"),
    SH2: ("saturn.work_ram_high_1m", ">", 0x06000000, "H"),
    ARM: ("snes.st018_ram_16k", "<", 0, "I"),
    PS1: ("ps1.main_ram_2m", "<", 0, "I"),
    N64: ("n64.rdram_4m", ">", 0, "I"),
}


class IntegerCoreTests(unittest.TestCase):
    def run_guest(self, cpu, code, count=1, fault=None, overlay=None):
        bank, order, base, encoding = PROFILES[cpu]
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as td:
            path = Path(td)
            (path / "guest.bin").write_bytes(struct.pack(order + encoding * len(code), *code))
            image = {"target_id": bank, "path": "guest.bin", "offset": 0}
            if cpu == SH4:
                image.update(sh4_entry=base, sh4_sp=base+0x800, auto_start=True)
            else:
                image.update(cpu_id=cpu, entry_pc=base, init_sp=base+0x800)
            manifest = {"images": [image], "board_lock_sha256": json.loads(
                LOCK.read_text(encoding="utf-8"))["lock_sha256"]}
            (path / "images.json").write_text(json.dumps(manifest), encoding="utf-8")
            cmd = [os.environ["BOOTHUSH_EXE"], "--machine", "custom", "--board", str(LOCK),
                   "--images", str(path / "images.json"), "--ticks", "64", "--timeout-ms", "5000",
                   "--inspect-bank", f"{bank}:0x800:{4 * count}"]
            if overlay:
                cmd += ["--overlay", f"{bank}:{overlay}"]
            run = subprocess.run(cmd, capture_output=True, text=True, timeout=10,
                                 creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            self.assertEqual(run.returncode, int(fault is not None), (run.stdout + run.stderr)[:600])
            result = json.loads(run.stdout)
            self.assertEqual(result["status"], "cpu_fault" if fault else "tick_limit")
            self.assertEqual(list(result["masters"]), [cpu])
            if fault:
                reason, offset = fault
                self.assertEqual(result["fault"]["code"], reason)
                self.assertEqual(result["fault"]["pc"], base + offset)
                self.assertEqual(result["masters"][cpu]["instructions"], offset // struct.calcsize(order + encoding))
            raw = bytes.fromhex(result["inspections"][0]["bytes"])
            return struct.unpack(order + "I" * count, raw)

    def test_sh_double_length_signed_and_unsigned_products(self):
        # (-1)*2 and (2**32-1)*2 have the same low word but distinct high words.
        code = [0xe1ff, 0xe202, 0x312d, 0x030a, 0x041a, 0x1f30, 0x1f41,
                0x3125, 0x030a, 0x041a, 0x1f32, 0x1f43, 0xaffe, 0x0009]
        for cpu in (SH4, SH2):
            with self.subTest(cpu=cpu):
                self.assertEqual(self.run_guest(cpu, code, 4), (0xffffffff, 0xfffffffe, 1, 0xfffffffe))
        self.assertEqual(self.run_guest(SH4, code, 4, overlay="0:03e1"), (0, 6, 0, 6))

    def test_sh4_slot_rejection_and_valid_slot(self):
        # A normal delay slot executes once. A nested branch or PC-relative load is illegal.
        self.assertEqual(self.run_guest(SH4, [0xe100, 0xa001, 0x7101, 0x7102, 0x1f10, 0xaffe, 9]), (1,))
        for slot in (0xa000, 0x8900, 0x9100, 0xd100, 0xc700):
            with self.subTest(slot=hex(slot)):
                self.run_guest(SH4, [0xa000, slot, 0xaffe, 9], fault=("sh4_illegal_delay_slot", 2))
        self.run_guest(SH4, [0x8d01, 0x9100, 0xaffe, 9], fault=("sh4_illegal_delay_slot", 2))
        self.run_guest(SH2, [0xa000, 0x000b, 0xaffe, 9], fault=("sh2_illegal_delay_slot", 2))

    def test_arm_conditional_signed_overflow_and_carry(self):
        code = [
            0xe3a00102,  # MOV r0,#0x80000000
            0xe2501001,  # SUBS r1,r0,#1 -> 0x7fffffff, V=1 C=1
            0x63a02001,  # MOVVS r2,#1
            0xb3822002,  # ORRLT r2,r2,#2 (N!=V)
            0xe2901000,  # ADDS r1,r0,#0 -> N=1,V=0,C=0
            0x73822004,  # ORRVC r2,r2,#4
            0x33822008,  # ORRCC r2,r2,#8
            0xe0901000,  # ADDS r1,r0,r0 -> Z=1,V=1,C=1
            0x23822010,  # ORRCS r2,r2,#16
            0x03822020,  # ORREQ r2,r2,#32
            0x63822040,  # ORRVS r2,r2,#64
            0xe58d2000, 0xeafffffe,  # STR r2,[sp] / B .
        ]
        self.assertEqual(self.run_guest(ARM, code), (127,))

    def test_arm_shift_carry_and_scaled_memory_offsets(self):
        code = [
            0xe3a00102, 0xe3800001,       # r0 = 0x80000001
            0xe1b01020, 0xe58d1000,       # MOVS r1,r0,LSR #32 -> 0, C=1
            0xe1b01060, 0xe58d1004,       # MOVS r1,r0,RRX -> 0xc0000000, C=1
            0xe1b01040, 0xe58d1008,       # MOVS r1,r0,ASR #32 -> -1, C=1
            0xe1b01160, 0xe58d100c,       # MOVS r1,r0,ROR #2 -> 0x60000000, C=0
            0xe3a02004, 0xe78d0102,       # STR r0,[sp,r2,LSL #2]
            0xe79d3102, 0xe58d3014,       # LDR r3,[sp,r2,LSL #2] / STR r3,[sp,#20]
            0xe3a02020, 0xe1b01210,       # MOVS r1,r0,LSL r2 where r2=32 -> 0,C=1
            0xe58d1018, 0x23a03007, 0xe58d301c, 0xeafffffe,
        ]
        self.assertEqual(self.run_guest(ARM, code, 8),
                         (0, 0xc0000000, 0xffffffff, 0x60000000, 0x80000001, 0x80000001, 0, 7))

    def test_arm_multiply_and_carry_chains(self):
        code = [
            0xe3a00007, 0xe3a01009,       # r0 = 7, r1 = 9
            0xe0020190, 0xe58d2000,       # MUL r2,r0,r1 -> 63
            0xe0232190, 0xe58d3004,       # MLA r3,r0,r1,r2 -> 126
            0xe1500001, 0xe0c03001,       # CMP r0,r1 / SBC r3,r0,r1 -> -3
            0xe58d3008, 0xe1710000,       # STR / CMN r1,r0 (no carry)
            0xe0e03001, 0xe58d300c,       # RSC r3,r0,r1 -> 1
            0xe1510000, 0xe0a03001,       # CMP r1,r0 / ADC r3,r0,r1 -> 17
            0xe58d3010, 0xe0603001,       # STR / RSB r3,r0,r1 -> 2
            0xe58d3014, 0xe1300000,       # STR / TEQ r0,r0
            0x058d0018, 0xeafffffe,       # STREQ r0,[sp,#24] / B .
        ]
        self.assertEqual(self.run_guest(ARM, code, 7), (63, 126, 0xfffffffd, 1, 17, 2, 7))
        self.run_guest(ARM, [0xe1001092], fault=("unsupported_arm_dp", 0))  # SWP

    def test_arm_block_modes_writeback_and_return(self):
        # STMs and LDMs use the same base but distinct, nonconsecutive registers.
        for mode, start, end in ((0x00, 1, 0x800), (0x08, 2, 0x810),
                                 (0x10, 0, 0x800), (0x18, 3, 0x810)):
            with self.subTest(mode=mode):
                code = [
                    0xe3a00011, 0xe3a01022,             # MOV r0,#17 / MOV r1,#34
                    0xe28d2008, 0xe28d3008,             # r2 = r3 = sp+8
                    0xe8220003 | (mode << 20),          # STM r2!,{r0,r1}
                    0xe8330090 | (mode << 20),          # LDM r3!,{r4,r7}
                    0xe58d2014, 0xe58d3018,             # Save both updated bases
                    0xe58d401c, 0xe58d7020, 0xeafffffe, # Save both reloaded values
                ]
                expected = [0] * 5 + [end, end, 17, 34]
                expected[start:start + 2] = [17, 34]
                self.assertEqual(self.run_guest(ARM, code, 9), tuple(expected))
        # PUSH {lr}, POP {pc} returns to 0x10, skipping a deliberate invalid opcode.
        self.assertEqual(self.run_guest(ARM, [0xe3a0e010, 0xe92d4000, 0xe8bd8000, 0xe1001092,
                                              0xe88d8000, 0xeafffffe]), (0x1c,))  # STM pc stores pc+12

    def test_arm_block_rejects_unsupported_operands(self):
        # Empty list, PC base, user bank, writeback with base in list, unaligned base.
        for op in (0xe88d0000, 0xe88f0001, 0xe8cd0001, 0xe8bd2001, 0xe8820001):
            with self.subTest(op=hex(op)):
                self.assertEqual(self.run_guest(ARM, [0xe28d2001, op],
                                                fault=("unsupported_arm_block_transfer", 4)), (0,))

    def test_mips_trapping_arithmetic_and_unaligned_store(self):
        for cpu in (PS1, N64):
            with self.subTest(cpu=cpu):
                # LUI/ORI $1,0x7fffffff, ADDIU $2,1, ADDU $3,$1,$2, SW $3,0($sp).
                code = [0x3c017fff, 0x3421ffff, 0x24020001, 0x00221821, 0xafa30000]
                self.assertEqual(self.run_guest(cpu, code + [0x1000ffff, 0]), (0x80000000,))
                for insn in (0x00221820, 0x20230001, 0x00621822):  # ADD, ADDI and SUB
                    self.assertEqual(self.run_guest(cpu, code + [insn],
                                                    fault=("mips_integer_overflow", 20)), (0x80000000,))
                self.assertEqual(self.run_guest(cpu, code[:-1] + [0xafa30001],
                                                fault=("mips_unaligned_store", 16)), (0,))
                self.run_guest(cpu, [0x8fa20002], fault=("mips_unaligned_load", 0))
                self.run_guest(cpu, [0x041f0000], fault=("unsupported_mips_regimm", 0))
