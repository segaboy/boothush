"""Drive the v10 PS1 GPU from two original A32 programs, entirely in BootHush."""
from hashlib import sha256
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest


BOARD = Path(__file__).resolve().parents[1] / "boards/idea0002-full-v10.lock.json"
ARM, WORKER = "3do.cpu_arm60", "snes.addon_st018"
DRAM, RAM, VRAM = "3do.dram_2m", "snes.st018_ram_16k", "ps1.vram_1m"
X, Y = 32, 8  # Nonzero display origin inside 1024x512 VRAM.
RED, GREEN, BLUE = (255, 0, 0), (0, 255, 0), (0, 0, 255)
WHITE, YELLOW = (255, 255, 255), (255, 255, 0)


def pair(x, y):
    return x | (y << 16)


def point(x, y):
    return pair(X + x, Y + y)


def video_address(x, y):
    return 2 * (y * 1024 + x)


class Guest:
    """Straight-line A32 with a literal pool and DRAM+0x3000 rendezvous."""
    def __init__(self, worker=False):
        # r0 = GP0, r2 = DRAM base in the current master's address space.
        self.code = [0xe3a00407, 0xe3a02402 if worker else 0xe3a02000,
                     0xe2822a03]  # add r2,r2,#0x3000
        self.pool = []

    def write(self, offset, *words):
        for value in words:
            self.pool.append((len(self.code), value))
            self.code.extend((0xe59f1000, 0xe5801000 | offset))  # ldr literal / str r1,[r0,#off]

    def status(self, offset):
        self.code.extend((0xe5901004, 0xe5821000 | offset))  # read GPUSTAT / store at r2+offset

    def wait(self, value):
        self.code.extend((0xe5921000, 0xe3510000 | value, 0x1afffffc))  # ldr / cmp / bne

    def signal(self, value):
        self.code.extend((0xe3a01000 | value, 0xe5821000))

    def image(self):
        words = [*self.code, 0xeafffffe]  # b .
        for pos, value in self.pool:
            distance = 4 * (len(words) - pos - 2)
            if not 0 <= distance < 4096:
                raise ValueError("literal out of range")
            words[pos] |= distance
            words.append(value)
        return struct.pack(f"<{len(words)}I", *words)


def scene(enabled=True):
    arm, worker = Guest(), Guest(worker=True)
    arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10))
    arm.status(4)
    arm.signal(1)
    worker.wait(1)
    worker.write(4, 0x03000000 if enabled else 0x03000001)
    worker.status(8)
    # Fill yellow. Set an inclusive draw area exactly covering the display.
    worker.write(0, 0x0200ffff, point(0, 0), pair(320, 240),
                 0xe3000000 | X | (Y << 10), 0xe4000000 | (X+319) | ((Y+239) << 10),
                 0xe5000000 | (-4 & 2047) | (3 << 11),  # signed offset (-4,+3)
                 0x600000ff, point(1, 0), pair(8, 4), 0xe5000000,
                 0xe6000001, 0x600000ff, point(8, 2), pair(2, 2),  # set mask
                 0xe6000002, 0x60ff0000, point(8, 2), pair(4, 2),  # respect mask
                 0xe6000000)
    # Direct-color white texel at (512,0). Two triangles, then two quads,
    # sample it with half green modulation or raw color, bypassing modulation.
    page = (2 << 7) | 8
    worker.write(0, 0xa0000000, pair(512, 0), pair(1, 1), 0x7fff)
    for i, cmd in enumerate((0x200000ff, 0x2800ff00, 0x24004000,
                             0x25004000, 0x2c004000, 0x2d004000)):
        packet = [cmd]
        for j, (dx, dy) in enumerate(((0, 0), (16, 0), (0, 16), (16, 16))):
            if j == 3 and not cmd & 0x08000000:
                break
            packet.append(point(10 + i*20 + dx, 10 + dy))
            if cmd & 0x04000000:
                packet.append(page << 16 if j == 1 else 0)
        worker.write(0, *packet)

    # CLUT indices 0/1/2 = transparent/red/green. The trailing halfword
    # 0x7fff of the three-texel upload must not overwrite a fourth entry.
    clut = ((256 << 6) | (512 >> 4)) << 16
    worker.write(0, 0xa0000000, pair(512, 256), pair(3, 1), 0x001f0000, 0x7fff03e0,
                 0xa0000000, pair(640, 0), pair(1, 1), 0x1021,
                 0xe100000a, 0x65000000, point(10, 40), clut, pair(4, 1),
                 0xa0000000, pair(704, 0), pair(2, 1), 0x02000102,
                 0xe100008b, 0x64404040, point(20, 40), clut, pair(4, 1),
                 # Force both UV bit 3 values to one. UV (0,0) becomes (8,8).
                 0xa0000000, pair(520, 8), pair(1, 1), 0x03e0,
                 0xe1000000 | page, 0xe2008421, 0x65000000, point(30, 40), 0, pair(1, 1))
    worker.signal(2)
    arm.wait(2)
    arm.code.extend((0xe3a03405, 0xe5831008))  # publish via 0x05000008
    # A later write changes VRAM but must not change the latched PPM.
    arm.write(0, 0x60ff0000, point(0, 0), pair(1, 1))
    return arm.image(), worker.image()


