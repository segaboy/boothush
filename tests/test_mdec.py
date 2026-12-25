"""Decode a picture on the v22 motion decoder from an R3000A guest and show it in 24-bit color, headlessly."""
from copy import deepcopy
import hashlib
import json
import math
import os
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile
import unittest

from test_aica import Program
from tideworks_gpu import ARM, DRAM

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "sdk"), str(ROOT / "ports/quake-idea0002")]
from boothush import BoardError, BootHush
from guest_asm import AsmMips

OLD = ROOT / "boards/idea0002-full-v21.lock.json"
LOCK = ROOT / "boards/idea0002-full-v22.lock.json"
ALL = ROOT / "boards/all-chips-v22.bhm"
PIN = "4b274cd683658d56634589592aac0e0f3cc742a952986799a9cfce6751e07b5b"
CPU, RAM, GPU, VRAM = "ps1.cpu_r3000a", "ps1.main_ram_2m", "ps1.gpu", "ps1.vram_1m"
DECODER, DMA, PVR2 = "ps1.mdec", "ps1.dma", "dreamcast.pvr2_clx2"
# Independent of the generator. These addresses are the guest ABI.
DECODER_AT, DMA_AT, GPU_AT, RAM_AT = 0x1F801820, 0x1F801080, 0x1F801810, 0x1C000000
START, DONE, STREAM, PIXELS = 0xF00, 0xF04, 0x1000, 0x10000  # In the PS1's main memory.
TO_DEVICE, FROM_DEVICE = 0x01000201, 0x01000200
COLUMNS, ROWS, STEP = 4, 3, 3                    # Squares of 16x16 pixels, and their quantizer.
LEFT, TOP, PAGE = 48, 32, 240                    # Of the picture, and of the display inside the VRAM.
# Registers of the R3000A.
ZERO, A0, A1, A2, T0, T1 = 0, 4, 5, 6, 8, 9

