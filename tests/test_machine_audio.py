"""Small, original 6502 guests drive Genesis and PC Engine sound devices."""
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import tempfile
import unittest
import wave

from test_idea0002_board import ROOT, run_bh


NES = "nes.cpu_2a03"
ATARI = "atari7800.cpu_6502c"
ROM = "nes.boot_rom_32k"
RAM = "dreamcast.main_ram_16m"
PSG = "genesis.psg_sn76489"
FM = "genesis.fm_ym2612"
Z80 = "genesis.cpu_z80a"
ZRAM = "genesis.z80_sram_8k"
PCE = "pce.cpu_huc6280"
WAVE = "pce.psg_huc6280"


def guest(cpu, writes=None):
    # Tone 0, period 128, maximum volume. Enable the YM2612 DAC and hold
    # sample 0x9f. Each pair assembles to LDA #imm / STA abs.
    if writes is None:
        writes = [(0x6000, value) for value in (0x80, 8, 0x90)]
        writes += [(0x6004, 0x2B), (0x6005, 0x80), (0x6004, 0x2A), (0x6005, 0x9F)]
    code = b"".join(struct.pack("<BBBH", 0xA9, value, 0x8D, address) for address, value in writes)
    entry = 0x8000 if cpu == NES else 0x200
    code += struct.pack("<BH", 0x4C, entry + len(code))  # JMP to self
    if cpu == NES:
        image = bytearray(32768)
        image[:len(code)] = code
        struct.pack_into("<H", image, 0x7FFC, entry)
        return image, {"target_id": ROM}
    return code, {"target_id": RAM, "offset": entry, "entry_pc": entry, "cpu_id": cpu}


class MachineAudioTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.seq = 0

    def resolve(self, cpu, *, write=True, width=1, z80=False, wave_writes=None):
        catalog = ROOT / "boards" / "catalog-v17.json"
        donors = [cpu.split(".")[0], "dreamcast", "genesis"]
        available = {i["instance_id"] for d in json.loads(catalog.read_text(encoding="utf-8"))["donors"]
                     if d["donor_id"] in donors for i in d["instances"]}
        keep = {cpu, RAM, PSG, FM, "genesis.vdp_315_5313", "genesis.vram_64k", "genesis.cram_128b"}

        def window(target, base, size, access, master=cpu, waits=0, width=1):
            return {"master_id": master, "target_id": target, "base": base, "size": size,
                    "read": "r" in access, "write": "w" in access, "exec": "x" in access,
                    "allowed_widths": [width], "wait_states": waits}

        maps = [window(RAM, 0, 8192, "rwx"),
                window(PSG, 0x6000, 1, "w" if write else "r", waits=16, width=width),
                window(FM, 0x6004, 4, "w", waits=16)]
        if wave_writes is not None:
            keep.add(WAVE)
            maps.append(window(WAVE, 0xe800, 16, "w"))
        if cpu == NES:
            keep.add(ROM)
            maps.append(window(ROM, 0x8000, 32768, "rx"))
        if z80:
            keep.update((Z80, ZRAM))
            maps.append(window(ZRAM, 0, 8192, "rwx", master=Z80))

        spec = {"schema_version": "boothush.selection.v1", "board_id": "audio-test",
                "boot_cpu": cpu, "catalog_path": str(catalog), "include_donors": donors,
                "exclude_instances": sorted(available - keep), "address_maps": maps}
        self.seq += 1
        path = self.root / f"selection-{self.seq}.json"
        path.write_text(json.dumps(spec), encoding="utf-8")
        self.lock = self.root / f"board-{self.seq}.lock.json"
        rc, out, err = run_bh("--board-resolve", path, "--output", self.lock)
        self.assertEqual(rc, 0, (out + err)[:1200])
        self.digest = json.loads(out)["lock_sha256"]
        locked = json.loads(self.lock.read_text(encoding="utf-8"))
        self.assertEqual({i["instance_id"] for i in locked["instances"]}, keep)
        code, self.boot = guest(cpu, wave_writes)
        (self.root / "guest.bin").write_bytes(code)
        self.boot.update(path="guest.bin", extra_audio_ids=[WAVE] if wave_writes is not None else [PSG, FM])
        self.images = [self.boot]
        if z80:
            (self.root / "hold.bin").write_bytes(b"\x18\xfe")  # JR to self
            self.images.append({"path": "hold.bin", "target_id": ZRAM, "entry_pc": 0})

    def execute(self, *, mute=None, reject=None, check_stream=False):
        self.seq += 1
        self.out = self.root / f"out-{self.seq}"
        manifest = self.root / "images.json"
        manifest.write_text(json.dumps({"schema_version": "boothush.guest_images.v1",
                                        "board_lock_sha256": self.digest, "images": self.images}), encoding="utf-8")
        args = ["--check-stream"] if check_stream else ["--evidence", self.out]
        if mute:
            args += ["--mute-audio", mute]
        rc, out, err = run_bh("--machine", "custom", "--board", self.lock, "--images", manifest,
                              "--ticks", 20000, "--timeout-ms", 5000, *args)
        self.assertEqual(rc, 2 if reject else 0, (out + err)[:1200])
        result = json.loads(out)
        if reject:
            self.assertEqual(result["error_code"], "image_load_error")
            self.assertIn(reject, result["error"])
        return result

    def pcm(self, chip):
        name = "stem_" + chip.replace(".", "_") if chip else "mix"
        with wave.open(str(self.out / (name + ".wav")), "rb") as f:
            self.assertEqual((f.getnchannels(), f.getsampwidth(), f.getframerate()), (1, 2, 44100))
            return struct.unpack(f"<{f.getnframes()}h", f.readframes(f.getnframes()))

    def test_mixed_donors(self):
        for cpu in (NES, ATARI):
            with self.subTest(cpu=cpu):
                self.resolve(cpu)
                result = self.execute()
                self.assertEqual(set(result["masters"]), {cpu})
                cycles = result["masters"][cpu]["cycles"]
                # Seven LDA/STA pairs average three cycles per instruction,
                # plus 16 wait cycles per device write. JMP takes three.
                self.assertEqual(cycles, 20000 * 3 + 7 * 16)
                self.assertEqual(result["devices"][PSG]["writes"], 3)
                self.assertEqual(result["devices"][FM]["reg_writes"], 2)
                audio = result["audio"]
                self.assertEqual(set(audio["stems"]), {PSG, FM})
                self.assertFalse(audio["truncated"])
                for stem in audio["stems"].values():
                    self.assertEqual(stem["clock_master_id"], cpu)
                    self.assertEqual(stem["clock_cycles"], cycles)
                    self.assertEqual(stem["clock_hz"], 1789773)
                    self.assertEqual(stem["source_samples"], cycles * 44100 // 1789773)
                    self.assertEqual(stem["source_samples"], stem["expected_samples"])
                psg, fm = self.pcm(PSG), self.pcm(FM)
                self.assertEqual(set(psg), {0, -2400, 2400})
                edges = sum(a * b < 0 for a, b in zip(psg, psg[1:]))
                self.assertAlmostEqual(edges, cycles * 3579545 / (1789773 * 16 * 128), delta=2)
                self.assertEqual(set(fm), {0, (0x9F - 0x80) * 32})
                mixed = self.pcm(None)
                self.assertEqual(mixed, tuple(a + b for a, b in zip(psg, fm)))
                self.assertEqual(self.execute()["audio"], audio)
                streamed = self.execute(check_stream=True)
                self.assertEqual(streamed["masters"], result["masters"])
                self.assertEqual(streamed["play"]["mixed_samples"], len(mixed))
                pcm = struct.pack(f"<{len(mixed)}h", *mixed)
                self.assertEqual(streamed["play"]["pcm_sha256"], hashlib.sha256(pcm).hexdigest())
                muted = self.execute(mute=PSG)
                self.assertEqual(muted["audio"]["stems"][PSG]["peak"], 0)
                self.assertEqual(self.pcm(None), fm)

    def test_huc6280_wave_ram(self):
        select, lo, hi, control, data = 0xe800, 0xe802, 0xe803, 0xe804, 0xe806
        # Throw away a partial write, reset the index, upload a 16/16
        # square and wrap to rewrite sample zero. High bits are ignored.
        writes = [(select, 2), (lo, 0), (hi, 1), (data, 7),
                  (control, 0x40), (control, 0)]
        writes += [(data, v) for v in [16] + [0xf8]*15 + [8]*16 + [24]]
        # A second channel adds a small constant offset after both start.
        writes += [(select, 3)] + [(data, 18)]*32
        writes += [(select, 2), (control, 0x90), (data, 7), (select, 3), (control, 0x90)]
        self.resolve(PCE, wave_writes=writes)
        report = self.execute()
        self.assertEqual(report["devices"][WAVE]["reg_writes"], len(writes))
        samples = self.pcm(WAVE)
        self.assertGreater(next(sample for sample in samples if sample), 0)
        self.assertEqual(set(samples[-240:]), {52*10, -52*6})
        edges = sum(a*b < 0 for a, b in zip(samples[-240:], samples[-239:]))
        self.assertAlmostEqual(edges, 240 * 2 * 111860 / (256 * 44100), delta=1)
        mixed = self.pcm(None)
        self.assertEqual(mixed, samples)
        pcm = struct.pack(f"<{len(mixed)}h", *mixed)
        self.assertEqual(self.execute(check_stream=True)["play"]["pcm_sha256"],
                         hashlib.sha256(pcm).hexdigest())
        self.execute(mute=WAVE)
        self.assertEqual(set(self.pcm(WAVE)), {0})

    def test_huc6280_legacy_tone(self):
        # Without a waveform upload, the same guest must sound as before.
        self.resolve(PCE, wave_writes=[(0xe800, 3), (0xe802, 0), (0xe803, 1), (0xe804, 0x90)])
        self.execute()
        samples = self.pcm(WAVE)
        start = next(i for i, value in enumerate(samples) if value)
        for i, actual in enumerate(samples[start:start+120], 1):
            phase = 2 * math.pi * 111860 * i / (256 * 44100)
            expected = 52 * 16 * (math.sin(phase) + 0.30 * math.sin(phase * 3))
            self.assertAlmostEqual(actual, expected, delta=1)

    def test_missing_or_incompatible_route(self):
        for options in ({"write": False}, {"width": 2}):
            self.resolve(NES, **options)
            self.execute(reject="no writable audio route")

    def test_malformed_or_ambiguous_owner(self):
        self.resolve(NES)
        self.boot["extra_audio_ids"] = PSG
        self.execute(reject="extra_audio_ids array")
        self.boot["extra_audio_ids"] = [PSG, PSG]
        self.execute(reject="duplicate NES audio binding")
        self.boot.update(extra_audio_ids=[PSG], cpu_id=NES)
        self.execute(reject="without cpu_id")
        self.resolve(ATARI)
        self.boot["paired_audio_id"] = FM
        self.execute(reject="duplicate audio clock binding")

    def test_native_z80_clock_conflict_in_either_image_order(self):
        self.resolve(NES, z80=True)
        self.execute(reject="duplicate audio clock binding")
        self.images.reverse()
        self.execute(reject="duplicate audio clock binding")


if __name__ == "__main__":
    unittest.main()
