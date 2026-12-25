"""Exercise the desktop board loop without opening Tk, audio or input devices."""
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BootHush
from desktop import player
from examples import machine_guests


class DesktopPlayerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        work = tempfile.TemporaryDirectory(prefix="player test ", dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        cls.addClassCleanup(work.cleanup)
        cls.root = Path(work.name)
        cls.bh = BootHush(os.environ["BOOTHUSH_EXE"])
        result = json.loads(subprocess.check_output(
            [sys.executable, "-B", "-E", ROOT / "examples/starboard.py",
             cls.bh.executable, cls.root / "Starboard"], cwd=cls.root, timeout=45))
        cls.ship = Path(result["cartridge"])
        cls.frame = Path(result["frame"])
        tones = machine_guests.generate(cls.bh, "nes-genesis", cls.root / "tones")
        cls.audio = cls.root / "tones.bhc"
        cls.bh.pack_cartridge(cls.audio, tones["board"], tones["manifest"],
                              title="Tones", game_id="example.tones", version="0.1.0", build=1)

    def setUp(self):
        # Any attempt to initialize a window or open a speaker fails this test.
        block = patch.dict(sys.modules, {"tkinter": None, "desktop.sound": None, "sound": None})
        block.start()
        self.addCleanup(block.stop)

    def test_digital_input_and_pixels_match_packaged_cli_replay(self):
        neutral = player.smoke(self.bh, self.ship)
        right = player.smoke(self.bh, self.ship, buttons=8)
        self.assertEqual(right["until_us"], 650_000)
        self.assertEqual(right["controls_reads"], 14)
        self.assertEqual(right["published_frames"], 7)
        self.assertEqual((right["width"], right["height"]), (320, 240))
        self.assertEqual(right["audio_samples"], 0)
        self.assertIsNone(right["pcm_sha256"])
        header = b"P6\n320 240\n255\n"
        pixels = self.frame.read_bytes()
        self.assertTrue(pixels.startswith(header))
        self.assertEqual(right["rgb_sha256"], sha256(pixels[len(header):]).hexdigest())
        self.assertNotEqual(neutral["rgb_sha256"], right["rgb_sha256"])

    def test_pcm_is_drained_beyond_one_second_of_backpressure(self):
        result = player.smoke(self.bh, self.audio, until_us=1_100_000)
        self.assertGreater(result["audio_samples"], 44_100)
        self.assertNotEqual(result["pcm_sha256"], sha256(bytes(2 * result["audio_samples"])).hexdigest())
        self.assertEqual(result["published_frames"], 0)
        self.assertIsNone(result["rgb_sha256"])
        with self.assertRaisesRegex(ValueError, "no active player display"):
            player.play(self.bh, self.audio)

    def test_bounds_and_unsupported_input(self):
        for invalid in (0, -1, False, 10_000_001):
            with self.subTest(invalid=invalid), self.assertRaises(ValueError):
                player.smoke(self.bh, self.ship, until_us=invalid)
        with self.assertRaisesRegex(ValueError, "buttons"):
            player.smoke(self.bh, self.ship, buttons=1024)
        with self.assertRaisesRegex(ValueError, "buttons"):
            player.smoke(self.bh, self.audio, buttons=1)

    def test_keyboard_translation_honors_mask_and_aliases(self):
        self.assertEqual(player._buttons({"space"}, 511), 64)
        self.assertEqual(player._buttons({"space", "d"}, 1023), 512 + 8)
        self.assertEqual(player._buttons({"w", "up", "left", "f"}, 1023), 1 + 16 + 128)
        self.assertEqual(player._buttons({"r", "control_l", "other"}, 128), 128)
        self.assertEqual(player._buttons(set(), 1023), 0)
        more = {"shift_l", "b", "c", "q"}  # Buttons of board v22.
        self.assertEqual(player._buttons(more, 1023), 0)
        self.assertEqual(player._buttons(more, 16383), 1024 + 2048 + 4096 + 8192)

    def test_simulated_window_loop_pauses_releases_and_closes(self):
        # Mock toolkit callbacks, with no Tk instance or host-device input.
        tk, root, board, sink = Mock(), Mock(), Mock(), Mock(error=None)
        root.winfo_screenwidth.return_value = 1280
        root.winfo_screenheight.return_value = 720
        board.state = SimpleNamespace(width=320, height=240, button_mask=1023,
                                      deadline_us=0, publications=1)
        frame = bytes(320 * 240 * 3)
        board.step.return_value = frame, b"\x01\x00"
        events = {}
        root.bind.side_effect = events.__setitem__

        def callbacks():
            tick = root.after.call_args.args[1]
            events["<KeyPress>"](SimpleNamespace(keysym="D"))
            tick()
            board.set_buttons.assert_called_with(8)
            sink.write.assert_called_once_with(b"\x01\x00")
            self.assertEqual(tk.PhotoImage.call_args.kwargs["data"], b"P6\n320 240\n255\n" + frame)
            tk.PhotoImage.return_value.zoom.assert_called_once_with(2, 2)
            events["<FocusOut>"]()
            board.set_buttons.assert_called_with(0)
            events["<KeyPress>"](SimpleNamespace(keysym="p"))
            sink.error = "Muted - no device"
            tick()
            self.assertIn(sink.error, tk.Label.return_value.configure.call_args.kwargs["text"])
            self.assertEqual(board.step.call_count, 1)
            events["<KeyRelease>"](SimpleNamespace(keysym="p"))
            events["<KeyPress>"](SimpleNamespace(keysym="p"))
            tick()
            self.assertEqual(board.step.call_count, 2)
            self.assertEqual(sink.write.call_count, 1)
            events["<KeyPress>"](SimpleNamespace(keysym="Escape"))
            root.quit.assert_called_once()

        root.mainloop.side_effect = callbacks
        player._window(tk, root, board, {"title": "Test game"}, sink)


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        os.environ["BOOTHUSH_EXE"] = sys.argv.pop(1)
    unittest.main()
