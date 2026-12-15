"""Gate C & Gate D tests: Quake PVS/R_MarkLeaves guest execution, Sluice audiovisual output, and causal falsification."""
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
from build_sluice_guest import build_all


def run_bh(*args):
    exe = os.environ["BOOTHUSH_EXE"]
    proc = subprocess.run(
        [exe, *map(str, args)],
        capture_output=True,
        text=True,
        timeout=45,
        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
    )
    return proc.returncode, proc.stdout, proc.stderr


def read_ppm_rgb(path: Path):
    raw = path.read_bytes()
    parts = raw.split(b"\n", 3)
    assert parts[0] == b"P6", f"unexpected PPM magic {parts[0]!r}"
    w, h = map(int, parts[1].split())
    assert parts[2] == b"255"
    pixels = parts[3]
    assert len(pixels) == w * h * 3
    return w, h, pixels


def pixel_at(pixels: bytes, width: int, x: int, y: int):
    off = (y * width + x) * 3
    return (pixels[off], pixels[off + 1], pixels[off + 2])


class Idea0002QuakeSluiceTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp_root = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        cls.guest_dir = Path(cls.tmp_root.name) / "sluice_guest"
        cls.sym_map = build_all(cls.guest_dir)
        cls.images = cls.guest_dir / "images.json"
        cls.lock = ROOT / "boards" / "idea0002-full-v1.lock.json"

    @classmethod
    def tearDownClass(cls):
        cls.tmp_root.cleanup()

    def setUp(self):
        self.run_tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(self.run_tmp.cleanup)
        self.dir = Path(self.run_tmp.name)

    def run_sluice(self, name, events=None, ticks=120000, extra_args=()):
        ev_dir = self.dir / name
        args = [
            "--machine", "custom",
            "--board", self.lock,
            "--images", self.images,
            "--ticks", str(ticks),
            "--timeout-ms", "20000",
            "--evidence", ev_dir,
            "--inspect-bank", "genesis.work_ram_64k:0:84",
            "--inspect-bank", "genesis.work_ram_64k:0x80:72",
            "--inspect-bank", "atari2600.riot_ram_128b:0:4",
        ]
        if events is not None:
            rep = self.dir / f"{name}_input.json"
            rep.write_text(json.dumps({"events": events}), encoding="utf-8")
            args.extend(["--input", rep])
        args.extend(extra_args)
        rc, stdout, stderr = run_bh(*args)
        self.assertEqual((rc, stderr), (0, ""), stdout)
        return json.loads(stdout), ev_dir

    @staticmethod
    def parse_ram_state(res):
        b0 = bytes.fromhex(res["inspections"][0]["bytes"])
        vals = struct.unpack_from(">12I", b0, 0)
        pvs_out = b0[0x40:0x44]
        guarded = b0[0x48:0x54]
        nodes = struct.unpack_from(">36H", bytes.fromhex(res["inspections"][1]["bytes"]), 0)
        riot_ram = bytes.fromhex(res["inspections"][2]["bytes"])
        return {
            "magic": vals[0],
            "player_pos": vals[1],
            "viewleaf": vals[2],
            "oldviewleaf": vals[3],
            "visframecount": vals[4],
            "surface_mask": vals[5],
            "gate_triggered": vals[6],
            "spc_ack": vals[7],
            "last_input": vals[8],
            "inputs_consumed": vals[9],
            "reuse_count": vals[10],
            "selftest_flags": vals[11],
            "pvs_out": pvs_out,
            "guarded": guarded,
            "node_visframe": nodes,
            "riot_ram": riot_ram,
        }

    def test_gate_c_baseline_area_a_selftest_reuse_and_1bit_controlled_change(self):
        # 1. Baseline no-input run (Area A)
        res_a, ev_a = self.run_sluice("area_a_baseline", events=[], ticks=40000)
        st_a = self.parse_ram_state(res_a)
        self.assertEqual(st_a["magic"], 0x534C5549)
        self.assertEqual(st_a["selftest_flags"], 0x0F)  # trunc, zero-run, overlong, null-vis all passed!
        self.assertEqual(st_a["guarded"].hex(), "aaaaaaaacccccccc55555555")
        self.assertEqual(st_a["viewleaf"], 1)
        self.assertEqual(st_a["oldviewleaf"], 1)
        self.assertEqual(st_a["visframecount"], 1)
        self.assertEqual(st_a["reuse_count"], 1)  # Repeated frame in Area A reused visframecount == 1!
        self.assertEqual(st_a["pvs_out"], bytes([0x05, 0x00, 0x00, 0x80]))
        self.assertEqual(st_a["surface_mask"], 0x07)  # Leaves 1, 3, 32 visible
        self.assertEqual(st_a["gate_triggered"], 0)
        self.assertEqual(st_a["spc_ack"], 0)
        # Check BSP leaf & ancestor markings: leaves 1,3,32 + AreaA subtree 34 + root 33 == 1; leaf 2 & AreaB 35 == 0
        nv = st_a["node_visframe"]
        self.assertEqual((nv[1], nv[3], nv[32], nv[34], nv[33]), (1, 1, 1, 1, 1))
        self.assertEqual((nv[2], nv[35]), (0, 0))
        # No-input control must have silent audio!
        self.assertEqual(res_a["audio"]["stems"]["atari2600.tia_audio"]["peak"], 0)
        self.assertEqual(res_a["audio"]["stems"]["snes.dsp_sdsp"]["peak"], 0)

        # 2. Controlled 1-bit change to Area A PVS (05 00 02 80 -> 01 00 02 80 via live SDRAM overlay!)
        res_ctrl, ev_ctrl = self.run_sluice(
            "area_a_1bit_change", events=[], ticks=40000,
            extra_args=["--overlay", "dreamcast.main_ram_16m:0x10000:01"],
        )
        st_c = self.parse_ram_state(res_ctrl)
        self.assertEqual(st_c["pvs_out"], bytes([0x01, 0x00, 0x00, 0x80]))
        self.assertEqual(st_c["surface_mask"], 0x05)  # Leaf 3 removed; Leaf 1 & Leaf 32 intact!
        self.assertEqual((st_c["node_visframe"][1], st_c["node_visframe"][3], st_c["node_visframe"][32]), (1, 0, 1))

        # Verify actual rendered pixels on Genesis VDP: Leaf 3 region turns black, Leaf 32 stays identical!
        w_a, h_a, pix_a = read_ppm_rgb(ev_a / "frame.ppm")
        w_c, h_c, pix_c = read_ppm_rgb(ev_ctrl / "frame.ppm")
        self.assertEqual((w_a, h_a, w_c, h_c), (320, 240, 320, 240))
        self.assertEqual(pixel_at(pix_a, 320, 64, 80), (252, 252, 0))   # Leaf 3 gold surface visible in Area A
        self.assertEqual(pixel_at(pix_c, 320, 64, 80), (0, 0, 0))       # Leaf 3 removed by 1-bit PVS flip!
        self.assertEqual(pixel_at(pix_a, 320, 224, 80), (0, 72, 252))   # Leaf 32 cyan wall visible
        self.assertEqual(pixel_at(pix_c, 320, 224, 80), (0, 72, 252))   # Leaf 32 unchanged!

    def test_gate_c_both_directions_across_boundary_and_revisit(self):
        # Forward at 2ms (A->B), Neutral at 15ms, Back at 30ms (B->A)
        events = [
            {"time_ns": 2000000, "device_id": "atari2600.riot_6532", "pin": "swcha", "value": 0xEF},
            {"time_ns": 15000000, "device_id": "atari2600.riot_6532", "pin": "swcha", "value": 0xFF},
            {"time_ns": 30000000, "device_id": "atari2600.riot_6532", "pin": "swcha", "value": 0xDF},
        ]
        res, _ = self.run_sluice("roundtrip_ab_a", events=events, ticks=120000)
        st = self.parse_ram_state(res)
        self.assertEqual(st["inputs_consumed"], 2)
        self.assertEqual(st["viewleaf"], 1)
        self.assertEqual(st["visframecount"], 3)
        self.assertEqual(st["pvs_out"], bytes([0x05, 0x00, 0x00, 0x80]))
        self.assertEqual(st["surface_mask"], 0x07)
        nv = st["node_visframe"]
        self.assertEqual((nv[1], nv[3], nv[32], nv[34], nv[33]), (3, 3, 3, 3, 3))
        self.assertEqual((nv[2], nv[35]), (2, 2))  # Visited Area B at frame 2, then restored Area A at frame 3!

    def test_gate_d_audiovisual_determinism_and_causal_audio_muting(self):
        forward_ev = [{"time_ns": 2000000, "device_id": "atari2600.riot_6532", "pin": "swcha", "value": 0xEF}]
        # Run twice from cold reset to prove byte-for-byte determinism!
        res_1, ev_1 = self.run_sluice("gate_run_1", events=forward_ev, ticks=120000)
        res_2, ev_2 = self.run_sluice("gate_run_2", events=forward_ev, ticks=120000)
        self.assertEqual(res_1, res_2)
        for fname in ("trace.jsonl", "frame.ppm", "frame_vdp_layer.ppm", "frame_tia_layer.ppm",
                      "stem_atari2600_tia_audio.wav", "stem_snes_dsp_sdsp.wav", "mix.wav"):
            self.assertEqual((ev_1 / fname).read_bytes(), (ev_2 / fname).read_bytes(), f"mismatch on {fname}")

        st = self.parse_ram_state(res_1)
        self.assertEqual(st["viewleaf"], 2)
        self.assertEqual(st["pvs_out"], bytes([0x02, 0x00, 0x00, 0x00]))
        self.assertEqual(st["surface_mask"], 0x08)  # Area B rising gate!
        self.assertEqual(st["gate_triggered"], 1)
        self.assertEqual(st["spc_ack"], 0xA5)
        self.assertEqual(res_1["masters"]["snes.cpu_spc700"]["sdsp_kon_events"], 1)

        # Verify VDP Leaf 2 rising gate pixels AND Atari 2600 TIA HUD pixels changed vs Area A baseline!
        res_a, ev_a = self.run_sluice("gate_control_no_input", events=[], ticks=120000)
        _, _, pix_b = read_ppm_rgb(ev_1 / "frame.ppm")
        _, _, pix_a = read_ppm_rgb(ev_a / "frame.ppm")
        self.assertEqual(pixel_at(pix_a, 320, 140, 150), (0, 0, 0))        # Gate absent in Area A
        self.assertEqual(pixel_at(pix_b, 320, 140, 150), (36, 252, 36))    # Rising gate green in Area B!
        self.assertNotEqual(res_1["video"]["tia_layer_ppm_sha256"], res_a["video"]["tia_layer_ppm_sha256"])

        # Verify BOTH audio stems contributed audibly to mix!
        self.assertGreater(res_1["audio"]["stems"]["atari2600.tia_audio"]["peak"], 4000)
        self.assertGreater(res_1["audio"]["stems"]["snes.dsp_sdsp"]["peak"], 4000)
        self.assertGreater(res_1["audio"]["mix"]["peak"], 8000)
        self.assertEqual(res_1["audio"]["mix"]["clipped"], 0)

        # Mute ONLY SNES S-DSP -> identical trace/execution/TIA stem, S-DSP peak drops to 0!
        res_m_dsp, _ = self.run_sluice("mute_sdsp", events=forward_ev, ticks=120000,
                                       extra_args=["--mute-audio", "snes.dsp_sdsp"])
        self.assertEqual(res_m_dsp["artifacts"]["trace_sha256"], res_1["artifacts"]["trace_sha256"])
        self.assertEqual(res_m_dsp["audio"]["stems"]["snes.dsp_sdsp"]["peak"], 0)
        self.assertEqual(res_m_dsp["audio"]["stems"]["atari2600.tia_audio"]["wav_sha256"],
                         res_1["audio"]["stems"]["atari2600.tia_audio"]["wav_sha256"])
        self.assertEqual(res_m_dsp["audio"]["mix"]["wav_sha256"],
                         res_1["audio"]["stems"]["atari2600.tia_audio"]["wav_sha256"])

        # Mute ONLY Atari 2600 TIA audio -> identical trace/execution/S-DSP stem, TIA peak drops to 0!
        res_m_tia, _ = self.run_sluice("mute_tia", events=forward_ev, ticks=120000,
                                       extra_args=["--mute-audio", "atari2600.tia_audio"])
        self.assertEqual(res_m_tia["artifacts"]["trace_sha256"], res_1["artifacts"]["trace_sha256"])
        self.assertEqual(res_m_tia["audio"]["stems"]["atari2600.tia_audio"]["peak"], 0)
        self.assertEqual(res_m_tia["audio"]["stems"]["snes.dsp_sdsp"]["wav_sha256"],
                         res_1["audio"]["stems"]["snes.dsp_sdsp"]["wav_sha256"])
        self.assertEqual(res_m_tia["audio"]["mix"]["wav_sha256"],
                         res_1["audio"]["stems"]["snes.dsp_sdsp"]["wav_sha256"])


if __name__ == "__main__":
    unittest.main()
