"""IDEA-0002 v3 13-CPU / 10-Sound-Chip ClasSICK Quake 'The Sluice v3' integration & 10-stem causal mute test."""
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
from build_sluice_v3_guest import build_all_v3


def run_bh(*args):
    exe = os.environ["BOOTHUSH_EXE"]
    p = subprocess.run([exe, *[str(a) for a in args]], capture_output=True, text=True, check=False)
    return p.returncode, p.stdout, p.stderr


class Idea0002V3ThirteenCpuTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v1_lock = ROOT / "boards" / "idea0002-full-v1.lock.json"
        cls.v2_lock = ROOT / "boards" / "idea0002-full-v2.lock.json"
        cls.v3_lock = ROOT / "boards" / "idea0002-full-v3.lock.json"
        cls.v3_sel = ROOT / "boards" / "idea0002-full-v3.selection.json"

    def test_v3_lock_canonical_and_predecessors_preserved(self):
        v1 = json.loads(self.v1_lock.read_text(encoding="utf-8"))
        v2 = json.loads(self.v2_lock.read_text(encoding="utf-8"))
        v3 = json.loads(self.v3_lock.read_text(encoding="utf-8"))
        self.assertEqual(v1["lock_sha256"], "20dbc5d44fc59fcf8d2c3e05024cebdb939fa7b1f751b1b3b51e0c708ce24a2c")
        self.assertEqual(v2["lock_sha256"], "6f4553321750bad3241bb144528e5e348fd3e9aee85c19c2b5462994d5470185")
        with tempfile.TemporaryDirectory() as td:
            out_lock = Path(td) / "v3.lock.json"
            rc, stdout, stderr = run_bh("--board-resolve", self.v3_sel, "--output", out_lock)
            self.assertEqual(rc, 0, msg=stdout + stderr)
            self.assertEqual(json.loads(stdout)["lock_sha256"], v3["lock_sha256"])
            self.assertEqual(out_lock.read_bytes(), self.v3_lock.read_bytes())

    def test_sluice_v3_thirteen_cpus_ten_sound_chips_and_causal_mutes(self):
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            guest_dir = td / "guest"
            man_path = build_all_v3(guest_dir)
            inp_b = guest_dir / "input_area_b.json"

            common_args = [
                "--machine", "custom", "--board", self.v3_lock, "--images", man_path,
                "--input", inp_b, "--ticks", "15500000", "--timeout-ms", "25000",
                "--inspect-bank", "genesis.work_ram_64k:0x50:28",
                "--inspect-bank", "ps1.main_ram_2m:0x1000:4",
                "--inspect-bank", "n64.rdram_4m:0x1000:8",
                "--inspect-bank", "sega32x.sdram_256k:0x1000:4",
                "--inspect-bank", "saturn.work_ram_high_1m:0x1000:4",
            ]

            # 1. Two cold-boot runs to verify bit-exact determinism across all 13 CPUs & 10 sound chips
            ev1, ev2 = td / "run1", td / "run2"
            rc1, out1, err1 = run_bh(*common_args, "--evidence", ev1)
            self.assertEqual(rc1, 0, msg=out1 + err1)
            rc2, out2, err2 = run_bh(*common_args, "--evidence", ev2)
            self.assertEqual(rc2, 0, msg=out2 + err2)
            m1, m2 = json.loads(out1), json.loads(out2)

            self.assertEqual(m1["artifacts"]["trace_sha256"], m2["artifacts"]["trace_sha256"])
            self.assertEqual(m1["video"]["frame_ppm_sha256"], m2["video"]["frame_ppm_sha256"])
            self.assertEqual(m1["audio"]["mix"]["wav_sha256"], m2["audio"]["mix"]["wav_sha256"])

            # 2. Verify all 13 cooperating console CPUs executed real instructions
            expected_cpus = [
                "atari2600.cpu_6507", "atari5200.cpu_6502c", "dreamcast.cpu_sh4",
                "gameboy.cpu_lr35902", "genesis.cpu_m68000", "genesis.cpu_z80a",
                "n64.cpu_vr4300", "nes.cpu_2a03", "ps1.cpu_r3000a",
                "saturn.cpu_sh2_master", "sega32x.cpu_sh2_master", "sms.cpu_z80a",
                "snes.cpu_spc700",
            ]
            self.assertEqual(sorted(m1["masters"].keys()), expected_cpus)
            for cpu in expected_cpus:
                self.assertGreater(m1["masters"][cpu]["instructions"], 20000, msg=f"{cpu} low instructions")

            # Verify all 7 new hardware mailbox acks & 32-bit worker RAM telemetry signatures
            acks = struct.unpack(">7I", bytes.fromhex(m1["inspections"][0]["bytes"]))
            self.assertEqual(list(acks), [0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77])
            self.assertEqual(bytes.fromhex(m1["inspections"][1]["bytes"]), b"!1SP")  # PS1 LE 0x50533121
            self.assertEqual(bytes.fromhex(m1["inspections"][2]["bytes"])[:4], b"N64!")
            self.assertEqual(struct.unpack_from(">I", bytes.fromhex(m1["inspections"][2]["bytes"]), 4)[0], 576)
            self.assertEqual(bytes.fromhex(m1["inspections"][3]["bytes"]), b"32X!")
            self.assertEqual(bytes.fromhex(m1["inspections"][4]["bytes"]), b"SAT!")
            self.assertEqual(m1["memory_banks"]["dreamcast.vram_8m"]["high_water_written_offset"], 320 * 176 * 3)

            # 3. Verify ALL 10 sound chips produced audible, non-clipping 44.1 kHz stems
            all_stems = [
                "atari2600.tia_audio", "atari5200.pokey", "gameboy.apu_dmg",
                "genesis.fm_ym2612", "genesis.psg_sn76489", "nes.apu_2a03",
                "ps1.spu", "sega32x.pwm_audio", "sms.psg_sn76489", "snes.dsp_sdsp",
            ]
            self.assertEqual(sorted(m1["audio"]["stems"].keys()), all_stems)
            self.assertEqual(m1["audio"]["mix"]["clipped"], 0)
            for s in all_stems:
                st = m1["audio"]["stems"][s]
                self.assertGreater(st["peak"], 1000, msg=f"{s} peak too low")
                self.assertGreater(st["nonzero_duration_ms"], 80.0, msg=f"{s} duration too short")
                self.assertEqual(st["clipped"], 0, msg=f"{s} clipped")

            # 4. Run 10 individual causal --mute-audio interventions in parallel!
            def run_mute(target):
                ev_m = td / f"mute_{target.replace('.', '_')}"
                rc, out, err = run_bh(
                    "--machine", "custom", "--board", self.v3_lock, "--images", man_path,
                    "--input", inp_b, "--ticks", "15500000", "--timeout-ms", "25000",
                    "--evidence", ev_m, "--mute-audio", target,
                )
                return target, rc, out, err

            with ThreadPoolExecutor(max_workers=4) as ex:
                results = list(ex.map(run_mute, all_stems))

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
                            msg=f"muting {target} unexpectedly changed {other}",
                        )
                self.assertNotEqual(mm["audio"]["mix"]["wav_sha256"], m1["audio"]["mix"]["wav_sha256"])
                self.assertEqual(mm["artifacts"]["trace_sha256"], m1["artifacts"]["trace_sha256"])
                self.assertEqual(mm["video"]["frame_ppm_sha256"], m1["video"]["frame_ppm_sha256"])


if __name__ == "__main__":
    unittest.main()
