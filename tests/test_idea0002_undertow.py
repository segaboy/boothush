"""The Sluice score, mixer, and gate transition, through BootHush only."""
import hashlib
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest
import wave

from test_idea0002_board import ROOT, run_bh
from test_idea0002_st018 import fixture_wad
from build_st018_pvs import llvm_tools
from build_sluice_v6 import build_v6, BOARD
from score_instruments import DEVICE_IDS
from undertow import DURATION_US, PULSES, compose

V7 = ROOT / "boards/idea0002-full-v7.lock.json"


class UndertowTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def capture(self, images, dest, *extra, deadline=DURATION_US, code=0, board=BOARD):
        rc, out, err = run_bh("--machine", "custom", "--board", board, "--images", images,
                              "--ticks", 68000000, "--timeout-ms", 28000,
                              "--until-us", deadline, "--inspect-bank", "genesis.work_ram_64k:0x500:20",
                              "--evidence", self.root / dest, *extra)
        self.assertEqual(rc, code, (out + err)[:800])
        result = json.loads(out)
        if not code:
            self.assertEqual(result["status"], "guest_time_limit")
            self.assertEqual(result["trace"]["dropped"], 0)
            self.assertFalse(result["audio"]["truncated"])
            self.assertEqual(set(result["audio"]["stems"]), set(DEVICE_IDS))
            self.assertEqual(result["audio"]["mix"]["overrange_samples"], 0)
            self.assertEqual(result["audio"]["mix"]["clipped"], 0)
            self.assertEqual(result["audio"]["mix"]["wav_sha256"],
                             hashlib.sha256((self.root / dest / "mix.wav").read_bytes()).hexdigest())
        return result

    def test_complete_phrase_loop_and_replay(self):
        manifest = build_v6(self.root / "guest", preview=True)
        with self.assertRaises(FileExistsError):
            build_v6(manifest.parent, preview=True)
        result = self.capture(manifest, "full")
        self.assertEqual(result, self.capture(manifest, "again"))
        self.assertEqual(result["audio"]["mix"]["master_gain_q8"], 1792)
        self.assertAlmostEqual(result["audio"]["mix"]["samples"], 44100 * DURATION_US / 1e6, delta=1)
        self.assertTrue(all(s["nonzero_samples"] > 1000 and not s["clipped"]
                            for s in result["audio"]["stems"].values()))
        times = {beat for p, _, _, length, _ in compose() for beat in (p, p + length) if beat < PULSES}
        def state(run):
            return struct.unpack(">5I", bytes.fromhex(run["inspections"][0]["bytes"]))
        _, due, dispatched, gate, last = state(result)
        self.assertEqual((dispatched, gate), (len(times), 0))
        self.assertTrue(0 <= due - DURATION_US < 1000)
        self.assertAlmostEqual(last, max(times) * DURATION_US / PULSES, delta=1000)
        wrapped = self.capture(manifest, "wrap", deadline=DURATION_US + 10000)
        self.assertEqual(state(wrapped)[2], len(times) + 1)

    def test_fixed_point_master_and_isolated_channel(self):
        manifest = build_v6(self.root / "guest", preview=True)
        doc = json.loads(manifest.read_text())
        def render(folder, profile, code=0):
            doc["mix_q8"] = profile
            manifest.write_text(json.dumps(doc))
            return self.capture(manifest, folder, deadline=40000, code=code)
        unit = render("unity", {})
        muted = render("zero", {"master": 0})
        self.assertEqual(unit["audio"]["stems"], muted["audio"]["stems"])
        self.assertEqual(muted["audio"]["mix"]["peak"], 0)
        self.assertEqual(unit["masters"], muted["masters"])
        self.assertEqual(unit["artifacts"], muted["artifacts"])
        gains = {i: 0 for i in DEVICE_IDS}
        gains["3do.clio_dspp"] = 768
        gains["master"] = 512
        single = render("solo", gains)
        self.assertEqual(single["audio"]["stems"]["3do.clio_dspp"]["gain_q8"], 768)
        # 3x offsets the extra device divisor, 2x offsets master headroom.
        for filename in ("mix.wav", "stem_3do_clio_dspp.wav"):
            with wave.open(str(self.root / "solo" / filename)) as stream:
                self.assertGreater(stream.getnframes(), 1500)
        self.assertEqual((self.root / "solo/mix.wav").read_bytes(),
                         (self.root / "solo/stem_3do_clio_dspp.wav").read_bytes())
        for profile in ({"master": -1}, {"master": 4097}, {"master": True}, {"master": 1.5},
                        {"ps1.spu": 1025}, {"missing": 256}, {"genesis.cpu_m68000": 1}, []):
            self.assertEqual(render("bad", profile, 2)["error_code"], "image_load_error")
            self.assertFalse((self.root / "bad").exists())

    def test_v7_sound_processors_own_their_parts(self):
        images = build_v6(self.root / "guest", preview=True, version=7)
        result = self.capture(images, "players", board=V7, deadline=2100000)
        owners = {
            "neogeo.fm_ym2610": "neogeo.cpu_z80a",
            "ngpc.t6w28_psg": "ngpc.cpu_z80a",
            "genesis.psg_sn76489": "genesis.cpu_z80a",
            "dreamcast.aica_dsp": "dreamcast.aica_arm7",
            "saturn.scsp_fh1": "saturn.cpu_m68ec000",
        }
        self.assertEqual(set(result["masters"]), set(owners.values()) | {"snes.cpu_spc700", "genesis.cpu_m68000"})
        trace = [json.loads(s) for s in (self.root / "players/trace.jsonl").read_text().splitlines()]
        for device, processor in owners.items():
            writes = [t for t in trace if t["device"] == device and t["op"].endswith("_write")]
            self.assertEqual({t["master"] for t in writes}, {processor}, device)
        spc = result["masters"]["snes.cpu_spc700"]
        self.assertGreater(spc["sdsp_kon_events"], 1)
        self.assertEqual(spc["host_port_writes"], spc["spc_port_writes"])
        self.assertEqual([i for i, s in result["audio"]["stems"].items() if not s["nonzero_samples"]], [])

    def test_visible_leaf_selects_second_entrance(self):
        try:
            llvm_tools()
        except FileNotFoundError as err:
            if os.environ.get("BOOTHUSH_ARM_LLVM_BIN"):
                raise
            self.skipTest(str(err))
        fixture_wad(self.root / "scene.wad")
        images = build_v6(self.root / "guest", wad_path=self.root / "scene.wad", version=7)
        args = ["--input", images.parent / "input_area_b.json", "--video-fps", 25,
                "--inspect-bank", "genesis.work_ram_64k:0x488:4", "--inspect-bank", "genesis.work_ram_64k:0x18:4",
                "--inspect-bank", "genesis.work_ram_64k:0x30:4", "--inspect-bank", "genesis.work_ram_64k:0x428:8",
                "--inspect-bank", "genesis.work_ram_64k:0x1c:4"]
        opened = self.capture(images, "open", *args, board=V7, deadline=235000)
        closed = self.capture(images, "closed", *args, "--overlay", "snes.st018_ram_16k:0x1010:01",
                              board=V7, deadline=235000)
        for run, gate in [(opened, 1), (closed, 0)]:
            self.assertEqual(len(run["masters"]), 35)
            self.assertEqual(run["input_accounting"]["delivered"], 1)
            self.assertEqual(len(run["video"]["samples"]), 5)
            packets, ack, flag, z80, dsp, spc = [bytes.fromhex(i["bytes"]) for i in run["inspections"]]
            self.assertEqual(int.from_bytes(z80, "big"), 0x51 + gate)
            self.assertEqual(struct.unpack(">II", dsp), (0x8a * gate, 0x8b * gate))
            self.assertEqual(int.from_bytes(spc, "big"), 0xa5 * gate)
            self.assertGreater(struct.unpack(">5I", packets)[2], 2)
            self.assertEqual(struct.unpack(">5I", packets)[3], gate)
            self.assertEqual(int.from_bytes(ack, "big"), 0x91 + 2 * gate)
            self.assertEqual(int.from_bytes(flag, "big"), gate)
        self.assertNotEqual(opened["video"]["sh4_3d_layer_ppm_sha256"], closed["video"]["sh4_3d_layer_ppm_sha256"])
        self.assertNotEqual(opened["audio"]["mix"]["wav_sha256"], closed["audio"]["mix"]["wav_sha256"])
        # The first and fifth bars both enter on an accented D. The held
        # mailbox must register the second attack even on a very early gate.
        spc = opened["masters"]["snes.cpu_spc700"]
        self.assertEqual(spc["sdsp_kon_events"], 3)  # opening D, gate impact, second D
        self.assertEqual(spc["host_port_writes"], spc["spc_port_writes"])
        # The two additional v6 sources are sequenced exclusively by the 68000.
        for part in ("intellivision.addon_ecs_psg", "atari7800.addon_pokey"):
            self.assertNotEqual(opened["audio"]["stems"][part]["wav_sha256"],
                                closed["audio"]["stems"][part]["wav_sha256"])
