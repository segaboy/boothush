"""Hand-calculated PCM fixtures for the independent mixer, without guest execution."""
import hashlib
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
from check_idea0002_mix import check_mix, render


def digest(data):
    return hashlib.sha256(data).hexdigest()


def wav_bytes(*sides):
    """Four samples (a, -a, b, -b) for one pair of values, or for each side."""
    if not isinstance(sides[0], tuple):
        sides = (sides,)
    stream = io.BytesIO()
    with wave.open(stream, "wb") as out:
        out.setparams((len(sides), 2, 44100, 0, "NONE", ""))
        for part in zip(*((a, -a, b, -b) for a, b in sides)):
            out.writeframes(struct.pack(f"<{len(sides)}h", *part))
    return stream.getvalue()


def save(path, data):
    path.write_text(json.dumps(data), encoding="utf-8")
    return digest(path.read_bytes())


class MixerReconstructionTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.images = self.root / "images.json"
        self.manifest = self.root / "run_manifest.json"
        self.summary = self.root / "summary.json"
        gains = {"master": 384, "snes.dsp_sdsp": 128, "ps1.spu": 512}
        spec = {"target_id": "genesis.boot_rom_128k", "sha256": "a" * 64}
        self.image = {"board_lock_sha256": "b" * 64, "mix_q8": gains, "images": [spec]}
        stems, mutes = {}, {}
        ports = json.loads((ROOT / "boards/idea0002-full-v7.lock.json").read_text(encoding="utf-8"))
        for name in ports["guest_abi"]["m68k_sound_ports"]:
            # Four main sources contribute (3,5), one half-gain (1,2).
            # Thirty additional sources contribute (1,2), one double-gain (3,5).
            base = name in {"snes.dsp_sdsp", "genesis.fm_ym2612", "genesis.psg_sn76489",
                            "nes.apu_2a03", "atari2600.tia_audio"}
            raw = wav_bytes(3, 5) if base else wav_bytes(5, 8)
            (self.root / ("stem_" + name.replace(".", "_") + ".wav")).write_bytes(raw)
            stems[name] = dict(samples=4, wav_sha256=digest(raw), gain_q8=gains.get(name, 256),
                               source_samples=4, expected_samples=4, clock_cycles=4, clock_hz=44100,
                               truncated=False, dropped_samples=0, padded_samples=0)
            removes_three = (base and name != "snes.dsp_sdsp") or name == "ps1.spu"
            muted = wav_bytes(32, 61) if removes_three else wav_bytes(33, 63)
            mutes[name] = dict(mix_sha256=digest(muted), silent_stem_sha256=digest(wav_bytes(0, 0)),
                               mix_overrange_samples=0, unchanged_other_stems=35)

        # Sum (46,87) times 3/4 gives (34,65), mirrored across zero.
        raw = wav_bytes(34, 65)
        (self.root / "mix.wav").write_bytes(raw)
        mix = dict(samples=4, wav_sha256=digest(raw), master_gain_q8=384, master_divisor=2,
                   extra_stem_divisor=3, peak_before_clamp=65, overrange_samples=0)
        self.run_doc = dict(exit_code=0, lock_sha256=self.image["board_lock_sha256"],
                            guest_image_segments=[dict(spec, offset=0)],
                            audio=dict(sample_rate_hz=44100, truncated=False, stems=stems, mix=mix))
        self.report = dict(schema_version="boothush.score_verification.v1", status="pass", all_devices_checked=True,
                           identity=dict(images_sha256=save(self.images, self.image)),
                           baseline=dict(run_manifest_sha256=save(self.manifest, self.run_doc), mix=mix, stems=stems),
                           mutes=mutes)
        save(self.summary, self.report)

    def test_signed_rounding_and_subtraction(self):
        baseline = check_mix(self.images, self.root)
        self.assertEqual(baseline["verified_mutes"], 0)
        self.assertEqual(baseline["pcm_sha256"], digest(struct.pack("<4h", 34, -34, 65, -65)))
        self.assertEqual(check_mix(self.images, self.root, self.summary)["verified_mutes"], 36)
        pcm_hash, _, peak, overs = render([40000, -40000], 512)
        self.assertEqual(pcm_hash, digest(struct.pack("<hh", 32767, -32768)))
        self.assertEqual((peak, overs), (40000, 2))

    def test_stereo_source(self):
        # The left side keeps the mono result. The right one misses (1,2) of
        # the sum, so three quarters of (45,85) give (33,63).
        audio, chip = self.run_doc["audio"], "dreamcast.aica_dsp"
        for path, stats, raw in (("stem_dreamcast_aica_dsp.wav", audio["stems"][chip], wav_bytes((5, 8), (0, 0))),
                                 ("mix.wav", audio["mix"], wav_bytes((34, 65), (33, 63)))):
            (self.root / path).write_bytes(raw)
            stats["wav_sha256"] = digest(raw)
        audio["channels"] = audio["stems"][chip]["channels"] = 2
        save(self.manifest, self.run_doc)
        self.assertEqual(check_mix(self.images, self.root)["pcm_sha256"],
                         digest(struct.pack("<8h", 34, 33, -34, -33, 65, 63, -65, -63)))
        del audio["channels"]
        save(self.manifest, self.run_doc)
        with self.assertRaisesRegex(ValueError, "unexpected channels"):
            check_mix(self.images, self.root)

    def test_extended_stem_limit(self):
        audio = self.run_doc["audio"]
        audio["stem_limit_samples"] = 44100 * 30
        save(self.manifest, self.run_doc)
        check_mix(self.images, self.root)
        audio["mix"]["samples"] = 44100 * 30 + 1
        save(self.manifest, self.run_doc)
        with self.assertRaisesRegex(ValueError, "invalid or truncated"):
            check_mix(self.images, self.root)
        audio["stem_limit_samples"] += 1
        save(self.manifest, self.run_doc)
        with self.assertRaisesRegex(ValueError, "invalid stem limit"):
            check_mix(self.images, self.root)

    def test_rehashed_mix_cannot_hide_wrong_samples(self):
        wrong = wav_bytes(34, 64)
        (self.root / "mix.wav").write_bytes(wrong)
        self.run_doc["audio"]["mix"]["wav_sha256"] = digest(wrong)
        save(self.manifest, self.run_doc)
        with self.assertRaisesRegex(ValueError, "reconstructed mix"):
            check_mix(self.images, self.root)

    def test_muted_hash_and_incomplete_sweep(self):
        self.report["mutes"]["ps1.spu"]["mix_sha256"] = "0" * 64
        save(self.summary, self.report)
        with self.assertRaisesRegex(ValueError, "reconstructed mute"):
            check_mix(self.images, self.root, self.summary)
        del self.report["mutes"]["ps1.spu"]
        save(self.summary, self.report)
        with self.assertRaisesRegex(ValueError, "full mute sweep"):
            check_mix(self.images, self.root, self.summary)

    def test_stem_identity_and_gain_mismatch(self):
        for channel in ("master", "ps1.spu"):
            self.image["mix_q8"][channel] += 1
            save(self.images, self.image)
            with self.assertRaisesRegex(ValueError, "gain"):
                check_mix(self.images, self.root)
            self.image["mix_q8"][channel] -= 1
        save(self.images, self.image)
        (self.root / "stem_ps1_spu.wav").write_bytes(wav_bytes(5, 7))
        with self.assertRaisesRegex(ValueError, "WAV mismatch"):
            check_mix(self.images, self.root)
