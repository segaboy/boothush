"""Play samples on the v21 AICA from ARM7, ARM60 and SH-4 guests, headlessly."""
import ctypes
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import wave

from tideworks_gpu import ARM, DRAM, Guest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT), str(ROOT / "sdk")]
from boothush import BoardError, BootHush
from desktop import player

OLD = ROOT / "boards/idea0002-full-v20.lock.json"
LOCK = ROOT / "boards/idea0002-full-v21.lock.json"
ALL = ROOT / "boards/all-chips-v21.bhm"
PIN = "ab7f217b2fad943873d32202bd4355d7640b356b879c5e22062555b732f71f42"
CHIP, MEMORY, ARM7 = "dreamcast.aica_dsp", "dreamcast.audio_ram_2m", "dreamcast.aica_arm7"
SH4, SH4_RAM = "dreamcast.cpu_sh4", "dreamcast.main_ram_16m"
# Independent of the generator. These addresses are the guest ABI.
REGISTERS = {ARM7: 0x00800000, ARM: 0x1B200000, SH4: 0x00700000}
SOUND_RAM = {ARM7: 0, ARM: 0x1B000000, SH4: 0x00800000}
VOLUME, MONITOR, STATE, POSITION, TIMER, PENDING, CLEAR = 0x2800, 0x280C, 0x2810, 0x2814, 0x2890, 0x28A0, 0x28A4
KEY_EXECUTE, KEY_ON, LOOP = 0x8000, 0x4000, 0x200
SAMPLES, RESULTS = 0x10000, 0x8000  # In the sound memory.
CYCLES = 1024  # ARM7 cycles in one sample


def channel(number, start, end, *, loop=0, pan=0, control=LOOP):
    """Register values for a 16-bit sample at full level, without a key bit."""
    base = number * 0x80
    return [(base + 0x04, start & 0xFFFF), (base + 0x08, loop), (base + 0x0C, end),
            (base + 0x10, 31), (base + 0x14, 15 << 10 | 31), (base + 0x18, 0),
            (base + 0x24, 15 << 8 | pan), (base + 0x28, 1 << 5), (base, control | KEY_ON | start >> 16)]


class Program(Guest):
    """Straight-line A32 code with absolute stores, for the ARM7 or the ARM60."""
    def __init__(self, cpu=ARM7):
        super().__init__()
        self.code, self.cpu, self.slot = [], cpu, 0

    def literal(self, register, value):
        self.pool.append((len(self.code), value))
        self.code.append(0xE59F0000 | register << 12)  # LDR rN,=value

    def store(self, address, value, opcode=0xE5801000):  # STR r1,[r0]
        self.literal(0, address)
        self.literal(1, value)
        self.code.append(opcode)

    def set(self, *writes):
        for offset, value in writes:
            self.store(REGISTERS[self.cpu] + offset, value)

    def record(self, offset):
        """Copy a register into the result list."""
        self.literal(0, REGISTERS[self.cpu] + offset)
        self.literal(2, SOUND_RAM[self.cpu] + RESULTS + 4 * self.slot)
        self.code.extend((0xE5901000, 0xE5821000))  # LDR r1,[r0] / STR r1,[r2]
        self.slot += 1

    def wait_for(self, bits):
        self.literal(0, REGISTERS[self.cpu] + PENDING)
        self.code.extend((0xE5901000, 0xE3110000 | bits, 0x0AFFFFFC))  # LDR / TST / BEQ

    def sleep(self):
        """Give the clock away for ever, one standby interval at a time."""
        self.code.extend((0xEF000000, 0xEAFFFFFD))


