"""Check the SPC700 player's command handling using a 68000 sender and real DSP output."""
import json
import os
from pathlib import Path
import struct
import tempfile
import unittest
import wave

from test_idea0002_board import ROOT, Asm68k, run_bh
from score_spc import PORTS, configure_spc
from undertow import compose

LOCK = ROOT / "boards" / "idea0002-full-v7.lock.json"
DSP = "snes.dsp_sdsp"


class SpcScoreTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        lock = json.loads(LOCK.read_text(encoding="utf-8"))
        self.abi = lock["guest_abi"]
        self.config = {"schema_version": "boothush.guest_images.v1", "board_lock_sha256": lock["lock_sha256"],
                       "images": [{"target_id": "genesis.boot_rom_128k", "path": "main.bin"}]}

    def sender(self, commands):
        a = Asm68k()
        a.reset_vectors(0x10FFFC, "start")
        a.label("start")
        for i, (gate, note) in enumerate(commands):
            a.move_b_imm_abs(gate, 0x300001)
            a.move_b_imm_abs(note, PORTS[DSP])
            a.move_l_imm_dn(4000, 0)
            a.label(f"wait{i}")
            a.dbra(0, f"wait{i}")
            for j, addr in enumerate((0x300001, 0x300003)):
                a.move_b_abs_dn(addr, 1)
                a.move_b_dn_abs(1, 0x100000 + 2 * i + j)
        a.label("idle")
        a.bcc("bra", "idle")
        (self.root / "main.bin").write_bytes(a.link())
        configure_spc(self.config, self.root, self.abi)
        self.manifest = self.root / "images.json"
        self.manifest.write_text(json.dumps(self.config), encoding="utf-8")
        self.count = len(commands)

    def run_guest(self, name):
        out = self.root / name
        rc, stdout, stderr = run_bh("--machine", "custom", "--board", LOCK, "--images", self.manifest,
                                    "--ticks", self.count * 8500, "--timeout-ms", 5000, "--evidence", out,
                                    "--inspect-bank", f"genesis.work_ram_64k:0:{2 * self.count}")
        self.assertEqual(rc, 0, (stdout + stderr)[:900])
        result = json.loads(stdout)
        self.assertFalse(result["audio"]["stems"][DSP]["clocked_by_68000"])
        self.assertFalse(result["audio"]["truncated"])
        with wave.open(str(out / "stem_snes_dsp_sdsp.wav"), "rb") as wav:
            n = wav.getnframes()
            pcm = struct.unpack(f"<{n}h", wav.readframes(n))
        return result, bytes.fromhex(result["inspections"][0]["bytes"]), pcm

    def test_gate_and_level_change_while_the_command_is_held(self):
        # Replace a pre-existing program, keeping the prior file intact.
        old = self.root / "old.aram"
        old.write_bytes(b"previous")
        self.config["images"].append({"target_id": "snes.aram_64k", "path": old.name, "entry_pc": 0x200})
        self.sender([(0, 74), (0, 74), (0, 202), (0, 128), (0, 128), (0, 127),
                     (0x5A, 74), (0x5A, 74), (0x5A, 0), (0x5A, 74), (0x5A, 128)])
        self.assertEqual(old.read_bytes(), b"previous")
        self.assertEqual(len(self.config["images"]), 2)
        result, replies, pcm = self.run_guest("one")
        self.assertEqual(replies[::2], b"\x00" * 6 + b"\xa5" * 5)
        self.assertEqual(replies[1::2], bytes([74, 74, 202, 128, 128, 128, 74, 74, 74, 74, 128]))
        spc = result["masters"]["snes.cpu_spc700"]
        self.assertEqual(spc["spc_port_writes"], 7)  # 4 attacks, 2 releases, 1 gate
        self.assertEqual(spc["sdsp_kon_events"], 5)
        quiet, loud = [max(map(abs, section)) for section in (pcm[35:180], pcm[495:640])]
        self.assertGreater(quiet, 0)
        self.assertAlmostEqual(loud / quiet, 11 / 9, delta=0.04)
        self.assertFalse(any(pcm[800:1300]))  # release and unsupported note
        self.assertTrue(any(pcm[2400:2600]))  # gate tail after music release
        replay, second_replies, second_pcm = self.run_guest("two")
        self.assertEqual((replay["audio"], second_replies, second_pcm), (result["audio"], replies, pcm))

    def test_all_score_pitch_and_gain_combinations(self):
        values = sorted({note | (0x80 if gain == 11 else 0) for _, part, note, _, gain in compose() if part == DSP})
        self.assertTrue(values)
        self.sender([(0, value) for value in values])
        result, replies, pcm = self.run_guest("all")
        self.assertEqual(replies[1::2], bytes(values))
        self.assertEqual(result["devices"][DSP]["kon_events"], len(values))
        self.assertGreater(max(map(abs, pcm)), 0)
