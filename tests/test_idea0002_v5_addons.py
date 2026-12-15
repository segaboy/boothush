"""IDEA-0002 v5 FULL BOARD + 24 CARTRIDGE ADD-ON CHIPS (33 CPUs / 34 Sound Chips / 5 Hardware Coprocessors)."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ports" / "quake-idea0002"))

from build_sluice_v5_addons import build_all_v5

NEW_AUDIO_ADDONS = [
    "nes.addon_vrc6",
    "nes.addon_vrc7",
    "nes.addon_sunsoft5b",
    "nes.addon_n163",
    "nes.addon_mmc5",
    "atari2600.addon_dpc",
    "sms.addon_ym2413",
]


def run_bh(*args):
    exe = os.environ["BOOTHUSH_EXE"]
    p = subprocess.run([exe, *[str(a) for a in args]], capture_output=True, text=True, check=False)
    return p.returncode, p.stdout, p.stderr


class TestIdea0002V5Addons(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v1_lock = ROOT / "boards" / "idea0002-full-v1.lock.json"
        cls.v2_lock = ROOT / "boards" / "idea0002-full-v2.lock.json"
        cls.v3_lock = ROOT / "boards" / "idea0002-full-v3.lock.json"
        cls.v4_lock = ROOT / "boards" / "idea0002-full-v4.lock.json"
        cls.v5_lock = ROOT / "boards" / "idea0002-full-v5.lock.json"
        cls.v5_sel = ROOT / "boards" / "idea0002-full-v5.selection.json"

    def test_v5_lock_canonical_and_predecessors_intact(self):
        expected = {
            self.v1_lock: "20dbc5d44fc59fcf8d2c3e05024cebdb939fa7b1f751b1b3b51e0c708ce24a2c",
            self.v2_lock: "6f4553321750bad3241bb144528e5e348fd3e9aee85c19c2b5462994d5470185",
            self.v3_lock: "a6d58c583a54a55a0f4b775a93d131d92064a53251a39b13e388b2695525f611",
            self.v4_lock: "f4b09caf31ef6c9056437ea6089cd8adb34f380d25055b42739dfd0221914f5e",
            self.v5_lock: "1d2d2aa58494b81e594bbf06f561f23703b209284036e05b47ab483b5940f9b6",
        }
        for path, sha in expected.items():
            self.assertEqual(json.loads(path.read_text(encoding="utf-8"))["lock_sha256"], sha, msg=str(path))

        with tempfile.TemporaryDirectory() as td:
            out_lock = Path(td) / "v5.lock.json"
            rc, stdout, stderr = run_bh("--board-resolve", self.v5_sel, "--output", out_lock)
            self.assertEqual(rc, 0, msg=stdout + stderr)
            res = json.loads(stdout)
            self.assertEqual(res["summary"]["counts"]["total_instances"], 221)
            self.assertEqual(res["summary"]["counts"]["implemented_instances"], 188)
            self.assertEqual(res["summary"]["counts"]["implemented_audio_blocks"], 35)
            self.assertEqual(res["summary"]["counts"]["implemented_memory_devices"], 72)
            self.assertEqual(out_lock.read_bytes(), self.v5_lock.read_bytes())

    def test_all_24_cartridge_addons_live_and_causal(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            guest_dir = root / "guest"
            man_path = build_all_v5(guest_dir)
            inp_b = guest_dir / "input_area_b.json"

            common_args = [
                "--machine", "custom",
                "--board", self.v5_lock,
                "--images", man_path,
                "--input", inp_b,
                "--ticks", "26000000",
                "--timeout-ms", "45000",
                "--inspect-bank", "genesis.work_ram_64k:0x0:4",          # 0: 'SLU5'
                "--inspect-bank", "genesis.work_ram_64k:0x480:12",       # 1: v5 CPU acks 0x91..0x93
                "--inspect-bank", "genesis.svp_dram_128k:0x0:80",        # 2: all 5 coproc results!
                "--inspect-bank", "snes.superfx_ram_64k:0x800:2",        # 3: Super FX MULT 7*9=63
                "--inspect-bank", "snes.superfx_ram_64k:0x1000:16",      # 4: Super FX 16 PLOT pixels
                "--inspect-bank", "snes.sa1_iram_2k:0x400:4",            # 5: 'SA1!'
                "--inspect-bank", "snes.st018_ram_16k:0x800:4",          # 6: 'ST18'
                "--inspect-bank", "nes.mmc5_exram_1k:0x0:4",             # 7: 'MMC5'
                "--inspect-bank", "atari2600.addon_sara_ram_128b:0x0:4", # 8: 'SARA'
                "--inspect-bank", "n64.addon_expansion_rdram_4m:0x0:4",  # 9: 'EXPK'
                "--inspect-bank", "saturn.addon_ram_cart_4m:0x0:4",      # 10: '4MB!'
                "--inspect-bank", "pce.addon_arcade_ram_2m:0x0:4",       # 11: 'AC2M'
            ]

            ev1, ev2 = root / "run1", root / "run2"
            rc1, out1, err1 = run_bh(*common_args, "--evidence", ev1)
            self.assertEqual(rc1, 0, msg=out1 + err1)
            rc2, out2, err2 = run_bh(*common_args, "--evidence", ev2)
            self.assertEqual(rc2, 0, msg=out2 + err2)
            m1, m2 = json.loads(out1), json.loads(out2)

            # 1. Cold-boot byte-exact determinism across ALL 33 CPUs & ALL 34 sound chips!
            self.assertEqual(m1["status"], "tick_limit")
            self.assertEqual(m1["artifacts"]["trace_sha256"], m2["artifacts"]["trace_sha256"])
            self.assertEqual(m1["video"]["frame_ppm_sha256"], m2["video"]["frame_ppm_sha256"])
            self.assertEqual(m1["audio"]["mix"]["wav_sha256"], m2["audio"]["mix"]["wav_sha256"])

            # 2. Verify ALL 33 active CPUs (30 base + Super FX GSU-2 + SA-1 + ST018 ARMv3)!
            self.assertEqual(len(m1["masters"]), 33)
            for cid in ("snes.addon_superfx", "snes.addon_sa1", "snes.addon_st018"):
                self.assertIn(cid, m1["masters"])
                self.assertGreater(m1["masters"][cid]["instructions"], 100, msg=f"{cid} low instructions")

            ins = [bytes.fromhex(x["bytes"]) for x in m1["inspections"]]
            self.assertEqual(ins[0], b"SLU5")
            self.assertEqual(list(struct.unpack(">3I", ins[1])), [0x91, 0x92, 0x93])

            # 3. Verify ALL 5 hardware cartridge math/decompression coprocessors + SVP DRAM!
            for cid in ("genesis.addon_svp", "snes.addon_dsp1", "snes.addon_cx4", "snes.addon_sdd1", "snes.addon_spc7110"):
                self.assertGreaterEqual(m1["devices"][cid]["ops_executed"], 1, msg=f"{cid} did not execute")
            svp_dram = ins[2]
            self.assertEqual(svp_dram[0x00:0x04], b"SVP!")
            self.assertEqual(struct.unpack_from(">II", svp_dram, 0x04), (70, 70))
            self.assertEqual(svp_dram[0x10:0x14], b"DSP1")
            self.assertEqual(struct.unpack_from(">II", svp_dram, 0x14), (32767, 0))
            self.assertEqual(svp_dram[0x20:0x24], b"CX4!")
            self.assertEqual(struct.unpack_from(">I", svp_dram, 0x24)[0], 50)
            self.assertEqual(svp_dram[0x30:0x34], b"SDD1")
            self.assertEqual(struct.unpack_from(">I", svp_dram, 0x34)[0], 0x13175234)
            self.assertEqual(svp_dram[0x40:0x44], b"7110")
            self.assertEqual(struct.unpack_from(">II", svp_dram, 0x44), (3600, 4))

            # 4. Verify Super FX GSU-2 MULT (7*9=63) + 16 PLOT pixels + SA-1 + ST018 + ALL 5 Expansion RAMs!
            self.assertEqual(struct.unpack("<H", ins[3])[0], 63)
            self.assertEqual(ins[4], b"\x5A" * 16)
            self.assertEqual(ins[5], b"SA1!")
            self.assertEqual(ins[6], b"ST18")
            self.assertEqual(ins[7], b"MMC5")
            self.assertEqual(ins[8], b"SARA")
            self.assertEqual(ins[9], b"EXPK")
            self.assertEqual(ins[10], b"4MB!")
            self.assertEqual(ins[11], b"AC2M")

            # 5. Verify ALL 34/34 hardware sound chips produced audible non-clipping 44.1 kHz stems!
            all_stems = sorted(m1["audio"]["stems"].keys())
            self.assertEqual(len(all_stems), 34, msg=f"stems={all_stems}")
            self.assertEqual(m1["audio"]["mix"]["clipped"], 0)
            for s in all_stems:
                st = m1["audio"]["stems"][s]
                self.assertGreater(st["peak"], 500, msg=f"{s} peak too low: {st}")
                self.assertGreater(st["nonzero_duration_ms"], 100.0, msg=f"{s} duration too short: {st}")
                self.assertEqual(st["clipped"], 0, msg=f"{s} clipped")

            # 6. Parallel causal falsification: muting each of the 7 new cartridge expansion audio chips alters mix!
            base_mix_sha = m1["audio"]["mix"]["wav_sha256"]

            def check_mute(aid):
                ev = root / f"mute_{aid.replace('.', '_')}"
                rc, out, err = run_bh(
                    "--machine", "custom", "--board", self.v5_lock, "--images", man_path,
                    "--input", inp_b, "--ticks", "26000000", "--timeout-ms", "45000",
                    "--mute-audio", aid, "--evidence", ev,
                )
                if rc != 0:
                    raise AssertionError(f"mute {aid} failed: {out}{err}")
                md = json.loads(out)
                return aid, md["audio"]["stems"][aid]["peak"], md["audio"]["mix"]["wav_sha256"]

            with ThreadPoolExecutor(max_workers=4) as pool:
                for aid, muted_peak, muted_mix_sha in pool.map(check_mute, NEW_AUDIO_ADDONS):
                    self.assertEqual(muted_peak, 0, msg=f"{aid} did not mute cleanly")
                    self.assertNotEqual(muted_mix_sha, base_mix_sha, msg=f"Muting {aid} did not change master mix!")


if __name__ == "__main__":
    unittest.main()
