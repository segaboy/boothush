"""Audio diagnostics driven entirely by guest instructions on BootHush's locked v5 board."""
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest
import wave

from test_idea0002_board import ROOT, run_bh


def store8(addr, value):
    return bytes((0xA9, value, 0x8D, addr & 0xFF, addr >> 8))  # 6502 LDA #imm / STA abs


def spu_guest(mask, word=False, release=False):
    # R3000A: base in t0, volume and KON/KOFF masks in t1.
    ops = [0x3C081F80, 0x35081C00, 0x34094800, 0xA5090170,  # left volume of voice 23
           (0x3C090000 if word else 0x34090000) | mask,
           0xAD090188 if word else 0xA509018A,
           (0xAD09018C if word else 0xA509018E) if release else 0,
           0x42000020, 0x08000007, 0]  # WAIT / J / NOP delay slot
    return struct.pack("<10I", *ops)


def nes_cart_guest():
    # Delay start using mailbox reads with wait cycles, then play saws at
    # timer zero and 65535 Hz, both faster than the output sample rate.
    code = b"\xad\x00\x50" * 256
    for reg, value in [(8, 63), (9, 0), (10, 0x80),
                       (0x40, 255), (0x41, 255), (0x42, 255), (0x43, 0x81)]:
        code += store8(0x6000 + reg, value)
    code += struct.pack("<BH", 0x4C, 0x8000 + len(code))
    rom = bytearray(32768)
    rom[:len(code)] = code
    struct.pack_into("<H", rom, 0x7FFC, 0x8000)
    return rom


def edges(pcm):
    return sum((a > 0) != (b > 0) for a, b in zip(pcm, pcm[1:]))


class BoardAudioTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.lock = ROOT / "boards" / "idea0002-full-v5.lock.json"
        self.digest = json.loads(self.lock.read_text(encoding="utf-8"))["lock_sha256"]
        self.run_number = 0

    def guest(self, code, target, *, ticks=30000, mute=None, expected=0, **image):
        self.run_number += 1
        self.out = self.root / str(self.run_number)
        (self.root / "guest.bin").write_bytes(code)
        image.update(path="guest.bin", target_id=target)
        manifest = self.root / "images.json"
        manifest.write_text(json.dumps({"schema_version": "boothush.guest_images.v1",
                                        "board_lock_sha256": self.digest, "images": [image]}), encoding="utf-8")
        args = ["--mute-audio", mute] if mute else []
        rc, out, err = run_bh("--machine", "custom", "--board", self.lock, "--images", manifest,
                              "--ticks", ticks, "--timeout-ms", 5000, "--evidence", self.out, *args)
        self.assertEqual(rc, expected, (out + err)[:1200])
        return json.loads(out)

    def samples(self, stem):
        name = "stem_" + stem.replace(".", "_") if stem else "mix"
        with wave.open(str(self.out / (name + ".wav")), "rb") as wav:
            self.assertEqual((wav.getsampwidth(), wav.getnchannels(), wav.getframerate()), (2, 1, 44100))
            n = wav.getnframes()
            return struct.unpack(f"<{n}h", wav.readframes(n))

    def test_pokey_dividers_volume_only_and_waits(self):
        for ctl, div in [(0, 64 * 28), (1, 64 * 114), (0x40, 63 + 4),
                         (0x50, 0x13F + 7), (0x10, (0x13F + 1) * 28), (0, None)]:
            with self.subTest(audctl=ctl, divider=div):
                # Pair channels 1 + 2 when AUDCTL bit 4 is set. Reset with STIMER.
                code = store8(0xE800, 63) + store8(0xE802, 1) + store8(0xE808, ctl)
                code += store8(0xE803 if ctl & 16 else 0xE801, 0xAF if div else 0x1F)
                code += store8(0xE809, 0)
                code += b"\xad\x00\xe9" + struct.pack("<BH", 0x4C, 0x200 + len(code))
                cpu, chip = "atari5200.cpu_6502c", "atari5200.pokey"
                result = self.guest(code, "atari5200.ram_16k", offset=0x200, entry_pc=0x200,
                                    cpu_id=cpu, paired_audio_id=chip)
                pcm = self.samples(chip)
                cycles = result["masters"][cpu]["cycles"]
                self.assertGreater(cycles, 30000 * 3.5)  # mailbox bus waits count too
                self.assertEqual(len(pcm), cycles * 44100 // 1789773)
                if div:
                    self.assertAlmostEqual(edges(pcm), cycles / div, delta=2)
                else:
                    self.assertEqual(set(pcm), {2100})
                self.assertEqual(self.samples(None), pcm)
                self.assertFalse(result["audio"]["truncated"])
                self.assertEqual(result["audio"]["mix"]["peak_before_clamp"], 2100)
                self.assertEqual(result["audio"]["mix"]["overrange_samples"], 0)

    def test_psg_independent_clock(self):
        # TLCS-900H: LD A,#imm / LD (7f11h),A. Tone 0 divisor 64, maximum volume.
        code = b"".join(bytes((0x20, v, 0xF1, 0x11, 0x7F)) for v in (0x80, 4, 0x90))
        code += b"\x68\xfe"  # JR -2
        chip = "ngpc.t6w28_psg"
        self.guest(code, "ngpc.ram_12k", cpu_id="ngpc.cpu_tlcs900h", paired_audio_id=chip)
        pcm = self.samples(chip)
        self.assertAlmostEqual(edges(pcm), len(pcm) * 3072000 / (44100 * 16 * 64), delta=2)

    def test_cart_silence_before_first_write_wrap_and_mute(self):
        rom = nes_cart_guest()
        target = "nes.boot_rom_32k"
        a, b = "nes.addon_vrc6", "nes.addon_mmc5"
        result = self.guest(rom, target)
        vrc, mmc = self.samples(a), self.samples(b)
        n = result["masters"]["nes.cpu_2a03"]["cycles"] * 44100 // 1789773
        for id_, pcm, limit in [(a, vrc, 2016), (b, mmc, 1658)]:
            first = next(i for i, val in enumerate(pcm) if val)
            self.assertIn(first, range(31, 34))
            self.assertGreater(max(map(abs, pcm)), 1000)
            self.assertLessEqual(max(map(abs, pcm)), limit)
            stats = result["audio"]["stems"][id_]
            self.assertEqual((stats["source_samples"], stats["expected_samples"]), (n, n))
            self.assertEqual((stats["padded_samples"], stats["dropped_samples"]), (0, 0))
        self.assertEqual(self.guest(rom, target)["audio"], result["audio"])
        self.guest(rom, target, mute=a)
        self.assertEqual(set(self.samples(a)), {0})
        self.assertEqual(self.samples(b), mmc)

    def test_spu_voice_23_halfword_word_and_keyoff(self):
        def play(mask=0x80, **options):
            result = self.guest(spu_guest(mask, **options), "ps1.main_ram_2m", cpu_id="ps1.cpu_r3000a",
                                paired_audio_id="ps1.spu", ticks=43000)
            self.assertEqual(result["devices"]["ps1.spu"]["kon_events"], int(mask == 0x80))
            return self.samples("ps1.spu")

        held = play()
        self.assertGreater(max(map(abs, held)), 1000)
        self.assertEqual(play(word=True), held)
        released = play(release=True)
        self.assertEqual(play(word=True, release=True), released)
        self.assertLess(max(map(abs, released[-200:])), max(map(abs, held[-200:])) // 8)
        self.assertEqual(set(play(0x100)), {0})  # high mask bits outside the 24 voices

    def test_invalid_audio_clock_bindings(self):
        for fields, message in [
            ({"extra_audio_ids": ["atari5200.pokey"]}, "duplicate audio clock"),
            ({"extra_audio_ids": ["ps1.spu"]}, "no writable audio route"),
            ({"extra_audio_ids": "xyz"}, "must be an array"),
            ({"extra_audio_ids": ["atari5200.ram_16k"]}, "not a supported paired audio"),
        ]:
            with self.subTest(fields=fields):
                result = self.guest(b"\x4c\x00\x00", "atari5200.ram_16k", cpu_id="atari5200.cpu_6502c",
                                    paired_audio_id="atari5200.pokey", expected=2, **fields)
                self.assertEqual(result["error_code"], "image_load_error")
                self.assertIn(message, result["error"])