ZIGZAG = sorted(range(64), key=lambda i: (i % 8 + i // 8, i % 8 if (i % 8 + i // 8) % 2 == 0 else i // 8))
WAVES = [[(math.sqrt(0.125) if u == 0 else 0.5) * math.cos((2 * x + 1) * u * math.pi / 16) for u in range(8)]
         for x in range(8)]
QUANTIZER = [2] + [8 + k // 2 for k in range(1, 64)]


def spread(levels):
    """The 64 values of a block from its levels, in floating point."""
    spectrum = [0.0] * 64
    for k, level in levels.items():
        spectrum[ZIGZAG[k]] = level * QUANTIZER[k] * (STEP / 8 if k else 1)
    rows = [[sum(spectrum[8 * v + u] * WAVES[x][u] for u in range(8)) for x in range(8)] for v in range(8)]
    return [sum(rows[v][x] * WAVES[y][v] for v in range(8)) for y in range(8) for x in range(8)]


def square(dice):
    """The codes of a made-up square of 16x16 pixels, and its colors."""
    codes, blocks = [], []
    for _ in range(6):
        levels = {0: dice.randrange(-200, 200)}
        for k in sorted(dice.sample(range(1, 64), 6)):
            levels[k] = dice.choice((-9, -4, -2, -1, 1, 2, 3, 7))
        last = None
        for k, level in levels.items():
            codes.append((STEP if last is None else k - last - 1) << 10 | level & 1023)
            last = k
        codes.append(0xFE00)
        blocks.append(spread(levels))
    red, blue, *light = blocks
    pixels = []
    for y in range(16):
        for x in range(16):
            r, b = (plane[8 * (y // 2) + x // 2] for plane in (red, blue))
            v = light[2 * (y // 8) + x // 8][8 * (y % 8) + x % 8]
            pixels.extend(min(max(c, -128), 127) + 128 for c in (v + 1.402 * r, v - 0.3437 * b - 0.7143 * r, v + 1.772 * b))
    return codes, pixels


def stream(codes):
    """The tables and one 24-bit picture, as whole blocks of 32 words."""
    words = [0x40000001, *struct.unpack("<32I", bytes(QUANTIZER * 2)), 0x60000000]
    scale = [min(max(round(32768 * math.sqrt(2 if z else 1) * WAVES[x][z] * (math.sqrt(2) if z else 2)), -32768), 32767)
             for z in range(8) for x in range(8)]
    words += struct.unpack("<32I", struct.pack("<64h", *scale))
    codes = [*codes, 0xFE00] if len(codes) % 2 else [*codes]
    codes += [0xFE00] * (2 * (-(len(words) + 1 + len(codes) // 2) % 32))
    words += [0x30000000 | len(codes) // 2, *struct.unpack(f"<{len(codes) // 2}I", struct.pack(f"<{len(codes)}H", *codes))]
    return words


class Player(AsmMips):
    """R3000A code with the console's own addresses in A0 to A2."""
    def __init__(self):
        super().__init__()
        for register, base in ((A0, DMA_AT), (A1, DECODER_AT), (A2, GPU_AT)):
            self.li32(register, base)

    def set(self, base, offset, value):
        self.li32(T0, value)
        self.sw(T0, offset, base)

    def wait(self, base, offset, value):
        label = f"wait{self.pc}"
        self.li32(T1, value)
        self.label(label)
        self.lw(T0, offset, base)
        self.nop()
        self.bne(T0, T1, label)
        self.nop()

    def transfer(self, channel, address, block, count, control):
        for offset, value in ((0, address), (4, block | count << 16), (8, control)):
            self.set(A0, 16 * channel + offset, value)

    def image(self):
        self.label("end")
        self.j("end")
        self.nop()
        return self.link()


def decode(words):
    """Everything up to the pixels in the main memory."""
    guest = Player()
    guest.wait(ZERO, START, 1)
    guest.set(A1, 4, 0x80000000)
    guest.set(A1, 4, 0x60000000)
    guest.set(A0, 0x70, 0x07654321 | 0x888)
    guest.transfer(1, PIXELS, 32, COLUMNS * ROWS * 6, FROM_DEVICE)
    guest.transfer(0, STREAM, 32, len(words) // 32, TO_DEVICE)
    guest.wait(A0, 0x18, FROM_DEVICE & 0xFFFF)
    return guest


def played(words):
    """Then one upload for each column of squares."""
    guest = decode(words)
    guest.set(A2, 4, 0x04000002)
    for column in range(COLUMNS):
        guest.set(A2, 0, 0xA0000000)
        guest.set(A2, 0, LEFT * 3 // 2 + 24 * column | (PAGE + TOP) << 16)
        guest.set(A2, 0, 24 | 16 * ROWS << 16)
        guest.transfer(2, PIXELS + 768 * ROWS * column, 16, 12 * ROWS, TO_DEVICE)
        guest.wait(A0, 0x28, TO_DEVICE & 0xFFFF)
    guest.set(ZERO, DONE, 1)
    return guest


def screen(rgb):
    """The board's scaler, for the colors {(x, y): value} of an else black picture."""
    def near(at, limit):
        other = at // 2 + (1 if at % 2 else -1)
        return at // 2, min(max(other, 0), limit - 1)

    out = {}
    for y in range(2 * TOP - 4, 2 * (TOP + 16 * ROWS) + 4):
        for x in range(2 * LEFT - 4, 2 * (LEFT + 16 * COLUMNS) + 4):
            (a, b), (c, d) = near(x, 320), near(y, 240)
            sums = zip(*([w * v for v in rgb.get(at, (0, 0, 0))] for w, at in ((9, (a, c)), (3, (b, c)), (3, (a, d)), (1, (b, d)))))
            out[x, y] = tuple((sum(values) + 8) >> 4 for values in sums)
    return out


class Mdec(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        dice = random.Random(22)
        squares = [square(dice) for _ in range(COLUMNS * ROWS)]
        cls.words = stream([code for codes, _ in squares for code in codes])
        cls.pixels = [value for _, pixels in squares for value in pixels]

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

    def execute(self, guest, *, machine=ALL, until_us=12000, mode=0x11, **options):
        """The ARM60 sets the display up, brings the film into the PS1's memory and publishes the finished picture."""
        arm60 = Program(ARM)
        for offset, value in ((0x50, 0), (0x5C, 193 << 20 | 479 << 10 | 319), (0x44, 0x00800005)):
            arm60.store(0x08000000 + offset, value)
        for value in (0, 0x08000000 | mode, 0x05000000 | PAGE << 10, 0x03000000):
            arm60.store(0x07000004, value)
        if machine != OLD:
            arm60.store(RAM_AT + START, 1)
            arm60.literal(0, RAM_AT + DONE)
            arm60.code.extend((0xE5901000, 0xE3510001, 0x1AFFFFFC))  # LDR r1,[r0] / CMP r1,#1 / BNE
        arm60.store(0x05000008, 1)
        film = guest.image().ljust(STREAM, b"\0") + struct.pack(f"<{len(self.words)}I", *self.words)
        self.runs += 1
        manifest = self.work / f"images-{self.runs}.json"
        self.api.write_images(manifest, machine, [
            dict(cpu_id=ARM, target_id=DRAM, path=self.write("arm60.bin", arm60.image()), entry_pc=0),
            dict(cpu_id=CPU, target_id=RAM, path=self.write("r3000a.bin", film), entry_pc=0, init_sp=0x1FFF0)])
        return self.api.run(machine, manifest, ticks=20_000_000, until_us=until_us, timeout_ms=60000, **options)

    def test_board(self):
        subprocess.run([sys.executable, "-B", ROOT / "scripts/generate_idea0002_v22.py",
                        "--boothush", self.api.executable, "--check"], check=True, timeout=45,
                       stdout=subprocess.DEVNULL, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        old, new = (json.loads(path.read_bytes()) for path in (OLD, LOCK))
        self.assertEqual(new["lock_sha256"], PIN)
        self.assertEqual(new["guest_abi"], dict(
            old["guest_abi"], version=22, ps1_mdec_base=DECODER_AT, ps1_dma_base=DMA_AT, ps1_gpu_local_base=GPU_AT,
            arm60_ps1_ram_base=RAM_AT, mdec_macroblocks_per_second=9000, arm60_play_motors=0x05000010, play_more_mask=0x3C00))
        contracts = deepcopy(old["output_contracts"])
        contracts["play_display"]["ps1_24bit"] = dict(
            device_id=GPU, memory_id=VRAM, format="RGB888", mode="opaque", origin="gp1_display_start",
            before=PVR2, width=320, height=240, scale=2)
        self.assertEqual(new["output_contracts"], contracts)
        before, after = ({part["instance_id"]: part for part in lock["instances"]} for lock in (old, new))
        self.assertEqual(set(after) - set(before), {DECODER, DMA})
        self.assertEqual([name for name in before if before[name] != after[name]], ["board.play_controls", GPU])
        # Nothing of the older board loses its wiring or its order.
        self.assertEqual(new["address_maps"][:-6], old["address_maps"])
        self.assertEqual(new["routes"][:-8], old["routes"])
        ledger = json.loads((ROOT / "boards/idea0002-full-v22.ledger.json").read_bytes())
        self.assertEqual({row["evidence_status"] for row in ledger["rows"]}, {"registered"})
        summary = self.api.validate(ALL)["summary"]
        self.assertTrue(summary["full_board_runnable"])
        self.assertEqual(len(set(summary["supported_instance_ids"])), 257)

    def test_miswired_decoder_is_rejected(self):
        def window(lock):
            del lock["address_maps"][-3]

        def moved(lock):
            next(w for w in lock["address_maps"] if w["target_id"] == DECODER)["base"] += 0x10

        def address(lock):
            lock["guest_abi"]["ps1_dma_base"] = 0x1F801000

        def speed(lock):
            lock["guest_abi"]["mdec_macroblocks_per_second"] = 18000

        def picture(lock):
            lock["output_contracts"]["play_display"]["ps1_24bit"]["scale"] = 1

        def memory(lock):
            next(i for i in lock["instances"] if i["instance_id"] == RAM)["usable_bytes"] = 1 << 20

        def socket(lock):
            next(i for i in lock["instances"] if i["instance_id"] == "n64.ai")["backend_kind"] = "ps1_mdec"

        def route(lock):
            del lock["routes"][-1]

        for change in (window, moved, address, speed, picture, memory, socket, route):
            with self.subTest(change=change.__name__):
                lock = json.loads(LOCK.read_bytes())
                change(lock)
                lock.pop("lock_sha256")
                canonical = json.dumps(lock, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
                lock["lock_sha256"] = hashlib.sha256(canonical.encode()).hexdigest()
                path = self.write(f"{change.__name__}.lock.json", json.dumps(lock).encode())
                with self.assertRaises(BoardError) as error:
                    self.api.validate(path)
                self.assertEqual(error.exception.report["error_code"], "invalid_ps1_mdec")

    def shown(self, name, machine):
        """Decode and show the picture. Returns its pixels as they are in the main memory and on the screen."""
        folder, size = self.work / name, 3 * 256 * COLUMNS * ROWS
        report = self.execute(played(self.words), machine=machine, evidence=folder,
                              inspect=[(RAM, PIXELS + at, min(4096, size - at)) for at in range(0, size, 4096)])
        data = b"".join(bytes.fromhex(bank["bytes"]) for bank in report["inspections"])
        ppm = (folder / "frame.ppm").read_bytes()
        head = b"P6\n640 480\n255\n"
        self.assertTrue(ppm.startswith(head))
        return report, data, ppm[len(head):]

    def test_picture_reaches_the_screen(self):
        report, data, screenshot = self.shown("full", ALL)
        self.assertEqual(len(data), len(self.pixels))
        # One step in the brightness and one in a color difference, which counts almost twice.
        self.assertLess(max(abs(a - b) for a, b in zip(data, self.pixels)), 3)
        self.assertGreater(len(set(data)), 200)
        # Each square is 48 bytes wide. The squares of a column follow each other.
        rgb = {}
        for n in range(COLUMNS * ROWS):
            for i in range(256):
                at = (LEFT + 16 * (n // ROWS) + i % 16, TOP + 16 * (n % ROWS) + i // 16)
                rgb[at] = tuple(data[768 * n + 3 * i:][:3])
        for (x, y), color in screen(rgb).items():
            self.assertEqual(tuple(screenshot[3 * (640 * y + x):][:3]), color, (x, y))
        self.assertFalse(any(screenshot[:3 * 640 * (2 * TOP - 1)]))
        squares = COLUMNS * ROWS
        decoder, dma = report["devices"][DECODER], report["devices"][DMA]
        self.assertEqual({key: decoder[key] for key in ("commands", "blocks", "squares", "words_in", "words_out")}, dict(
            commands=3, blocks=6 * squares, squares=squares, words_in=len(self.words), words_out=192 * squares))
        self.assertEqual([dma[way] for way in ("mdec_in", "mdec_out", "gpu")], [
            dict(transfers=1, words=len(self.words)), dict(transfers=1, words=192 * squares),
            dict(transfers=COLUMNS, words=192 * squares)])

    def test_small_machine_shows_the_same(self):
        """The decoder brings its DMA channels, the R3000A with its memory, and the display."""
        machine = self.write("film.bhm", json.dumps(dict(
            schema_version="boothush.machine.v1", base=str(LOCK), hardware=[ARM, DECODER, PVR2])).encode())
        _, data, screenshot = self.shown("small", machine)
        _, full, other = self.shown("full", ALL)
        self.assertEqual((data, screenshot), (full, other))

    def test_decoder_takes_its_time(self):
        """9,000 squares a second, whatever the processor does meanwhile."""
        for until_us in (400, 800, 1200):
            squares = self.execute(decode(self.words), until_us=until_us)["devices"][DECODER]["squares"]
            self.assertAlmostEqual(squares, until_us * 9 / 1000 - 0.5, delta=0.75)

    def test_unsupported_functions_fault(self):
        def picture_mode(guest):
            guest.transfer(2, PIXELS, 16, 1, TO_DEVICE)

        def chopping(guest):
            guest.transfer(0, STREAM, 32, 1, TO_DEVICE | 0x100)

        def beyond(guest):
            guest.transfer(1, 0x1FFFF0, 32, 1, FROM_DEVICE)

        def interrupt(guest):
            guest.set(A0, 0x74, 0x00800000)

        def output(guest):
            guest.lw(T0, 0, A1)

        def no_tables(guest):
            guest.set(A1, 0, 0x30000001)
            guest.set(A1, 0, 0x04010401)

        for change, reason in ((picture_mode, "GP1(04h)"), (chopping, "one mode"), (beyond, "leaves the main memory"),
                               (interrupt, "interrupts"), (output, "DMA channel 1"), (no_tables, "tables first")):
            with self.subTest(change=change.__name__):
                guest = Player()
                change(guest)
                with self.assertRaises(BoardError) as error:
                    self.execute(guest)
                self.assertIn(reason, error.exception.report["fault"]["reason"])

    def test_older_board_keeps_its_limits(self):
        guest = Player()
        guest.lw(T0, 4, A1)
        with self.assertRaises(BoardError) as error:
            self.execute(guest, machine=OLD, mode=1)
        self.assertIn("no decoded window", error.exception.report["fault"]["reason"])
        with self.assertRaises(BoardError) as error:
            self.execute(Player(), machine=OLD)
        self.assertIn("display mode", error.exception.report["fault"]["reason"])


if __name__ == "__main__":
    unittest.main()
