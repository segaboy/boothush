"""IDEA-0002 v2 6-CPU / 5-Sound-Chip ClasSICK Quake 'The Sluice' integration & causal falsification test."""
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
from build_sluice_v2_guest import build_all_v2
from guest_asm import Asm68k, AsmSh4


def run_bh(*args):
    exe = os.environ["BOOTHUSH_EXE"]
    p = subprocess.run([exe, *[str(a) for a in args]], capture_output=True, text=True, check=False)
    return p.returncode, p.stdout, p.stderr


class Idea0002V2MultiChipTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.v1_lock = ROOT / "boards" / "idea0002-full-v1.lock.json"
        cls.v2_lock = ROOT / "boards" / "idea0002-full-v2.lock.json"
        cls.v2_sel = ROOT / "boards" / "idea0002-full-v2.selection.json"

    def test_v2_lock_canonical_and_v1_preserved(self):
        v1 = json.loads(self.v1_lock.read_text(encoding="utf-8"))
        self.assertEqual(v1["lock_sha256"], "20dbc5d44fc59fcf8d2c3e05024cebdb939fa7b1f751b1b3b51e0c708ce24a2c")

        v2 = json.loads(self.v2_lock.read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory() as td:
            out_lock = Path(td) / "regen.lock.json"
            rc, stdout, stderr = run_bh("--board-resolve", self.v2_sel, "--output", out_lock)
            self.assertEqual(rc, 0, msg=stdout + stderr)
            res = json.loads(stdout)
            self.assertEqual(res["lock_sha256"], v2["lock_sha256"])
            self.assertEqual(out_lock.read_bytes(), self.v2_lock.read_bytes())

    def test_sh4_hardware_reset_hold_until_68000_release(self):
        v2 = json.loads(self.v2_lock.read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            # 68000 guest that spins WITHOUT releasing board.sh4_reset_ctrl (0x400020)
            a = Asm68k(0, 0x20000)
            a.reset_vectors(0x10FFFC, "spin")
            a.label("spin")
            a.nop()
            a.bcc("bra", "spin")
            (td / "m68k_hold.rom").write_bytes(a.link())

            s = AsmSh4(0x0C000000, 0x1000)
            s.label("entry")
            s.mov_imm(0x77, 0)
            s.bra("entry")
            s.nop()
            (td / "sh4_held.bin").write_bytes(s.link())

            man = td / "hold.images.json"
            man.write_text(json.dumps({
                "schema_version": "boothush.guest_images.v1",
                "board_id": v2["board_id"],
                "board_lock_sha256": v2["lock_sha256"],
                "images": [
                    {"target_id": "genesis.boot_rom_128k", "path": "m68k_hold.rom", "offset": 0},
                    {
                        "target_id": "dreamcast.main_ram_16m",
                        "path": "sh4_held.bin",
                        "offset": 0,
                        "sh4_entry": 0x0C000000,
                        "sh4_sp": 0x0CFFF000,
                        "auto_start": False,
                    },
                ],
            }), encoding="utf-8")

            rc, stdout, stderr = run_bh(
                "--machine", "custom", "--board", self.v2_lock, "--images", man,
                "--ticks", "500", "--timeout-ms", "5000",
            )
            self.assertEqual(rc, 0, msg=stdout + stderr)
            m = json.loads(stdout)
            self.assertTrue(m["masters"]["dreamcast.cpu_sh4"]["reset_held"])
            self.assertEqual(m["masters"]["dreamcast.cpu_sh4"]["instructions"], 0)
            self.assertEqual(m["devices"]["board.sh4_reset_ctrl"]["releases"], 0)

    def test_sluice_v2_six_cpu_3d_determinism_and_five_audio_stems(self):
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            guest_dir = td / "guest"
            man_path = build_all_v2(guest_dir)
            inp_a = guest_dir / "input_area_a.json"
            inp_b = guest_dir / "input_area_b.json"

            # 1. Area A (no input)
            ev_a = td / "run_a"
            rc, out_a, err_a = run_bh(
                "--machine", "custom", "--board", self.v2_lock, "--images", man_path,
                "--input", inp_a, "--ticks", "6500000", "--timeout-ms", "25000",
                "--evidence", ev_a,
                "--inspect-bank", "dreamcast.main_ram_16m:0x2000:48",
                "--inspect-bank", "genesis.work_ram_64k:0:64",
            )
            self.assertEqual(rc, 0, msg=out_a + err_a)
            ma = json.loads(out_a)

            # 2. Area B (joystick UP/forward at 100 ms -> all 6 CPUs & all 5 sound chips active!)
            ev_b1 = td / "run_b1"
            rc, out_b1, err_b1 = run_bh(
                "--machine", "custom", "--board", self.v2_lock, "--images", man_path,
                "--input", inp_b, "--ticks", "12500000", "--timeout-ms", "25000",
                "--evidence", ev_b1,
                "--inspect-bank", "dreamcast.main_ram_16m:0x2000:48",
                "--inspect-bank", "genesis.work_ram_64k:0:64",
            )
            self.assertEqual(rc, 0, msg=out_b1 + err_b1)
            mb1 = json.loads(out_b1)

            # 3. Cold-boot deterministic repeat of Area B
            ev_b2 = td / "run_b2"
            rc, out_b2, err_b2 = run_bh(
                "--machine", "custom", "--board", self.v2_lock, "--images", man_path,
                "--input", inp_b, "--ticks", "12500000", "--timeout-ms", "25000",
                "--evidence", ev_b2,
                "--inspect-bank", "dreamcast.main_ram_16m:0x2000:48",
                "--inspect-bank", "genesis.work_ram_64k:0:64",
            )
            self.assertEqual(rc, 0, msg=out_b2 + err_b2)
            mb2 = json.loads(out_b2)

            # Verify all 6 CPUs ran
            expected_cpus = [
                "atari2600.cpu_6507", "dreamcast.cpu_sh4", "genesis.cpu_m68000",
                "genesis.cpu_z80a", "nes.cpu_2a03", "snes.cpu_spc700",
            ]
            for cpu in expected_cpus:
                self.assertGreater(mb1["masters"][cpu]["instructions"], 10000, msg=f"{cpu} did not execute")
            self.assertFalse(mb1["masters"]["dreamcast.cpu_sh4"]["reset_held"])
            self.assertEqual(mb1["devices"]["board.sh4_reset_ctrl"]["releases"], 1)
            self.assertGreater(mb1["devices"]["dreamcast.tmu0"]["reads"], 1000)

            # Verify SH-4 telemetry & WAD2 parsing + Area A -> Area B state change
            dc_a = bytes.fromhex(ma["inspections"][0]["bytes"])
            dc_b = bytes.fromhex(mb1["inspections"][0]["bytes"])
            self.assertEqual(dc_a[0], 0x51)
            self.assertEqual(dc_b[0], 0x51)
            self.assertEqual(dc_b[20:24], b"WAD2")
            self.assertEqual(struct.unpack_from("<I", dc_a, 4)[0], 1)  # 1 frame in Area A
            self.assertEqual(struct.unpack_from("<I", dc_b, 4)[0], 2)  # 2 frames in Area B
            self.assertEqual(struct.unpack_from("<I", dc_a, 12)[0], 0)
            self.assertEqual(struct.unpack_from("<I", dc_b, 12)[0], 24)  # player_z advanced
            self.assertEqual(struct.unpack_from("<I", dc_a, 16)[0], 0)
            self.assertEqual(struct.unpack_from("<I", dc_b, 16)[0], 52)  # sluice gate lifted open!
            self.assertEqual(mb1["memory_banks"]["dreamcast.vram_8m"]["high_water_written_offset"], 320 * 176 * 3)

            # Verify 68000 loaded 5 ClasSICK faces and received all 3 audio CPU acks
            wram_b = bytes.fromhex(mb1["inspections"][1]["bytes"])
            self.assertEqual(struct.unpack_from(">I", wram_b, 0x18)[0], 1)     # GATE_TRIGGERED
            self.assertEqual(struct.unpack_from(">I", wram_b, 0x1C)[0], 0xA5)  # SPC700 ack
            self.assertEqual(struct.unpack_from(">I", wram_b, 0x30)[0], 0x52)  # Z80A ack
            self.assertEqual(struct.unpack_from(">I", wram_b, 0x34)[0], 0x62)  # NES 2A03 ack
            self.assertEqual(struct.unpack_from(">I", wram_b, 0x3C)[0], 5)     # 5 ClasSICK faces

            # Verify all 3 video layers & final composite changed between Area A and Area B
            for k in ("frame_ppm_sha256", "sh4_3d_layer_ppm_sha256", "vdp_layer_ppm_sha256", "tia_layer_ppm_sha256"):
                self.assertNotEqual(ma["video"][k], mb1["video"][k], msg=f"video layer {k} did not change A->B")

            # Verify cold-boot byte-exact determinism
            self.assertEqual(mb1["artifacts"]["trace_sha256"], mb2["artifacts"]["trace_sha256"])
            self.assertEqual(mb1["video"]["frame_ppm_sha256"], mb2["video"]["frame_ppm_sha256"])
            self.assertEqual(mb1["video"]["sh4_3d_layer_ppm_sha256"], mb2["video"]["sh4_3d_layer_ppm_sha256"])
            self.assertEqual(mb1["audio"]["mix"]["wav_sha256"], mb2["audio"]["mix"]["wav_sha256"])

            # Verify ALL 5 sound chips have substantial non-clipping audible stems
            all_stems = [
                "atari2600.tia_audio",
                "snes.dsp_sdsp",
                "genesis.fm_ym2612",
                "genesis.psg_sn76489",
                "nes.apu_2a03",
            ]
            self.assertEqual(mb1["audio"]["mix"]["clipped"], 0)
            for s in all_stems:
                st = mb1["audio"]["stems"][s]
                self.assertGreater(st["peak"], 1000, msg=f"{s} peak too low")
                self.assertGreater(st["nonzero_duration_ms"], 80.0, msg=f"{s} duration too short")
                self.assertEqual(st["clipped"], 0, msg=f"{s} clipped")

            # 4. Controlled causal mute falsification for EVERY ONE of the 5 sound chips!
            for target in all_stems:
                ev_m = td / f"mute_{target.replace('.', '_')}"
                rc, out_m, err_m = run_bh(
                    "--machine", "custom", "--board", self.v2_lock, "--images", man_path,
                    "--input", inp_b, "--ticks", "12500000", "--timeout-ms", "25000",
                    "--evidence", ev_m, "--mute-audio", target,
                )
                self.assertEqual(rc, 0, msg=out_m + err_m)
                mm = json.loads(out_m)
                # Muted chip drops to complete silence
                self.assertEqual(mm["audio"]["stems"][target]["peak"], 0, msg=f"{target} did not mute")
                self.assertEqual(mm["audio"]["stems"][target]["nonzero_samples"], 0)
                # All other 4 stems remain byte-identical!
                for other in all_stems:
                    if other != target:
                        self.assertEqual(
                            mm["audio"]["stems"][other]["wav_sha256"],
                            mb1["audio"]["stems"][other]["wav_sha256"],
                            msg=f"muting {target} unexpectedly altered {other}",
                        )
                # Final mix changes, proving causal contribution
                self.assertNotEqual(mm["audio"]["mix"]["wav_sha256"], mb1["audio"]["mix"]["wav_sha256"])
                # CPU/bus execution trace & 3D video stay 100% byte-identical!
                self.assertEqual(mm["artifacts"]["trace_sha256"], mb1["artifacts"]["trace_sha256"])
                self.assertEqual(mm["video"]["frame_ppm_sha256"], mb1["video"]["frame_ppm_sha256"])


if __name__ == "__main__":
    unittest.main()
