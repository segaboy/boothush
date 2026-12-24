"""A processor that runs ahead in its own memory must leave no trace, wherever a run ends."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BootHush

LOCK = ROOT / "boards/idea0002-full-v10.lock.json"  # Its picture comes from the PS1 GPU alone.
DRIVE = ROOT / "boards/idea0002-full-v20.lock.json"
PEER, WORKER = "3do.cpu_arm60", "snes.addon_st018"
DRAM, PRIVATE = "3do.dram_2m", "snes.st018_ram_16k"
NEVER = 0xFFFFFFFF
UNMAPPED, UNSUPPORTED = 0x059C0000, 0x0E000110  # LDREQ r0,[r12] / MCREQ p1,0,r0,c0,c0,0

# Up to 128 passes of a random generator over a table in the private memory,
# then one exchange with the other processor. Every value that either of them
# sees depends on the exact order of these exchanges.
WORKER_CODE = (
    0xE3A04402, 0xE2844A03,  # MOV r4,#0x02000000 / ADD r4,r4,#0x3000
    0xE3A0505A, 0xE3A06000,  # MOV r5,#0x5A / MOV r6,#0
    0xE3A07A01, 0xE59FB070,  # MOV r7,#0x1000 / LDR r11,=round that fails
    0xE3A0C206,              # MOV r12,#0x60000000, not mapped
    0xE205807F,              # round: AND r8,r5,#127
    0xE0255685, 0xE02558A5, 0xE0255285,  # pass: EOR r5,r5,r5,LSL #13 / LSR #17 / LSL #5
    0xE3C594FF, 0xE1A096A9,  # BIC r9,r5,#0xFF000000 / MOV r9,r9,LSR #13
    0xE7D7A009, 0xE09AA005, 0xE7C7A009,  # LDRB r10,[r7,r9] / ADDS r10,r10,r5 / STRB r10,[r7,r9]
    0xE3C9903F, 0xE0899007,  # BIC r9,r9,#63 / ADD r9,r9,r7
    0xE899000F, 0x20811000, 0xE0020593,  # LDMIA r9,{r0-r3} / ADDCS r1,r1,r0 / MUL r2,r3,r5
    0xE889000F, 0xE1C951B2, 0xE1D900FE,  # STMIA r9,{r0-r3} / STRH r5,[r9,#18] / LDRSH r0,[r9,#14]
    0x60255000, 0xE156000B,  # EORVS r5,r5,r0 / CMP r6,r11
    None,                    # the failure, if r6 is the round for it
    0xE2588001, 0x5AFFFFEA,  # SUBS r8,r8,#1 / BPL pass
    0xE5940004, 0xE0855000,  # LDR r0,[r4,#4] / ADD r5,r5,r0
    0xE5845000, 0xE2866001,  # STR r5,[r4] / ADD r6,r6,#1
    0xE5846008, 0xEAFFFFE3,  # STR r6,[r4,#8] / B round
)
# Answer at once, keep the sum after each new value in a ring, and publish the
# picture after every 32 of them.
PEER_CODE = (
    0xE3A04A03, 0xE3A06901,  # MOV r4,#0x3000 / MOV r6,#0x4000
    0xE59F8060, 0xE3A09407,  # LDR r8,=value that fails / MOV r9,#0x07000000
    0xE5897004, 0xE59F0058, 0xE5890004,  # STR r7,[r9,#4] / LDR r0,=320x240 / STR r0,[r9,#4]
    0xE3A00405, 0xE5890004, 0xE3A00403, 0xE5890004,  # Display origin and display on
    0xE5940000, 0xE08053E5, 0xE5845004,  # next: LDR r0,[r4] / ADD r5,r0,r5,ROR #7 / STR r5,[r4,#4]
    0xE1500001, 0x0AFFFFFA,  # CMP r0,r1 / BEQ next
    0xE1A01000, 0xE4865004,  # MOV r1,r0 / STR r5,[r6],#4
    0xE3C66902, 0xE3866901,  # BIC r6,r6,#0x8000 / ORR r6,r6,#0x4000
    0xE2877001, 0xE317001F,  # ADD r7,r7,#1 / TST r7,#31
    0x03A00405, 0x05807008,  # MOVEQ r0,#0x05000000 / STREQ r7,[r0,#8]
    0xE1570008, 0x03A00206, 0x05900000,  # CMP r7,r8 / MOVEQ r0,#0x60000000 / LDREQ r0,[r0]
    0xEAFFFFEE,              # B next
)

# Answer as well, and read one sector after the other. The status and the first
# word of the sector go into the sum, so the end of each transfer counts.
STREAM_CODE = (
    0xE3A04A03, 0xE3A06901,  # MOV r4,#0x3000 / MOV r6,#0x4000
    0xE3A08801, 0xE3A0941A,  # MOV r8,#0x10000 / MOV r9,#0x1A000000
    0xE3A0A001, 0xE589A014, 0xE5897018, 0xE589801C,  # One sector to DRAM+0x10000
    0xE5940000, 0xE5992004,  # next: LDR r0,[r4] / LDR r2,[r9,#4]
    0xE08053E5, 0xE0855002,  # ADD r5,r0,r5,ROR #7 / ADD r5,r5,r2
    0xE3120001, 0x1A000005,  # TST r2,#1 / BNE busy
    0xE5983000, 0xE0855003,  # LDR r3,[r8] / ADD r5,r5,r3
    0xE5897010, 0xE589A020,  # STR r7,[r9,#0x10] / STR r10,[r9,#0x20]
    0xE2877001, 0xE207703F,  # ADD r7,r7,#1 / AND r7,r7,#63
    0xE5845004, 0xE1500001, 0x0AFFFFF0,  # busy: STR r5,[r4,#4] / CMP r0,r1 / BEQ next
    0xE1A01000, 0xE4865004,  # MOV r1,r0 / STR r5,[r6],#4
    0xE3C66902, 0xE3866901, 0xEAFFFFEB,  # BIC r6,r6,#0x8000 / ORR r6,r6,#0x4000 / B next
)


class SingleSteps(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.api = BootHush(os.environ["BOOTHUSH_EXE"])
        cls.temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        cls.addClassCleanup(cls.temp.cleanup)
        cls.work = Path(cls.temp.name)
        cls.runs = 0

    def images(self, *, worker_fails=NEVER, failure=UNMAPPED, peer_fails=NEVER, board=LOCK,
               peer=PEER_CODE, media=None):
        """Both programs, and where they stop. The worker's failure lies inside a private stretch."""
        type(self).runs += 1
        folder = self.work / f"guest-{self.runs}"
        folder.mkdir()
        programs = (("worker.bin", [failure if word is None else word for word in WORKER_CODE] + [worker_fails]),
                    ("peer.bin", [*peer, peer_fails, 0x08000001]))
        for name, words in programs:
            (folder / name).write_bytes(struct.pack(f"<{len(words)}I", *words))
        self.api.write_images(folder / "images.json", board, [
            dict(cpu_id=WORKER, target_id=PRIVATE, path=folder / "worker.bin", entry_pc=0),
            dict(cpu_id=PEER, target_id=DRAM, path=folder / "peer.bin", entry_pc=0)], media=media)
        return folder / "images.json"

    def compare(self, images, *options, board=LOCK, ticks=50_000_000, until_us=60000, activity=True):
        """Return the report of a run that is the same, to the byte, with every instruction on its own."""
        results = []
        for single in (False, True):
            type(self).runs += 1
            folder = self.work / f"run-{self.runs}"
            folder.mkdir()
            command = [self.api.executable, "--machine", "custom", "--board", board, "--images", images,
                       "--ticks", ticks, "--until-us", until_us, "--timeout-ms", 60000,
                       "--inspect-bank", f"{DRAM}:0x3000:16", "--inspect-bank", f"{DRAM}:0x4000:4096",
                       "--inspect-bank", f"{PRIVATE}:0:4096", "--inspect-bank", f"{PRIVATE}:0x1000:2048",
                       *(folder / option[5:] if str(option).startswith("FILE:") else option for option in options)]
            if activity:
                command += ["--activity-json", folder / "activity.json"]
            if single:
                command.append("--single-steps")
            run = subprocess.run([str(argument) for argument in command], capture_output=True, timeout=60,
                                 creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            files = {path.relative_to(folder).as_posix(): path.read_bytes() for path in folder.rglob("*") if path.is_file()}
            place = json.dumps(str(folder))[1:-1].encode()
            results.append((run.returncode, run.stdout.replace(place, b""), run.stderr,
                            {name: data.replace(place, b"") for name, data in files.items()}))
        ahead, single = results
        report = json.loads(ahead[1])
        self.assertNotEqual(report["status"], "error", report)
        self.assertEqual(report, json.loads(single[1]))
        self.assertEqual(ahead[:3], single[:3])
        self.assertEqual(ahead[3].keys(), single[3].keys())
        for name in ahead[3]:
            self.assertEqual(ahead[3][name], single[3][name], name)
        return report

    def words(self, report, index):
        data = bytes.fromhex(report["inspections"][index]["bytes"])
        return struct.unpack(f"<{len(data) // 4}I", data)

    def test_time_limit(self):
        images = self.images()
        for until_us in (1, 777, 20001, 60000):
            with self.subTest(until_us=until_us):
                report = self.compare(images, until_us=until_us)
                self.assertEqual(report["status"], "guest_time_limit")
        rounds = self.words(report, 0)[2]
        self.assertGreater(rounds, 100)
        self.assertGreater(len(set(self.words(report, 1))), 100)
        self.assertGreater(report["ticks_completed"], 200 * rounds)  # Most of the work is private.

    def test_instruction_limit(self):
        images = self.images()
        for ticks in (1, 2, 1000, *range(200_000, 200_012)):
            with self.subTest(ticks=ticks):
                report = self.compare(images, ticks=ticks)
                self.assertEqual((report["status"], report["ticks_completed"]), ("tick_limit", ticks))

    def test_failures(self):
        for name, status, options in (
                ("the other processor", "bus_fault", dict(peer_fails=50)),
                ("a private stretch, unmapped", "bus_fault", dict(worker_fails=40)),
                ("a private stretch, unsupported", "cpu_fault", dict(worker_fails=40, failure=UNSUPPORTED))):
            with self.subTest(name):
                images = self.images(**options)
                report = self.compare(images)
                self.assertEqual(report["status"], status)
                culprit = PEER if "peer_fails" in options else WORKER
                self.assertEqual(report["fault"]["master"], culprit)
                # One instruction less, and the same fault is still ahead.
                self.assertEqual(self.compare(images, ticks=report["ticks_completed"] - 1)["status"], "tick_limit")

    def test_pictures_and_statistics(self):
        report = self.compare(self.images(), "--evidence", "FILE:evidence", "--video-fps", 60,
                              "--dashboard-frames", "FILE:panel.rgb")
        self.assertEqual(report["status"], "guest_time_limit")
        self.assertGreater(self.words(report, 0)[2], 3 * 32)

    def test_disc_transfers(self):
        disc = self.work / "disc.bin"
        disc.write_bytes(b"".join(struct.pack("<I", 0x9E3779B9 * (i + 1) & NEVER) * 512 for i in range(64)))
        images = self.images(board=DRIVE, peer=STREAM_CODE, media=disc)
        report = self.compare(images, board=DRIVE)
        self.assertEqual(report["status"], "guest_time_limit")
        self.assertGreater(report["devices"]["board.media_drive"]["sectors_read"], 100)
        self.assertGreater(self.words(report, 0)[2], 100)

    def test_idle_accounting(self):
        images = self.images()
        loop = "--idle-range", f"{WORKER}:0x20:0x40", "--idle-range", f"{PEER}:0x2c:0x40"
        self.compare(images, *loop)
        self.compare(images, *loop, "--warp-idle")
        self.compare(images, *loop, "--warp-idle", "--skip-media", activity=False)

    def test_sdk_option(self):
        images = self.images()
        limits = dict(ticks=1_000_000, until_us=10000)
        self.assertEqual(self.api.run(LOCK, images, **limits), self.api.run(LOCK, images, single_steps=True, **limits))


if __name__ == "__main__":
    unittest.main()
