"""Exercise the three v7 Z80 score players via original BootHush 68000 firmware."""
import json
import os
from pathlib import Path
import tempfile
import unittest

from test_idea0002_board import ROOT, Asm68k, run_bh
from score_z80 import (GENESIS_EFFECT, GENESIS_OVERLAY, GENESIS_PORTS, GENESIS_PSG,
                       LAST_COMMAND, SILENCE_OVERLAYS, WORKERS, add_z80_workers, configure_genesis)

LOCK = ROOT / "boards" / "idea0002-full-v7.lock.json"
NEO, POCKET = "neogeo.fm_ym2610", "ngpc.t6w28_psg"


class Z80ScoreTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def make_guest(self):
        # Attack twice with idle between attacks, then release. Duplicates and
        # commands absent from the score must produce no writes or replies.
        a = Asm68k()
        a.reset_vectors(0x10fffc, "start")
        a.label("start")
        before = (53, 76)
        self.commands = (before, before, (0, 0), before, (127, 127), (128, 128))
        ports = (0x4000b0, 0x4000b4)
        for i, pair in enumerate(self.commands):
            for port, command in zip(ports, pair):
                a.move_b_imm_abs(command, port)
            a.move_l_imm_dn(2500, 0)
            a.label(f"hold_{i}")
            a.dbra(0, f"hold_{i}")
            for j, port in enumerate(ports):
                a.move_b_abs_dn(port, 1)
                a.move_b_dn_abs(1, 0x100000 + i * 2 + j)
        a.label("idle")
        a.bcc("bra", "idle")
        (self.root / "sender.bin").write_bytes(a.link())
        board = json.loads(LOCK.read_text(encoding="utf-8"))
        self.assertEqual(board["guest_abi"]["m68k_score_mailboxes"], dict(zip((NEO, POCKET), ports)))
        image = {"schema_version": "boothush.guest_images.v1", "board_lock_sha256": board["lock_sha256"],
                 "images": [{"target_id": "genesis.boot_rom_128k", "path": "sender.bin"}]}
        add_z80_workers(image, self.root)
        self.manifest = self.root / "images.json"
        self.manifest.write_text(json.dumps(image), encoding="utf-8")

    def play(self, name, silence=None):
        evidence = self.root / name
        extra = ["--overlay", SILENCE_OVERLAYS[silence]] if silence else []
        rc, out, err = run_bh("--machine", "custom", "--board", LOCK, "--images", self.manifest,
                              "--ticks", 80000, "--timeout-ms", 5000, "--evidence", evidence,
                              "--inspect-bank", "genesis.work_ram_64k:0:12",
                              "--inspect-bank", f"neogeo.z80_ram_2k:{LAST_COMMAND}:1",
                              "--inspect-bank", f"ngpc.z80_ram_4k:{LAST_COMMAND}:1", *extra)
        self.assertEqual(rc, 0, (err + out)[:1200])
        result = json.loads(out)
        self.assertEqual(result["trace"]["dropped"], 0)
        self.assertEqual([item["bytes"] for item in result["inspections"]],
                         ["354c" * 5 + "8080", "80", "80"])
        rows = [json.loads(line) for line in (evidence / "trace.jsonl").read_text().splitlines()]
        for part, note, attack, release in (
            (NEO, 53, [(0, 175), (1, 0), (2, 0 if silence == NEO else 144), (3, 128)], (3, 0)),
            (POCKET, 76, [(0, 0x82), (0, 9), (0, 0x9f if silence == POCKET else 0x96)], (0, 0x9f)),
        ):
            cpu, ram, _ = WORKERS[part]
            self.assertGreater(result["masters"][cpu]["instructions"], 100)
            self.assertEqual(result["memory_banks"][ram]["writes"], 3)
            bridge = "board.bridge_m68k_to_" + cpu.split(".")[0] + "_z80a"
            mailbox = result["devices"][bridge]
            self.assertEqual((mailbox["host_writes"], mailbox["dev_writes"]), (6, 3))
            # Acknowledgement follows the last write of each packet.
            actual = [(r["device"], r["address"], r["value"]) for r in rows if r["master"] == cpu]
            played = [(part, 0x6000 + reg, value) for reg, value in attack] + [(bridge, 0x5000, note)]
            expected = played * 2 + [(part, 0x6000 + release[0], release[1]), (bridge, 0x5000, 128)]
            self.assertEqual(actual, expected)
            self.assertTrue(all(r["master"] == cpu for r in rows if r["device"] == part))
            self.assertEqual(result["audio"]["stems"][part]["peak"] == 0, part == silence)
        self.assertFalse(result["audio"]["truncated"])
        self.assertEqual(result["audio"]["mix"]["overrange_samples"], 0)
        return result["audio"], result["artifacts"]["trace_sha256"]

    def test_two_z80_players_replay_and_volume_overlays(self):
        self.make_guest()
        reference = self.play("baseline")
        self.assertEqual(self.play("repeat"), reference)
        for changed, other in ((NEO, POCKET), (POCKET, NEO)):
            muted, _ = self.play("changed_" + changed, changed)
            self.assertEqual(muted["stems"][other], reference[0]["stems"][other])
            self.assertNotEqual(muted["mix"]["wav_sha256"], reference[0]["mix"]["wav_sha256"])

    def test_keep_existing_clock_owners_and_protect_programs(self):
        manifest = {"images": [{"paired_audio_id": NEO}]}
        add_z80_workers(manifest, self.root)
        self.assertNotIn("paired_audio_id", manifest["images"][1])
        self.assertEqual(manifest["images"][2]["paired_audio_id"], POCKET)
        with self.assertRaises(FileExistsError):
            add_z80_workers(manifest, self.root)

    def test_genesis_effects_release_without_masking_ack_or_score(self):
        port = GENESIS_PORTS[GENESIS_PSG]
        board = json.loads(LOCK.read_text(encoding="utf-8"))
        self.assertEqual(port, board["guest_abi"]["m68k_z80_mbox_addr"])
        a = Asm68k()
        a.reset_vectors(0x10fffc, "start")
        a.label("start")
        for i, command in enumerate((1, 76, 76, 128, 2, 76, 128)):
            a.move_b_imm_abs(command, port)
            a.move_l_imm_dn(2500, 0)
            a.label(f"hold_{i}")
            a.dbra(0, f"hold_{i}")
            a.move_b_abs_dn(port, 1)
            a.move_b_dn_abs(1, 0x100000 + i)
        a.label("idle")
        a.bcc("bra", "idle")
        (self.root / "sender.bin").write_bytes(a.link())
        image = {"schema_version": "boothush.guest_images.v1", "board_lock_sha256": board["lock_sha256"],
                 "images": [{"target_id": "genesis.boot_rom_128k", "path": "sender.bin"}]}
        configure_genesis(image, self.root)
        manifest = self.root / "images.json"
        manifest.write_text(json.dumps(image), encoding="utf-8")
        mixes = []
        for run, extra in (("normal", []), ("quieter", ["--overlay", GENESIS_OVERLAY])):
            evidence = self.root / run
            rc, out, err = run_bh("--machine", "custom", "--board", LOCK, "--images", manifest,
                                  "--ticks", 300000, "--timeout-ms", 5000, "--evidence", evidence,
                                  "--inspect-bank", "genesis.work_ram_64k:0:7",
                                  "--inspect-bank", f"genesis.z80_sram_8k:{GENESIS_EFFECT}:1",
                                  "--inspect-bank", f"genesis.z80_sram_8k:{LAST_COMMAND}:1", *extra)
            self.assertEqual(rc, 0, (err + out)[:1200])
            result = json.loads(out)
            self.assertEqual(result["trace"]["dropped"], 0)
            self.assertEqual([item["bytes"] for item in result["inspections"]],
                             ["51515151525252", "02", "80"])
            self.assertEqual(result["devices"]["board.bridge_m68k_to_z80"]["dev_writes"], 2)
            self.assertEqual(result["devices"]["genesis.fm_ym2612"]["reg_writes"], 0)
            rows = [json.loads(line) for line in (evidence / "trace.jsonl").read_text().splitlines()]
            psg = [r for r in rows if r["device"] == GENESIS_PSG]
            self.assertTrue(all(r["master"] == "genesis.cpu_z80a" and r["address"] == 0x7f11 for r in psg))
            # Ch0 note 76 at level 6 is followed by a release. Effects use
            # other channels and must end even when the command stays latched.
            tone = [0x8a, 0x0a, 0x9f if extra else 0x99, 0x9f]
            self.assertEqual([r["value"] for r in psg],
                             [0xa8, 0x1a, 0xb8, 0xdf, 0xff] + tone +
                             [0xa0, 0x0e, 0xb3, 0xc2, 0x0b, 0xd4, 0xe5, 0xf9] + tone +
                             [0xbf, 0xdf, 0xff])
            mixes.append(result["audio"]["mix"]["wav_sha256"])
        self.assertNotEqual(*mixes)
        # Reconfigure the Sluice driver without overwriting the old file.
        alt = self.root / "replacement"
        alt.mkdir()
        old = alt / "legacy.bin"
        old.write_bytes(b"legacy")
        original = {"images": [{"target_id": "genesis.z80_sram_8k", "path": old.name, "entry_pc": 0}]}
        configure_genesis(original, alt)
        self.assertEqual(original["images"], image["images"][1:])
        self.assertEqual(old.read_bytes(), b"legacy")
