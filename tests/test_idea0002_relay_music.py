"""Validate written score data only. The campaign exercises playback in BootHush."""
import json
import unittest

from test_idea0002_st018 import ROOT  # Adds the guest builders to sys.path.
from mountain_king import arrange as mountain_king
from relay_music import arrange
from score_instruments import DEVICE_IDS
from undertow import score_ports


class RelayMusicTests(unittest.TestCase):
    def test_score_and_melody(self):
        score = arrange()
        self.assertEqual(score, arrange())
        self.assertEqual((score["title"], score["composer"]), ("Ode to Joy", "Ludwig van Beethoven"))
        self.assertEqual((score["pulses"], score["gate_entry_pulse"], score["bpm"],
                          score["duration_us"]), (512, 256, 128, 15_000_000))
        notes = score["notes"]
        self.assertEqual(notes, sorted(notes))
        self.assertEqual({part for _, part, *_ in notes}, set(DEVICE_IDS))
        self.assertEqual({part for start, part, *_ in notes if start >= 256}, set(DEVICE_IDS))

        # Both phrases sound the same twelve opening notes. The short
        # pickup on the fourth bar lands on E first, D on the repeat.
        lead = [(start, key) for start, part, key, _, _ in notes if part == "snes.dsp_sdsp"]
        opening = (66, 66, 67, 69, 69, 67, 66, 64, 62, 62, 64, 66)
        times = [*range(0, 192, 16), 192, 216, 224]
        self.assertEqual(lead[:15], list(zip(times, opening + (66, 64, 64))))
        self.assertEqual(lead[15:], [(t + 256, k + 12)
                                     for t, k in zip(times, opening + (64, 62, 62))])

    def test_shared_pitch_table(self):
        board = json.loads((ROOT / "boards/idea0002-full-v10.generated.json").read_bytes())
        ports = score_ports(board["guest_abi"])
        levels = {}
        for score in (mountain_king(), arrange()):
            ends = {}
            for start, part, key, length, level in score["notes"]:
                self.assertTrue(0 <= start < start + length <= score["pulses"])
                self.assertFalse(start < score["gate_entry_pulse"] < start + length)
                self.assertTrue(1 <= level <= 15 and 1 <= key <= 127)
                self.assertGreaterEqual(start, ends.get(part, 0))
                ends[part] = start + length
                if part in ports:
                    # These command detectors must see a distinct release.
                    ends[part] += 1
                    if part == "snes.dsp_sdsp":
                        self.assertIn(level, (9, 11))
                    else:
                        self.assertGreater(key, 2)
                        self.assertEqual(levels.setdefault((part, key), level), level)
