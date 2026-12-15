"""V6 combined guest checks for RAM isolation, cartridge transfers and audio."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

sys.path.insert(0, str(ROOT / "ports" / "quake-idea0002"))
from build_v6_diagnostics import LOCK, build_v6_diagnostics, diagnostic_args


AUDIO = {
    "atari7800.tia_audio": ("audio_writes", 3, 2040),
    "atari7800.addon_pokey": ("reg_writes", 4, 1400),
    "intellivision.psg_8914": ("reg_writes", 4, 1320),
    "intellivision.addon_ecs_psg": ("reg_writes", 4, 990),
}


class V6Diagnostics(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.manifest = build_v6_diagnostics(self.root / "guest")
        self.lock = json.loads(LOCK.read_text(encoding="utf-8"))
        # Check the selection independently of the builder's lock-derived list.
        selection = ROOT / "boards" / "idea0002-full-v6.selection.json"
        maps = json.loads(selection.read_text(encoding="utf-8"))["address_maps"]
        self.ram = sorted((w for w in maps if w["master_id"] == "genesis.cpu_m68000"
                           and 0x500000 <= w["base"] < 0xC00000), key=lambda w: w["base"])
        self.assertEqual(len(self.ram), 13)

    def run_board(self, name, **options):
        evidence = self.root / name
        rc, out, err = run_bh(*diagnostic_args(self.manifest, evidence, **options))
        self.assertEqual(rc, 0, (out + err)[:1500])
        result = json.loads(out)
        self.assertEqual(result["status"], "tick_limit")
        self.assertEqual(result["lock_sha256"], self.lock["lock_sha256"])
        self.assertEqual(result["trace"]["dropped"], 0)
        self.assertEqual(result["artifacts"]["trace_sha256"],
                         hashlib.sha256((evidence / "trace.jsonl").read_bytes()).hexdigest())
        self.assertEqual(set(result["masters"]), {"genesis.cpu_m68000", "atari7800.cpu_6502c",
                                                  "intellivision.cpu_cp1610"})
        self.assertGreater(min(m["instructions"] for m in result["masters"].values()), 100)
        self.assertFalse(result["audio"]["truncated"])
        self.assertEqual(result["audio"]["mix"]["overrange_samples"], 0)
        self.assertEqual(result["audio"]["mix"]["clipped"], 0)
        self.assertEqual(result["audio"]["mix"]["wav_sha256"],
                         hashlib.sha256((evidence / "mix.wav").read_bytes()).hexdigest())
        return result

    def check_memory(self, result, changed=None):
        observed = result["inspections"]
        self.assertEqual(len(observed), 4 + 2 * len(self.ram))
        expected = bytearray()
        for i, w in enumerate(self.ram):
            bank = w["target_id"]
            first = (255 - i * 7) & 255
            if changed == bank:
                first ^= 64
            last = (first + 1) & 255
            expected.append(last)
            start, end = observed[4 + i * 2:6 + i * 2]
            self.assertEqual((start["bank_id"], start["offset"], start["bytes"]), (bank, 0, f"{first:02x}"))
            self.assertEqual((end["bank_id"], end["offset"], end["bytes"]), (bank, w["size"] - 1, f"{last:02x}"))
            stats = result["memory_banks"][bank]
            self.assertEqual((stats["reads"], stats["writes"], stats["high_water_written_offset"]),
                             (2, 1, w["size"]), bank)
        for i, bank, offset in ((1, "genesis.work_ram_64k", 256), (3, "nes.mmc3_prg_ram_8k", 0)):
            self.assertEqual((observed[i]["bank_id"], observed[i]["offset"], observed[i]["bytes"]),
                             (bank, offset, expected.hex()))

    def test_direct_ram_interventions_one_bank_at_a_time(self):
        baseline = self.run_board("reference")
        self.check_memory(baseline)
        for index, window in enumerate(self.ram):
            bank = window["target_id"]
            with self.subTest(bank=bank):
                other = self.run_board(f"change-{index}", change_bank=bank)
                self.check_memory(other, changed=bank)
                self.assertEqual(other["inspections"][0], baseline["inspections"][0])
                self.assertEqual(other["audio"], baseline["audio"])
                self.assertNotEqual(other["artifacts"]["trace_sha256"], baseline["artifacts"]["trace_sha256"])

    def test_cart_chain_audio_and_replay(self):
        baseline = self.run_board("first")
        self.assertEqual(baseline, self.run_board("repeat"))
        alternate = self.run_board("tilt", alternate_tilt=True)
        self.check_memory(alternate)
        self.assertEqual(baseline["audio"], alternate["audio"])
        self.assertNotEqual(baseline["artifacts"]["trace_sha256"], alternate["artifacts"]["trace_sha256"])
        for result, sample, page in ((baseline, 0xE2, 2), (alternate, 0xE5, 5)):
            # MBC7 -> MMC3 tag -> OBC1 alias -> DSP-2 reversal -> clock seconds.
            # The last digit is Monday, 1 January 2001 (Sunday = 0).
            obs = result["inspections"]
            self.assertEqual(bytes.fromhex(obs[0]["bytes"]),
                             bytes([sample, page * 16, page * 16, page, 15, page,
                                    0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 10, 1]) + b"V6OK")
            self.assertEqual((obs[2]["bank_id"], obs[2]["offset"], obs[2]["bytes"]),
                             ("snes.obc1_ram_8k", 0x181C, f"{page}0"))
            devices = result["devices"]
            self.assertEqual(devices["gameboy.addon_mbc7"]["latches"], 1)
            self.assertEqual(devices["nes.addon_mmc3"]["bank_writes"], 1)
            self.assertEqual(devices["snes.addon_obc1"]["indexed_writes"], 1)
            self.assertEqual(devices["snes.addon_dsp2"]["commands"], 2)
            self.assertEqual(devices["snes.addon_dsp2"]["rejected"], 0)
            self.assertEqual(devices["snes.addon_srtc"]["commits"], 1)
            self.assertEqual(devices["snes.addon_srtc"]["invalid_writes"], 0)
        stems = baseline["audio"]["stems"]
        self.assertEqual({k for k, v in stems.items() if v["peak"]}, set(AUDIO))
        for chip, (counter, count, peak) in AUDIO.items():
            self.assertEqual(baseline["devices"][chip][counter], count, chip)
            self.assertEqual(stems[chip]["peak"], peak, chip)
            self.assertEqual(stems[chip]["clipped"], 0, chip)
            self.assertEqual(stems[chip]["dropped_samples"], 0, chip)
            self.assertEqual(stems[chip]["source_samples"], stems[chip]["expected_samples"], chip)
            self.assertGreater(stems[chip]["nonzero_samples"], 100, chip)
        for chip in ("atari7800.addon_pokey", "intellivision.addon_ecs_psg"):
            with self.subTest(mute=chip):
                muted = self.run_board(f"mute-{chip}", mute=chip)
                self.assertEqual(muted["inspections"], baseline["inspections"])
                self.assertEqual(muted["artifacts"]["trace_sha256"], baseline["artifacts"]["trace_sha256"])
                self.assertEqual(muted["audio"]["stems"][chip]["peak"], 0)
                self.assertNotEqual(muted["audio"]["mix"]["wav_sha256"], baseline["audio"]["mix"]["wav_sha256"])
                for other in set(AUDIO) - {chip}:
                    self.assertEqual(muted["audio"]["stems"][other], stems[other])


if __name__ == "__main__":
    unittest.main()