def sh4_program(writes):
    """MOV.L @(disp,PC),r0 / MOV.L @(disp,PC),r1 / MOV.L r1,@r0 for each write."""
    size = (6 * len(writes) + 4 + 3) & ~3
    code, pool = b"", b""
    for address, value in writes:
        for register, word in enumerate((address, value)):
            here = len(code)
            code += struct.pack("<H", 0xD000 | register << 8 | (size + len(pool) - ((here & ~3) + 4)) // 4)
            pool += struct.pack("<I", word)
        code += struct.pack("<H", 0x2012)
    code += struct.pack("<HH", 0xAFFE, 0x0009)  # BRA to self / NOP
    return code.ljust(size, b"\0") + pool


class Aica(unittest.TestCase):
    def setUp(self):
        self.api = BootHush(os.environ["BOOTHUSH_EXE"])
        temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.work = Path(temp.name)
        self.runs = 0

    def write(self, name, data):
        path = self.work / name
        path.write_bytes(data)
        return path

    def arm7(self, program, samples=(), **options):
        """The ARM7 is the clock of the chip. Its image also carries the samples."""
        code = program.image()
        data = code.ljust(SAMPLES, b"\0") + struct.pack(f"<{len(samples)}h", *samples)
        return dict(cpu_id=ARM7, target_id=MEMORY, path=self.write("arm7.bin", data), entry_pc=0,
                    paired_audio_id=CHIP, **options)

    def execute(self, images, *, machine=ALL, until_us=20000, mix_q8=None, evidence=True, **options):
        self.runs += 1
        manifest, folder = self.work / f"images-{self.runs}.json", self.work / f"run-{self.runs}"
        self.api.write_images(manifest, machine, images, mix_q8=mix_q8)
        report = self.api.run(machine, manifest, ticks=20_000_000, until_us=until_us, timeout_ms=60000,
                              evidence=folder if evidence else None, **options)
        self.assertEqual(report["status"], "guest_time_limit", report)
        return report, folder

    def pcm(self, folder, name="stem_dreamcast_aica_dsp"):
        with wave.open(str(folder / f"{name}.wav"), "rb") as stream:
            self.assertEqual((stream.getsampwidth(), stream.getframerate()), (2, 44100))
            channels, count = stream.getnchannels(), stream.getnframes()
            values = struct.unpack(f"<{count * channels}h", stream.readframes(count))
        return [values[c::channels] for c in range(channels)]

    def test_board(self):
        subprocess.run([sys.executable, "-B", ROOT / "scripts/generate_idea0002_v21.py",
                        "--boothush", self.api.executable, "--check"], check=True, timeout=45,
                       stdout=subprocess.DEVNULL, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        old, new = (json.loads(path.read_bytes()) for path in (OLD, LOCK))
        self.assertEqual(new["lock_sha256"], PIN)
        abi = dict(old["guest_abi"], version=21, arm60_play_axes=0x0500000C, aica_channels=64, aica_common_offset=0x2800,
                   aica_bases={cpu: dict(registers=REGISTERS[cpu], memory=SOUND_RAM[cpu]) for cpu in REGISTERS})
        abi["m68k_sound_ports"].pop(CHIP)
        self.assertEqual(new["guest_abi"], abi)
        self.assertEqual(new["output_contracts"], dict(
            old["output_contracts"], audio=dict(old["output_contracts"]["audio"], channels=2)))
        changed = [a["instance_id"] for a, b in zip(old["instances"], new["instances"], strict=True) if a != b]
        self.assertEqual(changed, ["board.play_controls", CHIP])
        # Everything that does not touch the chip keeps its wiring and its
        # order. The last window belongs to the analog controls.
        self.assertEqual(new["address_maps"][:-9], [w for w in old["address_maps"] if w["target_id"] != CHIP])
        self.assertEqual(new["routes"][:-7],
                         [r for r in old["routes"] if CHIP not in (r["from_id"], r["to_id"])])
        ledger = json.loads((ROOT / "boards/idea0002-full-v21.ledger.json").read_bytes())
        self.assertEqual({row["evidence_status"] for row in ledger["rows"]}, {"registered"})
        summary = self.api.validate(ALL)["summary"]
        self.assertTrue(summary["full_board_runnable"])
        self.assertEqual(len(set(summary["supported_instance_ids"])), 255)

    def test_miswired_chip_is_rejected(self):
        def window(lock):
            del lock["address_maps"][-2]

        def moved(lock):
            next(w for w in lock["address_maps"] if w["target_id"] == CHIP)["base"] += 0x1000

        def address(lock):
            lock["guest_abi"]["aica_bases"][ARM]["registers"] = 0x1B300000

        def mono(lock):
            lock["output_contracts"]["audio"]["channels"] = 1

        def surround(lock):
            lock["output_contracts"]["audio"]["channels"] = 6

        def memory(lock):
            next(i for i in lock["instances"] if i["instance_id"] == MEMORY)["usable_bytes"] = 1 << 20

        def socket(lock):
            next(i for i in lock["instances"] if i["instance_id"] == "n64.ai")["backend_kind"] = "aica_sampler"

        for change in (window, moved, address, mono, surround, memory, socket):
            with self.subTest(change=change.__name__):
                lock = json.loads(LOCK.read_bytes())
                change(lock)
                lock.pop("lock_sha256")
                canonical = json.dumps(lock, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
                lock["lock_sha256"] = hashlib.sha256(canonical.encode()).hexdigest()
                path = self.write(f"{change.__name__}.lock.json", json.dumps(lock).encode())
                with self.assertRaises(BoardError) as error:
                    self.api.validate(path)
                self.assertEqual(error.exception.report["error_code"], "invalid_aica")

    def test_arm7_plays_stereo(self):
        tone = [round(12000 * math.sin(2 * math.pi * i / 100)) for i in range(100)]
        ramp = [-20000 + 400 * i for i in range(100)]
        program = Program()
        program.set((VOLUME, 15))
        program.set(*channel(0, SAMPLES, 100, pan=0x1F))        # Left only
        program.set(*channel(33, SAMPLES + 200, 100, pan=0x0F))  # Right only
        program.set((5 * 0x80, KEY_EXECUTE))
        program.sleep()
        report, folder = self.execute([self.arm7(program, tone + ramp)], mix_q8={CHIP: 128})
        left, right = self.pcm(folder)
        first = next(i for i, value in enumerate(right) if value)
        self.assertEqual(len(left), 882)
        self.assertGreater(len(left) - first, 860)
        self.assertEqual(left[:first], (0,) * first)
        for i in range(first, len(left)):
            self.assertEqual((left[i], right[i]), (tone[(i - first) % 100], ramp[(i - first) % 100]))
        # The trim acts on the mix only, and truncates toward zero.
        self.assertEqual(self.pcm(folder, "mix"), [tuple(int(v / 2) for v in side) for side in (left, right)])
        audio, device = report["audio"], report["devices"][CHIP]
        self.assertEqual((audio["channels"], audio["stems"][CHIP]["channels"]), (2, 2))
        self.assertEqual(audio["stems"][CHIP]["samples"], 882)
        self.assertEqual(audio["stems"][CHIP]["clock_master_id"], ARM7)
        self.assertEqual((device["key_ons"], device["peak_channels"], device["playing_channels"]), (2, 2, 2))
        # Each start reads two samples, and each output sample one more.
        self.assertEqual(device["samples_read"], 2 * (len(left) - first + 2))
        # Each side of a mono source is the same, and a muted chip stays silent.
        self.assertEqual(self.pcm(folder, "stem_snes_dsp_sdsp"), [(0,) * 882])

    def test_arm60_and_sh4_drive_the_chip(self):
        wave_a, wave_b = [1000, 2000, 3000, 4000], [-500, -600, -700, -800]
        idle = Program()
        idle.sleep()

        def writes(cpu, number, start, samples, pan):
            packed = struct.unpack(f"<{len(samples) // 2}I", struct.pack(f"<{len(samples)}h", *samples))
            memory = [(SOUND_RAM[cpu] + start + 4 * i, word) for i, word in enumerate(packed)]
            setup = [(VOLUME, 15), *channel(number, start, len(samples), pan=pan), (number * 0x80 + 0x04, start & 0xFFFF)]
            setup.append((number * 0x80, LOOP | KEY_ON | KEY_EXECUTE | start >> 16))
            return memory + [(REGISTERS[cpu] + offset, value) for offset, value in setup]

        arm60 = Program(ARM)
        for address, value in writes(ARM, 1, 0x20000, wave_a, 0x1F):
            arm60.store(address, value)
        sh4 = sh4_program(writes(SH4, 2, 0x30000, wave_b, 0x0F))
        entry = 0x0C000000
        report, folder = self.execute([
            self.arm7(idle, standby_cycles=1024),
            dict(cpu_id=ARM, target_id=DRAM, path=self.write("arm60.bin", arm60.image()), entry_pc=0),
            dict(target_id=SH4_RAM, path=self.write("sh4.bin", sh4), sh4_entry=entry, sh4_sp=entry + 0x8000,
                 auto_start=True)],
            inspect=[(MEMORY, 0x20000, 8), (MEMORY, 0x30000, 8)])
        self.assertEqual([bytes.fromhex(bank["bytes"]) for bank in report["inspections"]],
                         [struct.pack("<4h", *wave_a), struct.pack("<4h", *wave_b)])
        for side, samples in zip(self.pcm(folder), (wave_a, wave_b)):
            first = next(i for i, value in enumerate(side) if value)
            self.assertLess(first, 40)
            self.assertEqual(side[first:], tuple(samples[i % 4] for i in range(len(side) - first)))

    def clocked(self):
        """Read the monitor and the timers at moments that a timer sets."""
        program = Program()
        program.set((VOLUME, 15), *channel(9, SAMPLES, 300, loop=100), (MONITOR, 9 << 8), (TIMER, 256 - 50))
        program.set((9 * 0x80, LOOP | KEY_ON | KEY_EXECUTE | SAMPLES >> 16), (CLEAR, 0x7FF))
        for _ in range(3):
            program.wait_for(0x40)
            program.set((CLEAR, 0x40))
            program.record(POSITION)
            program.record(STATE)
            program.record(TIMER)
        program.record(PENDING)
        program.sleep()
        return program

    def test_guest_reads_position_and_timers(self):
        words = {}
        # The chip keeps its time when the host skips sound or idle loops.
        for name, options in (("normal", {}), ("silent", dict(skip_audio=True)),
                              ("warped", dict(warp_idle=True, skip_audio=True,
                                              idle_ranges=[(ARM7, 0, SAMPLES)]))):
            report, _ = self.execute([self.arm7(self.clocked(), range(300))], evidence=False,
                                     inspect=[(MEMORY, RESULTS, 40)], **options)
            words[name] = struct.unpack("<10I", bytes.fromhex(report["inspections"][0]["bytes"]))
        self.assertEqual(words["normal"], words["silent"])
        self.assertEqual(words["normal"], words["warped"])
        position, state, timer = (words["normal"][i:9:3] for i in range(3))
        # 50 samples after the start of the timer, then after 256 and 512 more.
        # The loop starts at 100 and is 200 samples long.
        for expected, value in zip((50, 306 - 200, 562 - 400), position):
            self.assertAlmostEqual(value, expected, delta=3)
        self.assertEqual(state, (2 << 13, 0x8000 | 2 << 13, 0x8000 | 2 << 13))
        self.assertLessEqual(set(timer), {0, 1, 2})
        self.assertEqual(words["normal"][9] & 0x400, 0x400)

    def test_unsupported_functions_fault(self):
        for offset, value, reason in ((0x1C, 7, "LFO"), (0x00, 0x400, "noise"), (0x20, 0x10, "effect DSP"),
                                      (0x289C, 0x40, "interrupts"), (0x2880, 1, "no writable register"),
                                      (0x2400, 0, "no decoded window")):
            with self.subTest(register=hex(offset)):
                program = Program()
                program.set((offset, value))
                program.sleep()
                with self.assertRaises(BoardError) as error:
                    self.execute([self.arm7(program)], evidence=False)
                self.assertIn(reason, error.exception.report["fault"]["reason"])

    def test_mono_sources_keep_their_mix(self):
        """A 68000 program that plays the PSG sounds the same on both boards."""
        # MOVE.B #value,($480000+port).L, then BRA to self.
        port = json.loads(OLD.read_bytes())["guest_abi"]["m68k_sound_ports"]["genesis.psg_sn76489"]
        code = b"".join(struct.pack(">HHI", 0x13FC, value, port) for value in (0x80, 8, 0x90, 0xA5, 3, 0xB4))
        rom = struct.pack(">II", 0x10FFFC, 0x400).ljust(0x400, b"\0") + code + b"\x60\xFE"
        image = dict(target_id="genesis.boot_rom_128k", path=self.write("m68k.bin", rom),
                     extra_audio_ids=["genesis.psg_sn76489"])
        gains = {"genesis.psg_sn76489": 300, "master": 200}
        mono = self.pcm(self.execute([image], machine=OLD, mix_q8=gains)[1], "mix")
        stereo = self.pcm(self.execute([image], mix_q8=gains)[1], "mix")
        self.assertEqual(len(mono), 1)
        self.assertGreater(len(set(mono[0])), 1)
        self.assertEqual(stereo, mono * 2)

    def test_small_machine_streams_stereo(self):
        """An ARM7, its memory and the chip make a complete stereo machine."""
        machine = self.write("sound.bhm", json.dumps(dict(
            schema_version="boothush.machine.v1", base=str(LOCK), hardware=[ARM7, CHIP])).encode())
        program = Program()
        program.set((VOLUME, 15), *channel(0, SAMPLES, 50, pan=0x1F), (0, LOOP | KEY_ON | KEY_EXECUTE | SAMPLES >> 16))
        program.sleep()
        images = [self.arm7(program, range(1000, 1050))]
        report, folder = self.execute(images, machine=machine)
        left, right = self.pcm(folder)
        self.assertIn(1049, left)
        self.assertEqual(set(right), {0})

        # The live path gives the same samples in the same order.
        mixed = b"".join(struct.pack("<2h", *pair) for pair in zip(*self.pcm(folder, "mix")))
        manifest = self.work / f"images-{self.runs}.json"
        result = subprocess.run(
            [self.api.executable, "--machine", "custom", "--board", machine, "--images", manifest, "--ticks", "20000000",
             "--until-us", "20000", "--timeout-ms", "30000", "--check-stream"], capture_output=True, timeout=60,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        play = json.loads(result.stdout)["play"]
        self.assertEqual((play["mixed_samples"], play["audio_channels"]), (882, 2))
        self.assertEqual(play["pcm_sha256"], hashlib.sha256(mixed).hexdigest())
        self.assertEqual(self.library(machine, manifest), mixed)

    def library(self, machine, manifest):
        """The same run through the C interface, in four steps."""
        try:
            lib = player._library(self.api.executable)
        except FileNotFoundError:
            self.skipTest("board library not built")
        error, handle = ctypes.create_string_buffer(512), ctypes.c_void_p()
        self.assertEqual(lib.bh_board_open(str(machine).encode(), str(manifest).encode(), ctypes.byref(handle),
                                           error, len(error)), 0, error.value)
        try:
            board = player._Board(lib, handle)
            self.assertEqual((board.state.audio_rate, board.state.audio_channels), (44100, 2))
            return b"".join(board.step(5000 * step)[1] for step in range(1, 5))
        finally:
            lib.bh_board_close(handle)


if __name__ == "__main__":
    unittest.main()
