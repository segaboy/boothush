"""Publish banked Dreamcast RAM with an original 6502 guest, without a window."""

from hashlib import sha256
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

sys.path.insert(0, str(ROOT / "examples"))
import player

CPU = "atari7800.cpu_6502c"
RAM = "dreamcast.main_ram_16m"
PORT = "board.player_io"
OFFSET = 0x4000
HEADER = b"P6\n320 240\n255\n"

# Select page 1, copy both controller bytes to the first two pixels, publish,
# delay about 23 ms, repeat, then overwrite the first pixel without publishing.
POLL = bytes.fromhex("ad 00 60 8d 00 80 ad 01 60 8d 01 80 8d 02 60")
DELAY = bytes.fromhex("a0 20 a2 00 ca d0 fd 88 d0 f8")
PROGRAM = bytes.fromhex("a9 01 8d f0 7f") + POLL + DELAY + POLL + bytes.fromhex("a9 ff 8d 00 80")
PROGRAM += b"\x4c" + (512 + len(PROGRAM)).to_bytes(2, "little")  # JMP to self


def write_json(path, doc):
    path.write_text(json.dumps(doc), encoding="utf-8")
    return path


class MachinePlayerTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.player = dict(cpu=CPU, memory=RAM, port=0x6000, offset=OFFSET)
        self.machine = write_json(self.root / "test.bhm", {
            "schema_version": "boothush.machine.v1",
            "base": str(ROOT / "boards" / "idea0002-full-v17.lock.json"),
            "hardware": [CPU, RAM], "board_id": "player-test", "boot_cpu": CPU,
            "player": self.player,
        })
        self.lock = self.root / "test.lock.json"
        self.digest = self.invoke(0, "--board-resolve", self.machine, "--output", self.lock)["lock_sha256"]

    def invoke(self, expected, *args):
        rc, out, err = run_bh(*args)
        self.assertEqual(rc, expected, (out + err)[:1200])
        return json.loads(out)

    def execute(self, *args, board=None, code=PROGRAM, buttons=0x2E0, expected=0):
        (self.root / "guest.bin").write_bytes(code)
        image = dict(path="guest.bin", sha256=sha256(code).hexdigest(), cpu_id=CPU,
                     target_id=RAM, offset=512, entry_pc=512)
        images = write_json(self.root / "images.json", dict(board_lock_sha256=self.digest, images=[image]))
        schedule = write_json(self.root / "events.json", {"events": [
            dict(time_ns=0, device_id=PORT, pin="buttons", value=buttons),
            # Between the first low and high read. A torn poll would return 0x01E0.
            dict(time_ns=6000, device_id="board.play_controls", pin="buttons", value=0x11C),
            dict(time_ns=50000000, device_id=PORT, pin="buttons", value=0),
        ]})
        return self.invoke(expected, "--machine", "custom", "--board", board or self.machine,
                           "--images", images, "--input", schedule, "--ticks", 100000,
                           "--until-us", 40000, "--timeout-ms", 5000,
                           "--inspect-bank", f"{RAM}:{OFFSET}:2", *args)

    def test_two_frames_and_latched_inputs(self):
        evidence = self.root / "run"
        result = self.execute("--evidence", evidence, "--video-fps", 60)
        self.assertEqual(result["status"], "guest_time_limit")
        self.assertEqual(result["input_accounting"],
                         dict(scheduled=3, delivered=2, pending=1, controls_reads=4, riot_io_reads=0))
        video = result["video"]
        self.assertEqual(video["player_io"], self.player)
        self.assertEqual(video["source_format"], "RGB332")
        self.assertEqual(video["published_frames"], 2)
        self.assertEqual(video["dropped_frames"], 0)
        self.assertEqual([s["publication"] for s in video["samples"]], [1, 2])
        for sample, colors in zip(video["samples"], ("ff0000 0000aa", "00ff00 000055")):
            expected = HEADER + bytes.fromhex(colors) + bytes(320 * 240 * 3 - 6)
            self.assertEqual((evidence / "frames" / sample["file"]).read_bytes(), expected)
            self.assertEqual(sample["sha256"], sha256(expected).hexdigest())
        self.assertEqual((evidence / "frame.ppm").read_bytes(), expected)
        self.assertEqual(result["inspections"][0]["bytes"].lower(), "ff01")
        trace = [json.loads(line) for line in (evidence / "trace.jsonl").read_text().splitlines()]
        self.assertEqual([(r["address"], r["value"]) for r in trace if r["op"] == "controls_read"],
                         [(0x6000, 224), (0x6001, 2), (0x6000, 28), (0x6001, 1)])
        self.assertEqual([r["time_ns"] for r in trace if r["op"] == "present"][-1], video["last_publish_ns"])
        replay = self.execute("--check-stream", board=self.lock)
        self.assertEqual(replay["play"]["input"], "headless")
        self.assertEqual(replay["play"]["mixed_samples"], 0)
        self.assertEqual(replay["video"]["last_publish_ns"], video["last_publish_ns"])
        self.assertEqual(replay["input_accounting"], result["input_accounting"])
        self.assertEqual(replay["inspections"], result["inspections"])

    def test_playable_example(self):
        destination = self.root / "example"
        report = player.build(player.BootHush(os.environ["BOOTHUSH_EXE"]), destination)
        self.assertEqual(report["status"], "guest_time_limit")
        self.assertEqual(report["video"]["published_frames"], 7)
        self.assertEqual(report["input_accounting"]["controls_reads"], 14)
        self.assertEqual(report["inspections"][0]["bytes"].lower(), "0b360000")
        # Last two captures have the same position, with and without the tint.
        frames = destination / "run" / "frames"
        samples = report["video"]["samples"]
        self.assertEqual(len(samples), 6)
        px = len(HEADER) + 3 * (64 * 320 + 199)
        for sample, color in zip(samples[-2:], ["48 24 aa", "ff da aa"]):
            payload = (frames / sample["file"]).read_bytes()
            self.assertEqual(payload[px:px + 3], bytes.fromhex(color))

    @unittest.skipUnless(os.environ.get("BOOTHUSH_BOARD_LIBRARY"), "set BOOTHUSH_BOARD_LIBRARY for C ABI parity")
    def test_host_steps_match_cli(self):
        import ctypes as c

        destination = self.root / "host"
        player.build(player.BootHush(os.environ["BOOTHUSH_EXE"]), destination)
        dll = c.CDLL(str(Path(os.environ["BOOTHUSH_BOARD_LIBRARY"]).resolve(strict=True)))
        dll.bh_board_open.argtypes = [c.c_char_p, c.c_char_p, c.POINTER(c.c_void_p), c.c_char_p, c.c_size_t]
        dll.bh_board_set_buttons.argtypes = [c.c_void_p, c.c_uint32]
        dll.bh_board_run_until.argtypes = [c.c_void_p, c.c_uint64, c.c_uint64, c.c_uint32]
        dll.bh_board_read_rgb24.argtypes = [c.c_void_p, c.c_void_p, c.c_size_t, c.POINTER(c.c_size_t)]
        dll.bh_board_close.argtypes = [c.c_void_p]
        dll.bh_board_close.restype = None
        board, error = c.c_void_p(), c.create_string_buffer(512)
        machine = str(destination / "player.bhm").encode("utf-8")
        images = str(destination / "images.json").encode("utf-8")
        self.assertEqual(dll.bh_board_open(machine, images, c.byref(board), error, len(error)), 0, error.value)
        try:
            for buttons, deadline in [(8, 250000), (513, 500000), (0, 650000)]:
                self.assertEqual(dll.bh_board_set_buttons(board, buttons), 0)
                self.assertEqual(dll.bh_board_run_until(board, deadline, 1000000, 5000), 0)
            size = c.c_size_t()
            rgb = c.create_string_buffer(320 * 240 * 3)
            self.assertEqual(dll.bh_board_read_rgb24(board, rgb, len(rgb), c.byref(size)), 0)
            self.assertEqual(size.value, len(rgb))
            self.assertEqual(HEADER + rgb.raw, (destination / "run" / "frame.ppm").read_bytes())
        finally:
            dll.bh_board_close(board)

    def test_invalid_access_and_button_mask(self):
        self.assertEqual(self.execute(buttons=1024, expected=2)["error_code"], "input_load_error")
        for code in ("ad 02 60", "8d 00 60", "8d 03 60"):
            with self.subTest(code=code):
                result = self.execute(code=bytes.fromhex(code), expected=1)
                self.assertEqual(result["fault"]["code"], "invalid_register_access")
                self.assertEqual(result["video"]["published_frames"], 0)

    def test_hand_authored_locks(self):
        for change in ("offset", "mapping", "port", "cpu", "memory", "missing"):
            with self.subTest(change=change):
                doc = json.loads(self.lock.read_text(encoding="utf-8"))
                del doc["lock_sha256"]
                player = doc["guest_abi"]["player_io"]
                if change == "mapping":
                    next(w for w in doc["address_maps"] if w["target_id"] == PORT)["allowed_widths"] = [2]
                elif change == "missing":
                    del doc["guest_abi"]["player_io"]
                else:
                    player[change] = {"offset": 2**24 - 76799, "port": 0xFFFE, "cpu": RAM, "memory": CPU}[change]
                canonical = json.dumps(doc, ensure_ascii=False, sort_keys=True, separators=(",", ":"))
                doc["lock_sha256"] = sha256(canonical.encode()).hexdigest()
                path = write_json(self.root / "bad.lock.json", doc)
                self.assertEqual(self.invoke(2, "--board-validate", path)["error_code"], "invalid_player_io")


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        os.environ["BOOTHUSH_EXE"] = sys.argv.pop(1)
    unittest.main()
