"""Exercise both native DSP score players with a BootHush Genesis coordinator."""
import json
import os
from pathlib import Path
import tempfile
import unittest

from test_idea0002_board import ROOT, Asm68k, run_bh
from score_dsp import AICA, SCSP, LAST_COMMAND, PORTS, WORKERS, configure_dsp


LOCK = ROOT / "boards" / "idea0002-full-v7.lock.json"


class DspScoreTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_preview_gate_and_independent_note_release(self):
        a = Asm68k()
        a.reset_vectors(0x10fffc, "start")
        a.label("start")
        commands = [(64, 57), (64, 57), (0, 0), (64, 57), (127, 127), (2, 2),
                    (2, 2), (62, 58), (128, 128)]
        for i, (arm, saturn) in enumerate(commands):
            a.move_b_imm_abs(arm, PORTS[AICA])
            a.move_b_imm_abs(saturn, PORTS[SCSP])
            a.move_l_imm_dn(2500, 0)
            a.label(f"hold_{i}")
            a.dbra(0, f"hold_{i}")
            for j, part in enumerate((AICA, SCSP)):
                a.move_b_abs_dn(PORTS[part], 1)
                a.move_b_dn_abs(1, 0x100000 + i * 2 + j)
        a.label("idle")
        a.move_l_imm_dn(54321, 0)
        a.w(0x80fc, 7, text="DIVU.W #7,D0")
        a.bcc("bra", "idle")
        (self.root / "sender.bin").write_bytes(a.link())
        board = json.loads(LOCK.read_text(encoding="utf-8"))
        image = {"schema_version": "boothush.guest_images.v1", "board_lock_sha256": board["lock_sha256"],
                 "images": [{"target_id": "genesis.boot_rom_128k", "path": "sender.bin"}]}
        configure_dsp(image, self.root)
        manifest = self.root / "images.json"
        manifest.write_text(json.dumps(image), encoding="utf-8")

        def play(name, changed=None):
            evidence = self.root / name
            # One byte changes only the initial pitch on the affected worker.
            overlay = {AICA: "dreamcast.audio_ram_2m:0x1100:4b",
                       SCSP: "saturn.sound_ram_512k:0x10e5:dd"}
            args = [] if changed is None else ["--overlay", overlay[changed]]
            rc, out, err = run_bh("--machine", "custom", "--board", LOCK, "--images", manifest,
                                  "--ticks", 500000, "--timeout-ms", 10000, "--evidence", evidence,
                                  "--inspect-bank", "genesis.work_ram_64k:0:18",
                                  "--inspect-bank", f"dreamcast.audio_ram_2m:{LAST_COMMAND}:1",
                                  "--inspect-bank", f"saturn.sound_ram_512k:{LAST_COMMAND}:1", *args)
            self.assertEqual(rc, 0, (err + out)[:1200])
            result = json.loads(out)
            self.assertEqual(result["trace"]["dropped"], 0)
            self.assertEqual([item["bytes"] for item in result["inspections"]],
                             ["0000" * 5 + "8b8a" * 4, "80", "80"])
            rows = [json.loads(line) for line in (evidence / "trace.jsonl").read_text().splitlines()]
            for part, base, bridge, expected in (
                (AICA, 0x801000, "board.bridge_m68k_to_aica",
                 [(0, 0x8160014a + int(changed == AICA))] * 2
                 + [(8, 0x80d00293), (0, 0x81600126), (3, 0), (11, 0)]),
                (SCSP, 0x100000, "board.bridge_m68k_to_sat68k",
                 [(0, 220 + int(changed == SCSP)), (2, 0x80a0)] * 2
                 + [(8, 523), (10, 0x80d0), (0, 233), (2, 0x80a0), (3, 0), (11, 0)]),
            ):
                cpu, ram = WORKERS[part]
                self.assertEqual(result["memory_banks"][ram]["writes"], 4)
                mailbox = result["devices"][bridge]
                self.assertEqual((mailbox["host_writes"], mailbox["dev_writes"]), (len(commands), 1))
                writes = [r for r in rows if r["device"] == part]
                self.assertTrue(all(r["master"] == cpu for r in writes))
                self.assertEqual([(r["address"] - base, r["value"]) for r in writes], expected)
                self.assertGreater(result["audio"]["stems"][part]["peak"], 0)
            return result["audio"], result["artifacts"]["trace_sha256"]

        baseline = play("first")
        self.assertEqual(baseline, play("second"))
        for changed, other in ((AICA, SCSP), (SCSP, AICA)):
            audio, _ = play("altered_" + changed, changed)
            self.assertEqual(audio["stems"][other], baseline[0]["stems"][other])
            self.assertNotEqual(audio["stems"][changed]["wav_sha256"],
                                baseline[0]["stems"][changed]["wav_sha256"])
            self.assertNotEqual(audio["mix"]["wav_sha256"], baseline[0]["mix"]["wav_sha256"])

    def test_replaces_existing_workers_without_losing_bindings(self):
        images = [{"target_id": bank, "cpu_id": cpu, "path": "old.bin",
                   "paired_audio_id": part, "entry_pc": 0, "init_sp": 0x5000}
                  for part, (cpu, bank) in WORKERS.items()]
        original = [dict(i) for i in images]
        configure_dsp({"images": images}, self.root)
        self.assertEqual(len(images), 2)
        for entry, before in zip(images, original):
            self.assertTrue((self.root / entry["path"]).is_file())
            self.assertEqual(dict(entry, path="old.bin"), before)
        with self.assertRaises(FileExistsError):
            configure_dsp({"images": images}, self.root)
