"""Original 68000 two-note guest checking every v6 score voice in BootHush."""
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest
import wave

from test_idea0002_board import Asm68k, ROOT, run_bh
from score_instruments import DEVICE_IDS, SPC_ARAM, SPC_ARAM_OFFSET, voice


def two_note_guest(ports):
    asm = Asm68k()
    asm.reset_vectors(0x10FFFC, "start")
    asm.label("start")
    # One silent lead-in and two sustained notes, then a long decay window.
    for i, (note, delay) in enumerate([(None, 5000), (72, 50000), (79, 50000), (None, 60000)]):
        for device in DEVICE_IDS:
            for reg, width, data in voice(device, note):
                write = {1: asm.move_b_imm_abs, 2: asm.move_w_imm_abs}[width]
                write(data, ports[device] + reg)
        asm.move_l_imm_dn(delay, 0)
        asm.label(f"wait{i}")
        asm.dbra(0, f"wait{i}")
    asm.label("idle")
    asm.bcc("bra", "idle")
    return asm.link()


def estimate_hz(pcm, start):
    # 1800 samples within each hold, away from writes and release tails.
    edges = sum((a > 0) != (b > 0) for a, b in zip(pcm[start:start+1800], pcm[start+1:start+1801]))
    return edges * 44100 / 3600


class ScoreInstrumentTests(unittest.TestCase):
    def test_driver_bounds(self):
        for device in DEVICE_IDS:
            allowed = 2 if device in ("ps1.spu", "sega32x.pwm_audio") else 1
            for note in (None, *range(128)):
                for volume in (1, 15):
                    writes = voice(device, note, volume)
                    self.assertTrue(writes, device)
                    for offset, width, value in writes:
                        self.assertEqual(width, allowed, device)
                        self.assertTrue(0 <= offset <= 512 - width and offset % width == 0, device)
                        self.assertTrue(0 <= value < 1 << (8 * width), device)
        for bad in [("unknown", 57), ("ps1.spu", -1), ("ps1.spu", 128), ("snes.dsp_sdsp", 57, 0),
                    ("snes.dsp_sdsp", 57, 16)]:
            with self.assertRaises(ValueError):
                voice(*bad)

    def test_all_score_voices_start_change_and_release(self):
        lock_path = ROOT / "boards" / "idea0002-full-v6.lock.json"
        lock = json.loads(lock_path.read_text(encoding="utf-8"))
        ports = lock["guest_abi"]["m68k_sound_ports"]
        self.assertEqual(len(DEVICE_IDS), 36)
        self.assertEqual(set(ports), set(DEVICE_IDS))
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            (root / "music.bin").write_bytes(two_note_guest(ports))
            (root / "loop.bin").write_bytes(SPC_ARAM)
            images = [
                {"target_id": "genesis.boot_rom_128k", "path": "music.bin", "extra_audio_ids": DEVICE_IDS},
                {"target_id": "snes.aram_64k", "path": "loop.bin", "offset": SPC_ARAM_OFFSET, "data_only": True},
            ]
            manifest = root / "images.json"
            manifest.write_text(json.dumps({"schema_version": "boothush.guest_images.v1",
                                           "board_lock_sha256": lock["lock_sha256"], "images": images}),
                                encoding="utf-8")

            def trial(folder, muted=()):
                flags = [arg for chip in muted for arg in ("--mute-audio", chip)]
                rc, out, err = run_bh("--machine", "custom", "--board", lock_path, "--images", manifest,
                                      "--ticks", 220000, "--timeout-ms", 10000, "--evidence", root / folder, *flags)
                self.assertEqual(rc, 0, (out + err)[:1200])
                return json.loads(out)["audio"]

            audio = trial("first")
            # Partition the chips so each is muted once while its neighbours
            # remain active, with all three runs executing identical writes.
            for parity in (0, 1):
                muted = DEVICE_IDS[parity::2]
                partial = trial(f"mute_{parity}", muted)
                self.assertGreater(partial["mix"]["peak"], 0)
                for chip in DEVICE_IDS:
                    changed = partial["stems"][chip]
                    if chip in muted:
                        self.assertEqual(changed["peak"], 0, chip)
                        self.assertEqual(changed["source_samples"], audio["stems"][chip]["source_samples"], chip)
                    else:
                        self.assertEqual(changed, audio["stems"][chip], chip)
            self.assertEqual(audio, trial("repeat"))
            self.assertEqual(set(audio["stems"]), set(DEVICE_IDS))
            self.assertFalse(audio["truncated"])
            self.assertEqual(audio["mix"]["overrange_samples"], 0)
            for device in DEVICE_IDS:
                with self.subTest(device=device):
                    stem = audio["stems"][device]
                    self.assertEqual(stem["source_samples"], stem["expected_samples"])
                    self.assertEqual(stem["dropped_samples"], 0)
                    self.assertLessEqual(stem["padded_samples"], 1)  # whole NES clock rounding
                    path = root / "first" / ("stem_" + device.replace(".", "_") + ".wav")
                    with wave.open(str(path), "rb") as wav:
                        self.assertEqual((wav.getnchannels(), wav.getsampwidth(), wav.getframerate()), (1, 2, 44100))
                        n = wav.getnframes()
                        pcm = struct.unpack(f"<{n}h", wav.readframes(n))
                    self.assertGreater(n, 11000)
                    self.assertFalse(any(pcm[:200]))
                    self.assertGreater(max(map(abs, pcm[300:2500])), 100)
                    # The 24-bit Odyssey shift register has only coarse pitches.
                    # Other models approximate 523 and 784 Hz for MIDI C5 and G5.
                    expected = (491.5, 655.5) if device == "odyssey2.vdc_sound" else (523.25, 784)
                    for start, hz in zip((500, 3400), expected):
                        self.assertAlmostEqual(estimate_hz(pcm, start), hz, delta=25)
                    self.assertLessEqual(max(map(abs, pcm[-2048:])), 8 if device == "ps1.spu" else 0)
