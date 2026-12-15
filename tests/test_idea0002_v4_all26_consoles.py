"""IDEA-0002 v4 ALL-26-CONSOLE (30 CPUs / 27 Sound Chips) ClasSICK Quake integration & 17-new-stem causal mute suite."""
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
from build_sluice_v4_guest import build_all_v4


def run_bh(*args):
    exe = os.environ["BOOTHUSH_EXE"]
    p = subprocess.run([exe, *[str(a) for a in args]], capture_output=True, text=True, check=False)
    return p.returncode, p.stdout, p.stderr


class Idea0002V4All26ConsolesTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v1_lock = ROOT / "boards" / "idea0002-full-v1.lock.json"
        cls.v2_lock = ROOT / "boards" / "idea0002-full-v2.lock.json"
        cls.v3_lock = ROOT / "boards" / "idea0002-full-v3.lock.json"
        cls.v4_lock = ROOT / "boards" / "idea0002-full-v4.lock.json"
        cls.v4_sel = ROOT / "boards" / "idea0002-full-v4.selection.json"

    def test_v4_lock_canonical_and_predecessors_preserved(self):
        self.assertEqual(json.loads(self.v1_lock.read_text(encoding="utf-8"))["lock_sha256"],
                         "20dbc5d44fc59fcf8d2c3e05024cebdb939fa7b1f751b1b3b51e0c708ce24a2c")
        self.assertEqual(json.loads(self.v2_lock.read_text(encoding="utf-8"))["lock_sha256"],
                         "6f4553321750bad3241bb144528e5e348fd3e9aee85c19c2b5462994d5470185")
        self.assertEqual(json.loads(self.v3_lock.read_text(encoding="utf-8"))["lock_sha256"],
                         "a6d58c583a54a55a0f4b775a93d131d92064a53251a39b13e388b2695525f611")
        v4 = json.loads(self.v4_lock.read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory() as td:
            out_lock = Path(td) / "v4.lock.json"
            rc, stdout, stderr = run_bh("--board-resolve", self.v4_sel, "--output", out_lock)
            self.assertEqual(rc, 0, msg=stdout + stderr)
            self.assertEqual(json.loads(stdout)["lock_sha256"], v4["lock_sha256"])
            self.assertEqual(out_lock.read_bytes(), self.v4_lock.read_bytes())

    def test_sluice_v4_all_26_consoles_30_cpus_27_sound_chips(self):
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            guest_dir = td / "guest"
            man_path = build_all_v4(guest_dir)
            inp_b = guest_dir / "input_area_b.json"

            common_args = [
                "--machine", "custom", "--board", self.v4_lock, "--images", man_path,
                "--input", inp_b, "--ticks", "26000000", "--timeout-ms", "45000",
                "--inspect-bank", "genesis.work_ram_64k:0x400:68",
                "--inspect-bank", "snes.wram_128k:0x800:4",
            ]

            ev1, ev2 = td / "run1", td / "run2"
            rc1, out1, err1 = run_bh(*common_args, "--evidence", ev1)
            self.assertEqual(rc1, 0, msg=out1 + err1)
            rc2, out2, err2 = run_bh(*common_args, "--evidence", ev2)
            self.assertEqual(rc2, 0, msg=out2 + err2)
            m1, m2 = json.loads(out1), json.loads(out2)

            # 1. Cold-boot byte-exact determinism across ALL 30 CPUs & ALL 27 sound chips!
            self.assertEqual(m1["artifacts"]["trace_sha256"], m2["artifacts"]["trace_sha256"])
            self.assertEqual(m1["video"]["frame_ppm_sha256"], m2["video"]["frame_ppm_sha256"])
            self.assertEqual(m1["audio"]["mix"]["wav_sha256"], m2["audio"]["mix"]["wav_sha256"])

            # 2. Verify ALL 30 CPUs across ALL 26 donor consoles ran real code!
            self.assertEqual(len(m1["masters"]), 30)
            donors_active = {cid.split(".")[0] for cid in m1["masters"].keys()}
            self.assertEqual(len(donors_active), 26, msg=f"active donors: {sorted(donors_active)}")
            for cid, stats in m1["masters"].items():
                self.assertGreater(stats["instructions"], 10000, msg=f"{cid} low instructions")

            # Verify all 17 new v4 hardware mailbox acks (0x80..0x90) + SNES 5A22 WRAM signature
            acks = struct.unpack(">17I", bytes.fromhex(m1["inspections"][0]["bytes"]))
            self.assertEqual(list(acks), list(range(0x80, 0x91)))
            self.assertEqual(bytes.fromhex(m1["inspections"][1]["bytes"]), b"5A22")
            self.assertEqual(m1["memory_banks"]["dreamcast.vram_8m"]["high_water_written_offset"], 320 * 176 * 3)

            # 3. Verify ALL 27/27 sound chips produced audible non-clipping 44.1 kHz stems!
            all_stems = sorted(m1["audio"]["stems"].keys())
            self.assertEqual(len(all_stems), 27)
            self.assertEqual(m1["audio"]["mix"]["clipped"], 0)
            for s in all_stems:
                st = m1["audio"]["stems"][s]
                self.assertGreater(st["peak"], 1000, msg=f"{s} peak too low")
                self.assertGreater(st["nonzero_duration_ms"], 100.0, msg=f"{s} duration too short")
                self.assertEqual(st["clipped"], 0, msg=f"{s} clipped")

            # 4. Causal --mute-audio falsification for ALL 17 newly added v4 sound chips in parallel!
            new_v4_stems = [
                "3do.clio_dspp", "atari7800.tia_audio", "colecovision.psg_sn76489",
                "dreamcast.aica_dsp", "gamegear.psg_stereo", "gbc.apu_cgb",
                "intellivision.psg_8914", "jaguar.jerry_asic", "lynx.mikey_audio",
                "n64.ai", "neogeo.fm_ym2610", "ngpc.t6w28_psg",
                "odyssey2.vdc_sound", "pce.psg_huc6280", "saturn.scsp_fh1",
                "segacd.pcm_rf5c164", "wsc.sphinx_audio",
            ]

            def run_mute(target):
                ev_m = td / f"mute_{target.replace('.', '_')}"
                rc, out, err = run_bh(
                    "--machine", "custom", "--board", self.v4_lock, "--images", man_path,
                    "--input", inp_b, "--ticks", "26000000", "--timeout-ms", "45000",
                    "--evidence", ev_m, "--mute-audio", target,
                )
                return target, rc, out, err

            with ThreadPoolExecutor(max_workers=6) as ex:
                results = list(ex.map(run_mute, new_v4_stems))

            for target, rc, out_m, err_m in results:
                self.assertEqual(rc, 0, msg=f"mute {target} failed: {out_m}{err_m}")
                mm = json.loads(out_m)
                self.assertEqual(mm["audio"]["stems"][target]["peak"], 0, msg=f"{target} did not mute")
                self.assertEqual(mm["audio"]["stems"][target]["nonzero_samples"], 0)
                for other in all_stems:
                    if other != target:
                        self.assertEqual(
                            mm["audio"]["stems"][other]["wav_sha256"],
                            m1["audio"]["stems"][other]["wav_sha256"],
                            msg=f"muting {target} unexpectedly altered {other}",
                        )
                self.assertNotEqual(mm["audio"]["mix"]["wav_sha256"], m1["audio"]["mix"]["wav_sha256"])
                self.assertEqual(mm["artifacts"]["trace_sha256"], m1["artifacts"]["trace_sha256"])
                self.assertEqual(mm["video"]["frame_ppm_sha256"], m1["video"]["frame_ppm_sha256"])


if __name__ == "__main__":
    unittest.main()
