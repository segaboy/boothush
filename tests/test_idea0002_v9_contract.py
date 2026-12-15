"""Check v9 against v8 and run independent ARM60/ST018 shared-memory probes."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from test_idea0002_board import ROOT, run_bh

BOARDS = ROOT / "boards"
V8 = BOARDS / "idea0002-full-v8.lock.json"
V9 = BOARDS / "idea0002-full-v9.lock.json"
DIGEST = "d5a80c6cb4eab69e650188905501c092498ba95d4cb2a6962e397b6f6539925f"
ARM = "3do.cpu_arm60"
WORKER = "snes.addon_st018"
CONTROLS = "board.play_controls"
WINDOWS = (
    ("st018_dram", "3do.dram_2m", 0x02000000, 2 << 20),
    ("st018_vram", "dreamcast.vram_8m", 0x04000000, 8 << 20),
    ("st018_scratch", "dreamcast.main_ram_16m", 0x06000000, 1 << 20),
)

# Original little-endian A32 loops. The control reader publishes a word in
# DRAM. The worker relays it through scratch and VRAM, then acknowledges it
# at DRAM+0x104. Neither master relies on which executes first.
READER = (
    0xe3a00405,  # mov r0, #0x05000000
    0xe5901000,  # ldr r1, [r0]
    0xe3a02000,  # mov r2, #0
    0xe5821100,  # str r1, [r2, #0x100]
    0xef000000,  # yield
    0xeafffff9,  # b start
)
RELAY = (
    0xe3a00402,  # mov r0, #0x02000000
    0xe3a01406,  # mov r1, #0x06000000
    0xe3a02404,  # mov r2, #0x04000000
    0xe5903100,  # ldr r3, [r0, #0x100]
    0xe5813100,  # str r3, [r1, #0x100]
    0xe5914100,  # ldr r4, [r1, #0x100]
    0xe5824100,  # str r4, [r2, #0x100]
    0xe5925100,  # ldr r5, [r2, #0x100]
    0xe5805104,  # str r5, [r0, #0x104]
    0xef000000,  # yield
    0xeafffff7,  # b first load
)


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


class V9ContractTests(unittest.TestCase):
    def test_regeneration_and_abi(self):
        result = subprocess.run(
            [sys.executable, "-B", ROOT / "scripts/generate_idea0002_v9.py",
             "--boothush", os.environ["BOOTHUSH_EXE"], "--check"],
            capture_output=True, text=True, timeout=40,
            creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        rc, out, err = run_bh("--board-validate", V9)
        self.assertEqual(rc, 0, out + err)
        self.assertEqual(json.loads(out)["lock_sha256"], DIGEST)
        prior, board = read_json(V8), read_json(V9)
        self.assertEqual(board["catalog_sha256"], prior["catalog_sha256"])
        self.assertEqual(len(board["instances"]), 254)
        for old, new in zip(prior["instances"], board["instances"]):
            if old["instance_id"] == CONTROLS:
                old.update(revision="v9", fidelity_notes=new["fidelity_notes"])
            self.assertEqual(new, old)
        for key in ("routes", "address_maps"):
            self.assertEqual(board[key][:-3], prior[key])
        abi = dict(prior["guest_abi"], version=9, play_jump_mask=512)
        for spec, window, route in zip(WINDOWS, board["address_maps"][-3:], board["routes"][-3:]):
            name, target, base, size = spec
            abi[name + "_base"] = base
            abi[name + "_size"] = size
            self.assertEqual((window["master_id"], window["target_id"]), (WORKER, target))
            self.assertEqual((window["base"], window["size"], window["target_offset"]), (base, size, 0))
            self.assertEqual((window["allowed_widths"], window["wait_states"]), ([1, 2, 4], 0))
            self.assertEqual((window["read"], window["write"], window["exec"]), (True, True, False))
            self.assertEqual((route["from_id"], route["to_id"], route["width_bits"], route["wait_states"]),
                             (WORKER, target, 32, 0))
        self.assertEqual(board["guest_abi"], abi)
        self.assertEqual(read_json(BOARDS / "idea0002-full-v9.generated.json")["guest_abi"], abi)
        rows = read_json(BOARDS / "idea0002-full-v9.ledger.json")["rows"]
        self.assertEqual(sum(r["evidence_status"] == "registered" for r in rows), 221)
        self.assertEqual(sum(r["evidence_status"] == "unimplemented" for r in rows), 33)

    def boot(self, buttons, worker=RELAY, board=V9, expected=0):
        with tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP")) as tmp:
            root = Path(tmp)
            images = []
            for cpu, bank, sp, words in ((ARM, "3do.dram_2m", 0x1ffff0, READER),
                                         (WORKER, "snes.st018_ram_16k", 0x3ff0, worker)):
                name = cpu + ".bin"
                (root / name).write_bytes(struct.pack(f"<{len(words)}I", *words))
                images.append(dict(target_id=bank, path=name, offset=0, cpu_id=cpu, entry_pc=0, init_sp=sp))
            manifest = root / "images.json"
            manifest.write_text(json.dumps({
                "schema_version": "boothush.guest_images.v1",
                "board_lock_sha256": read_json(board)["lock_sha256"], "images": images,
            }), encoding="utf-8")
            replay = root / "input.json"
            replay.write_text(json.dumps({
                "schema_version": "boothush.input_replay.v1",
                "events": [dict(device_id=CONTROLS, pin="buttons", time_ns=0, value=buttons)],
            }), encoding="utf-8")
            rc, out, err = run_bh("--machine", "custom", "--board", board, "--images", manifest,
                                  "--input", replay, "--ticks", 10000, "--timeout-ms", 5000,
                                  "--inspect-bank", "3do.dram_2m:0x100:8",
                                  "--inspect-bank", "dreamcast.vram_8m:0x100:4",
                                  "--inspect-bank", "dreamcast.main_ram_16m:0x100:4")
            self.assertEqual(rc, expected, (out + err)[:800])
            return json.loads(out)

    def test_jump_relay_and_repeatability(self):
        for buttons in (513, 1023):
            result = self.boot(buttons)
            self.assertEqual(result["status"], "tick_limit")
            self.assertEqual(set(result["masters"]), {ARM, WORKER})
            self.assertGreater(result["input_accounting"]["controls_reads"], 0)
            self.assertEqual(result["input_accounting"]["delivered"], 1)
            word = struct.pack("<I", buttons).hex()
            self.assertEqual([r["bytes"] for r in result["inspections"]], [word * 2, word, word])
            repeat = self.boot(buttons)
            for key in ("masters", "inspections", "input_accounting"):
                self.assertEqual(result[key], repeat[key])

    def test_jump_is_versioned(self):
        for board, limit in ((V8, 511), (V9, 1023)):
            result = self.boot(limit + 1, board=board, expected=2)
            self.assertEqual(result["error_code"], "input_load_error")
            self.assertIn(f"0..{limit}", result["error"])

    def test_worker_reads_and_writes_last_word_and_byte(self):
        for name, _, base, size in WINDOWS:
            with self.subTest(window=name):
                # The ARMv3 guest uses byte and word transfers. Change the
                # high byte and publish both readbacks at DRAM+0x104.
                probe = (
                    0xe59f0024,  # ldr r0, [pc,#36]
                    0xe3a01055,  # mov r1, #0x55
                    0xe5801000,  # str r1, [r0]
                    0xe3a010a7,  # mov r1, #0xa7
                    0xe5c01003,  # strb r1, [r0,#3]
                    0xe5d02003,  # ldrb r2, [r0,#3]
                    0xe5903000,  # ldr r3, [r0]
                    0xe3a04402,  # mov r4, #0x02000000
                    0xe5843104,  # str r3, [r4,#0x104]
                    0xe5c42105,  # strb r2, [r4,#0x105]
                    0xeafffffe,  # b .
                    base + size - 4,
                )
                result = self.boot(0, worker=probe)
                self.assertEqual(result["status"], "tick_limit")
                self.assertEqual(result["inspections"][0]["bytes"], "0000000055a700a7")

    def test_first_word_past_each_worker_window_faults(self):
        for name, _, base, size in WINDOWS:
            with self.subTest(window=name):
                # ldr r0, [pc,#8] / mov r1,#0x55 / str r1,[r0] / b . / address
                probe = (0xe59f0008, 0xe3a01055, 0xe5801000, 0xeafffffe, base + size)
                result = self.boot(0, worker=probe, expected=1)
                self.assertEqual(result["status"], "bus_fault")
                self.assertEqual(result["fault"]["code"], "unmapped_bus_write")
                self.assertEqual(result["fault"]["address"], base + size)