class GpuTests(unittest.TestCase):
    def boot(self, programs, overlay=None, fault=False, activity=False):
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as temp:
            root = Path(temp)
            images = []
            for cpu, bank, sp, data in ((ARM, DRAM, 0x1ffff0, programs[0]),
                                        (WORKER, RAM, 0x3ff0, programs[1])):
                name = cpu + ".bin"
                (root / name).write_bytes(data)
                images.append(dict(cpu_id=cpu, target_id=bank, path=name, offset=0,
                                   entry_pc=0, init_sp=sp))
            manifest = root / "images.json"
            manifest.write_text(json.dumps({
                "schema_version": "boothush.guest_images.v1",
                "board_lock_sha256": json.loads(BOARD.read_bytes())["lock_sha256"],
                "images": images,
            }), encoding="ascii")
            cmd = [EXE, "--machine", "custom", "--board", BOARD, "--images", manifest,
                   "--ticks", "10000", "--timeout-ms", "5000"]
            if not fault:
                cmd.extend(["--evidence", root / "capture",
                            "--inspect-bank", f"{DRAM}:0x3000:12",
                            "--inspect-bank", f"{VRAM}:{video_address(X, Y)}:4",
                            "--inspect-bank", f"{VRAM}:{video_address(X+8, Y+2)}:8",
                            "--inspect-bank", f"{VRAM}:{video_address(512, 256)}:8",
                            "--inspect-bank", f"{VRAM}:{video_address(X-1, Y+3)}:4"])
            if overlay:
                cmd.extend(["--overlay", overlay])
            if activity:
                cmd.extend(["--activity-json", root / "activity.json"])
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=10,
                                  creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            self.assertEqual(proc.returncode, int(fault), (proc.stdout + proc.stderr)[:900])
            result = json.loads(proc.stdout)
            if fault:
                self.assertEqual(result["status"], "bus_fault")
                return result["fault"]
            self.assertEqual(result["status"], "tick_limit")
            self.assertEqual(result["trace"]["dropped"], 0)
            self.assertEqual(result["video"]["published_frames"], 1)
            self.assertEqual(set(result["masters"]), {ARM, WORKER})
            frame = (root / "capture" / "frame.ppm").read_bytes()
            self.assertEqual(sha256(frame).hexdigest(), result["video"]["frame_ppm_sha256"])
            header = b"P6\n320 240\n255\n"
            self.assertTrue(frame.startswith(header))
            self.assertEqual(len(frame), len(header) + 320*240*3)
            self.assertEqual((root / (WORKER + ".bin")).read_bytes(), programs[1])
            if activity:
                result["activity"] = json.loads((root / "activity.json").read_bytes())
            return result, frame[len(header):]

    def test_packets_scanout_overlay_and_replay(self):
        programs = scene()
        result, rgb = self.boot(programs)
        status, origin, mask, clut, edge = [bytes.fromhex(r["bytes"]) for r in result["inspections"]]
        ack, before, after = struct.unpack("<3I", status)
        self.assertEqual((ack, before >> 23 & 1, after >> 23 & 1), (2, 1, 0))
        self.assertEqual(struct.unpack("<2H", origin), (0x7c00, 0x03ff))
        self.assertEqual(struct.unpack("<4H", mask), (0x801f, 0x801f, 0x7c00, 0x7c00))
        self.assertEqual(struct.unpack("<4H", clut), (0, 31, 0x03e0, 0))
        self.assertEqual(struct.unpack("<2H", edge), (0, 31))
        gpu = result["devices"]["ps1.gpu"]
        self.assertEqual((gpu["triangles"], gpu["rectangles"], gpu["uploads"], gpu["fills"]),
                         (9, 7, 5, 1))
        self.assertEqual((gpu["gp1_words"], gpu["gp0_words"], gpu["gp0_st018"],
                          gpu["gp0_arm60"], gpu["unpublished_gp0_words"]), (4, 100, 97, 3, 3))
        self.assertFalse(gpu["pending"])
        self.assertEqual(gpu["display_reads"], 320*240)
        self.assertGreater(gpu["pixels_written"], 320*240)
        self.assertGreater(gpu["vram_reads"], gpu["display_reads"])

        def check(x, y, *colors):
            start = (320*y + x)*3
            self.assertEqual(rgb[start:start + 3*len(colors)], b"".join(map(bytes, colors)), (x, y))

        check(0, 0, YELLOW)  # now blue in VRAM
        check(319, 239, YELLOW)
        check(0, 2, YELLOW)
        check(0, 3, RED, RED, RED, RED, RED, YELLOW)
        check(8, 2, RED, RED, BLUE, BLUE)
        half_green = (0, 123, 0)
        for i, color in enumerate((RED, GREEN, half_green, WHITE, half_green, WHITE)):
            x = 10 + 20*i
            check(x+2, 12, color)
            check(x+13, 23, color if i in (1, 4, 5) else YELLOW)
            check(x+16, 12, YELLOW)
        check(10, 40, RED, GREEN, YELLOW, RED)
        check(20, 40, half_green, (123, 0, 0), YELLOW, half_green)
        check(30, 40, GREEN)
        repeat, again = self.boot(programs)
        self.assertEqual(again, rgb)
        for key in ("masters", "inspections", "video"):
            self.assertEqual(result[key], repeat[key], key)
        self.assertEqual(gpu, repeat["devices"]["ps1.gpu"])

        # Change only the worker's CLUT upload literal. All three uses of red
        # must turn blue, preserving the modulated intensity and every other byte.
        pos = programs[1].index(struct.pack("<II", 0x001f0000, 0x7fff03e0))
        modified, actual = self.boot(programs, f"{RAM}:0x{pos:x}:0000007c")
        self.assertEqual(modified["inspections"][3]["bytes"], "0000007ce0030000")
        expected = bytearray(rgb)
        for x, level in ((10, 255), (13, 255), (21, 123)):
            start = (320*40 + x)*3
            expected[start:start+3] = bytes((0, 0, level))
        self.assertEqual(sha256(expected).digest(), sha256(actual).digest())

    def test_disabled_scanout_is_black(self):
        result, rgb = self.boot(scene(enabled=False))
        self.assertEqual(result["inspections"][1]["bytes"], "007cff03")
        self.assertFalse(any(rgb))

    def test_wrapped_fill_and_display_spans(self):
        arm = Guest()
        # Last five pixels of row 511, then wrap to X=0. The next row is Y=0.
        arm.write(4, 0, 0x08000001, 0x05000000 | 1019 | (511 << 10), 0x03000000)
        # Fill rounds to X=1008, width=32. The clipped flat rectangle writes
        # three pixels over that fill. A zero-width fill changes no counters
        # except the command count.
        arm.write(0, 0x020000ff, pair(1019, 511), pair(17, 2),
                  0x02ffffff, pair(1019, 511), pair(0, 2),
                  0xe3000001, 0xe4000003, 0x6000ff00, pair(0, 0), pair(12, 1))
        arm.code.extend((0xe3a03405, 0xe5831008))
        result, rgb = self.boot((arm.image(), Guest(worker=True).image()), activity=True)
        expected = bytearray(320*240*3)
        expected[:63] = expected[960:1023] = bytes(RED)*21
        expected[978:987] = bytes(GREEN)*3
        self.assertEqual(rgb, expected)
        gpu = result["devices"]["ps1.gpu"]
        self.assertEqual((gpu["fills"], gpu["pixels_written"], gpu["vram_reads"]), (2, 67, 76800))
        bank = result["activity"]["banks"][VRAM]
        self.assertEqual((bank["unique_written_bytes"], bank["populated_bytes"]), (128, 128))
        self.assertEqual((bank["read_end_exclusive"], bank["write_end_exclusive"]), (1 << 20, 1 << 20))

    def test_affine_rounding_on_half_ties_and_maximum_extent(self):
        for width, height, uv in ((6, 6, 3), (1023, 511, 255)):
            arm = Guest()
            arm.write(4, 0, 0x08000001, 0x03000000)
            # An 8x8 direct-color texture with an identifiable word per texel.
            arm.write(0, 0xe3000000, 0xe4000000 | 319 | (239 << 10), 0xe20003ff,
                      0xa0000000, pair(512, 256), pair(8, 8),
                      *(pair(i, i+1) for i in range(1, 65, 2)),
                      0x25000000, 0, uv | (uv << 8), pair(width, 0), 0x01180000 | (uv << 8),
                      pair(0, height), uv)
            arm.code.extend((0xe3a03405, 0xe5831008))
            _, rgb = self.boot((arm.image(), Guest(worker=True).image()))
            expected = bytearray(320*240*3)
            for y in range(240):
                for x in range(320):
                    if x*height + y*width >= width*height:
                        break
                    u = (uv*(width-x) + width//2) // width
                    v = (uv*(height-y) + height//2) // height
                    color = 1 + (u & 7) + 8*(v & 7)
                    for channel in range(3):
                        level = (color >> (5*channel)) & 31
                        expected[(y*320+x)*3 + channel] = (level << 3) | (level >> 2)
            self.assertEqual(sha256(rgb).digest(), sha256(expected).digest(), (width, height))

    def test_textured_quad_wrap_and_shared_edge(self):
        arm = Guest()
        arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10), 0x03000000)
        # Cancel an unfinished transfer. GP1(01) must preserve display state.
        arm.write(0, 0xa0000000, point(0, 0), pair(8, 1))
        arm.write(4, 0x01000000)
        arm.write(0, 0xe3000000, 0xe407ffff,
                  0x6000ffff, point(0, 0), pair(2, 2),
                  # Palette index 0 is opaque blue. 0x8000 is opaque black.
                  # Only the actual zero color at index 3 is transparent.
                  0xa0000000, pair(512, 256), pair(4, 1), 0x80007c00, 0x000003e0,
                  0xa0000000, pair(704, 0), pair(1, 2), 0x03020100,
                  # 8bpp page at X=704. The texture window wraps (64,64)
                  # back to (0,0), so each corner samples a distinct index.
                  0xe2000318, 0x2d000000,
                  point(0, 0), 0x40204040, point(2, 0), 0x008b4042,
                  point(0, 2), 0x00004240, point(2, 2), 0x00004242)
        arm.code.extend((0xe3a03405, 0xe5831008))
        result, rgb = self.boot((arm.image(), Guest(worker=True).image()))
        self.assertEqual(rgb[:6], bytes(BLUE + (0, 0, 0)))
        self.assertEqual(rgb[960:966], bytes(GREEN + YELLOW))
        self.assertEqual(result["inspections"][1]["bytes"], "007c0080")
        gpu = result["devices"]["ps1.gpu"]
        # Four background pixels, six upload pixels and three opaque samples.
        # Exactly four index reads and four palette reads across both triangles.
        self.assertEqual((gpu["uploads"], gpu["triangles"], gpu["pixels_written"]), (2, 2, 13))
        self.assertEqual(gpu["vram_reads"] - gpu["display_reads"], 8)

    def test_translucent_quads_use_clut_stp_and_packet_blend_mode(self):
        arm = Guest()
        arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10), 0x03000000)
        # Blue destination. The two 4bpp rows run in opposite directions.
        # CLUT entries are STP red, opaque green, transparent and STP black.
        arm.write(0, 0xe3000000, 0xe407ffff, 0x02ff0000, point(0, 0), pair(16, 4),
                  0xa0000000, pair(512, 256), pair(4, 1), 0x03e0801f, 0x80000000,
                  0xa0000000, pair(640, 0), pair(1, 2), 0x01233210,
                  # Raw with zero command color. Average only STP entries.
                  0x2f000000, point(0, 0), 0x40200000, point(4, 0), 0x000a0004,
                  point(0, 2), 0x0200, point(4, 2), 0x0204,
                  # Modulate by half, then add at quarter strength. Force
                  # the mask on writes without blending the green entry.
                  0xe6000001,
                  0x2e404040, point(8, 2), 0x40200000, point(12, 2), 0x006a0004,
                  point(8, 4), 0x0200, point(12, 4), 0x0204)
        arm.code.extend((0xe3a03405, 0xe5831008))
        result, rgb = self.boot((arm.image(), Guest(worker=True).image()))
        raw = [(123, 0, 123), GREEN, BLUE, (0, 0, 123)]
        modulated = [(24, 0, 255), (0, 123, 0), BLUE, BLUE]
        for offset, row in ((0, raw), (1944, modulated)):
            self.assertEqual(rgb[offset:offset + 12], b"".join(map(bytes, row)))
            self.assertEqual(rgb[offset + 960:offset + 972], b"".join(map(bytes, reversed(row))))
        self.assertEqual(result["inspections"][1]["bytes"], "0fbce003")
        mask = bytes.fromhex(result["inspections"][2]["bytes"])
        self.assertEqual(struct.unpack("<4H", mask), (0xfc03, 0x81e0, 0x7c00, 0xfc00))
        gpu = result["devices"]["ps1.gpu"]
        self.assertFalse(gpu["pending"])
        self.assertEqual((gpu["gp0_words"], gpu["triangles"], gpu["uploads"]), (33, 4, 2))
        # A shared diagonal must never blend twice. Each covered pixel
        # reads an index and a CLUT word. Only eight read the destination.
        self.assertEqual(gpu["vram_reads"] - gpu["display_reads"], 16 * 2 + 8)
        self.assertEqual(gpu["pixels_written"], 64 + 6 + 12)

    def test_triangle_spans_match_scalar_coverage_and_traffic(self):
        # Load the same image in 4bpp, 8bpp and direct color. Only the
        # texture page changes. Exercise clipped, dithered draws with
        # negative UV slopes, transparent gaps, and mixed STP entries,
        # with and without E6 forcing the mask bit.
        def draw(page, track, force):
            arm = Guest()
            arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10), 0x03000000)
            arm.write(0, 0xe3000000 | X | (Y << 10),
                      0xe4000000 | (X + 29) | ((Y + 22) << 10), 0xe1000200,
                      0x02ff0000, point(0, 0), pair(32, 24),
                      0xa0000000, pair(512, 256), pair(4, 1), 0x03e0801f, 0x80000000,
                      0xa0000000, pair(640, 0), pair(1, 2), 0x01233210,
                      0xa0000000, pair(704, 0), pair(2, 2), 0x03020100, 0x00010203,
                      0xa0000000, pair(768, 0), pair(4, 2), 0x03e0801f, 0x80000000, 0x00008000, 0x801f03e0,
                      0xe6000000 | force)
            for i, cmd in enumerate((0x2c, 0x2d, 0x2e, 0x2f)):
                y = 6 * i
                arm.write(0, (cmd << 24) | 0x808155,
                          point(-3, y - 2), 0x40200103, point(25, y + 1), (page | (i << 5)) << 16,
                          point(7, y + 7), 3, point(36, y + 9), 0x0100)
            # Paint whatever has no mask bit, so the picture shows it.
            arm.write(0, 0xe6000002, 0x60ffffff, point(0, 0), pair(32, 24))
            arm.code.extend((0xe3a03405, 0xe5831008))
            return self.boot((arm.image(), Guest(worker=True).image()), activity=track)

        pictures = []
        for force in (0, 1):
            reference, expected = draw(0x0a, True, force)
            wanted = reference["devices"]["ps1.gpu"]
            pictures.append(expected)
            for page, track in ((0x8b, False), (0x8b, True), (0x10c, False), (0x10c, True)):
                with self.subTest(force=force, page=hex(page), track=track):
                    result, rgb = draw(page, track, force)
                    gpu, samples = dict(result["devices"]["ps1.gpu"]), 0
                    self.assertEqual(rgb, expected)
                    if page & 0x100:
                        # A direct color has no palette entry to fetch.
                        samples = wanted["vram_reads"] - gpu["vram_reads"]
                        self.assertGreater(samples, 200)
                        gpu["vram_reads"] += samples
                    self.assertEqual(gpu, wanted)
                    if track:
                        bank, other = (dict(r["activity"]["banks"][VRAM]) for r in (result, reference))
                        bank["reads"] += samples
                        if samples:  # Its last halfword is the texture's, not the palette's.
                            self.assertEqual(bank.pop("read_end_exclusive"), video_address(X+320, Y+239))
                            other.pop("read_end_exclusive")
                        self.assertEqual(bank, other)
        self.assertNotEqual(*pictures)

    def test_frame_as_its_own_texture(self):
        # Smear a marked picture by averaging it with itself a few pixels
        # away, as a racing game does at speed. Each quad reads what the
        # rows above and the pixels to the left have just become. The
        # reference is a scalar model in Python.
        frame = {}
        box = [(x, y, 24 + 3*(x % 5), 10 + y % 7, (37*x + 91*y) * 0x10305 & 0xffffff)
               for y in range(0, 60, 15) for x in range(0, 100, 25)]
        quads = ((0, 0, 64, 32, 3, 2), (64, 0, 110, 32, -3, 2), (0, 32, 64, 70, 2, -3), (64, 32, 110, 70, -5, -4))

        def triangle(corners):
            (ax, ay, *_), (bx, by, *_), (cx, cy, *_) = corners
            area = (ay - by)*(cx - ax) + (bx - ax)*(cy - ay)
            if area < 0:
                return triangle((corners[0], corners[2], corners[1]))
            edges = []
            for (px, py, *_), (qx, qy, *_) in ((corners[1], corners[2]), (corners[2], corners[0]), (corners[0], corners[1])):
                edges.append((px, py, py - qy, qx - px))
            for y in range(min(ay, by, cy), max(ay, by, cy)):
                for x in range(min(ax, bx, cx), max(ax, bx, cx)):
                    w = [(x-px)*dx + (y-py)*dy for px, py, dx, dy in edges]
                    if any(v < 0 or not v and not (dx > 0 or not dx and dy > 0) for v, (_, _, dx, dy) in zip(w, edges)):
                        continue
                    u, v = ((sum(a*c[i] for a, c in zip(w, corners)) + area//2)//area for i in (2, 3))
                    front, back = frame.get((u, v), 0), frame.get((x, y), 0)
                    if front:
                        frame[x, y] = 0x8000 | sum(((front >> s & 31) + (back >> s & 31) >> 1) << s for s in (0, 5, 10))

        arm = Guest()
        arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10), 0x03000000)
        arm.write(0, 0xe3000000, 0xe407ffff, 0x02000000, 0, pair(480, 256), 0xe6000001)
        for x, y, w, h, color in box:
            arm.write(0, 0x60000000 | color, point(x, y), pair(w, h))
            for py in range(y, y + h):
                for px in range(x, x + w):
                    frame[X+px, Y+py] = 0x8000 | color >> 3 & 31 | color >> 6 & 0x3e0 | color >> 9 & 0x7c00
        for x0, y0, x1, y1, dx, dy in quads:
            corners = [(X+x, Y+y, X+x+dx if x else X, Y+y+dy if y else Y) for y in (y0, y1) for x in (x0, x1)]
            words = [0x2f000000]
            for i, (x, y, u, v) in enumerate(corners):
                words += pair(x, y), u | v << 8 | (0x100 << 16 if i == 1 else 0)
            arm.write(0, *words)
            triangle(corners[:3])
            triangle(corners[1:])
        arm.code.extend((0xe3a03405, 0xe5831008))
        expected = bytes(c << 3 | c >> 2 for y in range(240) for x in range(320)
                         for c in (frame.get((X+x, Y+y), 0) >> s & 31 for s in (0, 5, 10)))
        for track in (False, True):
            result, rgb = self.boot((arm.image(), Guest(worker=True).image()), activity=track)
            self.assertEqual(rgb, expected)

    def test_shaded_palette_reuse_matches_uncached_4bpp(self):
        # Large indexed draws use a cached modulation table. Replace its
        # source in place, toggle dither, and vary all four blend modes.
        # The first texel is nonzero red but can modulate to black. The
        # next is transparent and must leave the destination unchanged.
        def draw(page, tracking):
            arm = Guest()
            arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10), 0x03000000)
            arm.write(0, 0xe3000000, 0xe407ffff,
                      0x02ff0000, point(0, 0), pair(320, 240),
                      0xa0000000, pair(640, 0), pair(1, 1), 0x3210,
                      0xa0000000, pair(704, 0), pair(2, 1), 0x03020100)
            for y, entry in enumerate((0xffdf8001, 0xc7e00001)):
                arm.write(0, 0xa0000000, pair(512, 256), pair(4, 1),
                          entry & 0xffff, (entry & 0xffff0000) | 0x3a57)
                for i in range(5):
                    for j in range(2):
                        x, top = i*64, y*96 + j*48
                        mode = page | ((i & 3) << 5)
                        arm.write(0, 0xe1000000 | (j << 9),
                                  0x2eae5510 if i < 4 else 0x2cae5510,
                                  point(x, top), 0x40200000, point(x+64, top), (mode << 16) | 3,
                                  point(x, top+48), 0, point(x+64, top+48), 3)
            arm.code.extend((0xe3a03405, 0xe5831008))
            return self.boot((arm.image(), Guest(worker=True).image()), activity=tracking)

        reference, expected = draw(0x0a, True)
        for track in (False, True):
            result, rgb = draw(0x8b, track)
            self.assertEqual(rgb, expected)
            self.assertEqual(result["devices"]["ps1.gpu"], reference["devices"]["ps1.gpu"])
            if track:
                self.assertEqual(result["activity"]["banks"][VRAM], reference["activity"]["banks"][VRAM])

    def test_opaque_cached_page_boundaries_and_flat_edges(self):
        # Draw a skewed 8bpp quad ending at the last byte in row 255,
        # followed by a page that wraps into column zero. Match a scalar
        # 4bpp draw, including CLUT transparency and nonzero masked black.
        def draw(wide, tracking):
            arm = Guest()
            arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10), 0x03000000)
            arm.write(0, 0xe3000000 | X | (Y << 10),
                      0xe4000000 | (X + 195) | ((Y + 143) << 10), 0xe1000200,
                      0x02ff0000, point(0, 0), pair(320, 150),
                      0xa0000000, pair(512, 256), pair(4, 1), 0x03e08001, 0xffdf0000,
                      0xa0000000, pair(640 + 63, 254), pair(1, 2), 0x01233210,
                      0xa0000000, pair(1022, 254), pair(2, 2), 0x03020100, 0x00010203,
                      0xa0000000, pair(62, 254), pair(2, 2), 0x03020100, 0x00010203)
            for i, page in enumerate((0x8e, 0x8f)):
                x = 90*i
                arm.write(0, 0x2c9a5510, point(x-8, 15), 0x4020ffff,
                          point(x+104, 1), ((page if wide else 0x0a) << 16) | 0xfefc,
                          point(x+18, 152), 0xfeff, point(x+108, 136), 0xfffc)
            # Force the mask on a flat, clipped quad and overwrite only
            # unprotected pixels with a second flat triangle.
            arm.write(0, 0xe6000001, 0x280000ff,
                      point(-4, 0), point(25, 0), point(0, 8), point(36, 13),
                      0xe6000002, 0x2000ff00, point(-8, 0), point(0, 26), point(52, 0))
            arm.code.extend((0xe3a03405, 0xe5831008))
            return self.boot((arm.image(), Guest(worker=True).image()), activity=tracking)

        reference, expected = draw(False, True)
        self.assertEqual(expected[:3], bytes(RED))
        self.assertEqual(expected[90:93], bytes(GREEN))
        for tracking in (False, True):
            result, rgb = draw(True, tracking)
            self.assertEqual(rgb, expected)
            self.assertEqual(result["devices"]["ps1.gpu"], reference["devices"]["ps1.gpu"])
            if tracking:
                self.assertEqual(result["activity"]["banks"][VRAM], reference["activity"]["banks"][VRAM])

    def test_indexed_palette_feedback_in_draw_order(self):
        # The CLUT is on the first row of the target. Modulating the first
        # pixel changes the color sampled by every later pixel.
        def draw(page):
            arm = Guest()
            arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10), 0x03000000)
            clut = ((Y << 6) | (X >> 4)) << 16
            arm.write(0, 0xe3000000, 0xe407ffff,
                      0xa0000000, point(0, 0), pair(1, 1), 0x7fff,
                      0x2c404040, point(0, 0), clut, point(64, 0), page << 16,
                      point(0, 64), 0, point(64, 64), 0)
            arm.code.extend((0xe3a03405, 0xe5831008))
            return self.boot((arm.image(), Guest(worker=True).image()), activity=True)

        reference, expected = draw(0x0a)
        result, rgb = draw(0x8b)
        self.assertEqual(rgb, expected)
        self.assertEqual(rgb[:6], bytes((123,123,123,57,57,57)))
        self.assertEqual(result["devices"]["ps1.gpu"], reference["devices"]["ps1.gpu"])
        self.assertEqual(result["activity"]["banks"][VRAM], reference["activity"]["banks"][VRAM])

    def test_flat_blend_modes_and_protected_destination(self):
        arm = Guest()
        arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10), 0x03000000)
        # B=(9,28,3), F=(7,13,6) in 5-bit RGB. Both red values are
        # odd, the green sum overflows and the blue difference is negative.
        arm.write(0, 0xe3000000, 0xe407ffff, 0x0218e048, point(0, 0), pair(16, 3))
        for i in range(4):
            arm.write(0, 0xe1000000 | (i << 5), 0x62306838, point(i, 0), pair(1, 1))
        # Force the mask on an additive draw. The subtract pass may
        # change only the neighboring pixel. A fill always ignores E6.
        arm.write(0, 0xe1000020, 0xe6000001, 0x62306838, point(8, 2), pair(1, 1),
                  0xe1000040, 0xe6000002, 0x62306838, point(8, 2), pair(2, 1),
                  0xe6000003, 0x020000ff, point(0, 1), pair(16, 1))
        arm.code.extend((0xe3a03405, 0xe5831008))
        programs = arm.image(), Guest(worker=True).image()
        result, rgb = self.boot(programs)
        self.assertEqual(rgb[:12], bytes((66, 165, 33, 132, 255, 74, 16, 123, 0, 82, 255, 33)))
        self.assertEqual(rgb[960:1008], bytes(RED)*16)
        mask = bytes.fromhex(result["inspections"][2]["bytes"])
        self.assertEqual(struct.unpack("<4H", mask), (0xa7f0, 0x01e2, 0x0f89, 0x0f89))
        gpu = result["devices"]["ps1.gpu"]
        self.assertEqual((gpu["rectangles"], gpu["pixels_written"]), (6, 70))
        self.assertEqual(gpu["vram_reads"] - gpu["display_reads"], 7)
        replay, repeated = self.boot(programs)
        self.assertEqual((rgb, gpu), (repeated, replay["devices"]["ps1.gpu"]))

    def test_sprite_blend_uses_resolved_stp(self):
        arm = Guest()
        arm.write(4, 0, 0x08000001, 0x05000000 | X | (Y << 10), 0x03000000)
        # The same four words serve as direct texels and CLUT entries.
        # Red, STP red, transparent, STP black. Average over blue.
        clut = ((256 << 6) | (512 >> 4)) << 16
        arm.write(0, 0xe3000000, 0xe407ffff, 0x02ff0000, point(0, 0), pair(16, 3),
                  0xa0000000, pair(512, 256), pair(4, 1), 0x801f001f, 0x80000000,
                  0xe1000118, 0x67000000, point(0, 0), 0, pair(4, 1),
                  # Opaque raw command leaves both red samples unchanged.
                  0x65000000, point(0, 1), 0, pair(4, 1),
                  # Halve red before blending. E6 forces bit 15 on the
                  # first result without enabling blending on CLUT[0].
                  0xa0000000, pair(640, 0), pair(1, 1), 0x3210,
                  0xe100000a, 0xe6000001, 0x66404040, point(8, 2), clut, pair(4, 1))
        arm.code.extend((0xe3a03405, 0xe5831008))
        result, rgb = self.boot((arm.image(), Guest(worker=True).image()))
        half_blue = (0, 0, 123)
        self.assertEqual(rgb[:12], bytes(RED + (123, 0, 123) + BLUE + half_blue))
        self.assertEqual(rgb[960:972], bytes(RED + RED + BLUE + (0, 0, 0)))
        self.assertEqual(rgb[1944:1956], bytes((123, 0, 0, 57, 0, 123) + BLUE + half_blue))
        self.assertEqual(result["inspections"][1]["bytes"], "1f000fbc")
        mask = bytes.fromhex(result["inspections"][2]["bytes"])
        self.assertEqual(struct.unpack("<4H", mask), (0x800f, 0xbc07, 0x7c00, 0xbc00))
        gpu = result["devices"]["ps1.gpu"]
        # Eight direct reads, eight index/CLUT reads and four blends.
        self.assertEqual(gpu["vram_reads"] - gpu["display_reads"], 20)
        self.assertEqual(gpu["pixels_written"], 48 + 5 + 9)

    def test_register_faults(self):
        for master, op, value, address, width, reason in (
            (ARM, 0xe5801000, 0xff000000, 0, 4, "ps1_gpu_command"),
            (ARM, 0xe5801000, 0x22000000, 0, 4, "ps1_gpu_command"),  # translucent polygon
            (WORKER, 0xe5801000, 0x6a000000, 0, 4, "ps1_gpu_command"),  # fixed-size rectangle
            (WORKER, 0xe5801004, 0x08000011, 4, 4, "ps1_gpu_command"),
            (ARM, 0xe5901000, 0, 0, 4, "invalid_register_access"),
            (WORKER, 0xe5c01000, 0, 0, 1, "illegal_access_width"),
            (ARM, 0xe5d01004, 0, 4, 1, "illegal_access_width"),
        ):
            with self.subTest(master=master, op=hex(op)):
                # mov r0,#GP0 / ldr r1,[pc,#4] / register access / b . / word
                probe = struct.pack("<5I", 0xe3a00407, 0xe59f1004, op, 0xeafffffe, value)
                idle = struct.pack("<I", 0xeafffffe)
                fault = self.boot((probe, idle) if master == ARM else (idle, probe), fault=True)
                self.assertEqual((fault["master"], fault["device"], fault["address"],
                                  fault["width"], fault["code"]),
                                 (master, "ps1.gpu", 0x07000000 + address, width, reason))


if __name__ == "__main__":
    EXE = Path(sys.argv.pop(1)).resolve(strict=True)
    unittest.main()
