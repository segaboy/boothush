"""Keep changes and aggregate only repeated reads, across interleaved CPUs."""
import json
import os
from pathlib import Path
import tempfile
import unittest

from test_idea0002_board import Asm6502, Asm68k, ROOT, run_bh


class PollTraceTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.board = ROOT / "boards/idea0002-full-v1.lock.json"
        self.lock = json.loads(self.board.read_bytes())["lock_sha256"]
        self.inputs = self.root / "joystick.json"
        self.inputs.write_text(json.dumps({"events": [
            {"time_ns": time, "device_id": "atari2600.riot_6532", "pin": "swcha", "value": value}
            for time, value in [(50000, 0xef), (100000, 0xff), (200000, 0xef)]
        ]}))

    def build(self, alternate=False, dual=True):
        cpu = Asm6502(0x1000, 0x1000)
        cpu.label("read")
        cpu.lda_abs(0x0280)
        if alternate:
            cpu.lda_abs(0x0280)  # same address and value, different PC
        cpu.jmp("read")
        (self.root / "poll.bin").write_bytes(cpu.link("read"))
        images = [{"target_id": "atari2600.boot_rom_4k", "path": "poll.bin"}]
        if dual:
            g = Asm68k()
            g.reset_vectors(0x10fffc, "repeat")
            g.label("repeat")
            g.move_b_abs_dn(0x300001, 0)
            g.move_b_imm_abs(0x42, 0x300003)  # even identical writes must survive
            g.bcc("bra", "repeat")
            (self.root / "bridge.bin").write_bytes(g.link())
            images.append({"target_id": "genesis.boot_rom_128k", "path": "bridge.bin"})
        (self.root / "guest.json").write_text(json.dumps({"board_lock_sha256": self.lock, "images": images}))

    def capture(self, name, compact=True, ticks=1500):
        folder = self.root / name
        rc, stdout, stderr = run_bh("--machine", "custom", "--board", self.board,
                                    "--images", self.root / "guest.json", "--input", self.inputs,
                                    "--ticks", ticks, "--timeout-ms", 15000, "--evidence", folder,
                                    *(["--coalesce-polls"] if compact else []))
        self.assertEqual(rc, 0, (stdout + stderr)[:500])
        result = json.loads(stdout)
        meta = result["trace"]
        events = [json.loads(s) for s in (folder / "trace.jsonl").read_text().splitlines()]
        self.assertEqual(meta["retained"], len(events))
        if compact:
            self.assertEqual(meta["mode"], "coalesce_polls_v1")
            self.assertEqual(meta["coalesced"], sum(e.get("repetitions", 0) for e in events))
            self.assertEqual(meta["observed"], len(events) + meta["coalesced"] + meta["dropped"])
        else:
            self.assertEqual(set(meta), {"retained", "dropped"})
            self.assertTrue(all("first_event" not in e for e in events))
        return result, events

    def test_interleaved_polls_changes_and_writes(self):
        self.build()
        raw, reference = self.capture("raw", False)
        result, events = self.capture("changes")
        self.assertEqual(self.capture("replay"), (result, events))
        for key in set(raw) - {"trace", "artifacts"}:
            self.assertEqual(raw[key], result[key], key)
        self.assertEqual(result["trace"]["observed"], len(reference))
        self.assertEqual(result["trace"]["dropped"], 0)
        self.assertEqual([e["value"] for e in events if e["op"] == "read_io"], [255, 239, 255, 239])
        self.assertEqual(len([e for e in events if e["op"] == "spc_port_read"]), 1)
        self.assertGreater(len([e for e in events if e["op"] == "spc_port_write"]), 1)
        expected, last = [], {}
        for row in reference:
            event = dict(row)
            event["first_event"] = event.pop("id")
            if event["op"] in ("read_io", "spc_port_read"):
                previous = last.get(event["op"])
                if previous and previous["value"] == event["value"]:
                    previous["last_time_ns"] = event["time_ns"]
                    previous["last_event"] = event["first_event"]
                    previous["repetitions"] = previous.get("repetitions", 0) + 1
                    continue
                last[event["op"]] = event
            event["id"] = len(expected) + 1
            expected.append(event)
        self.assertEqual(expected, events)

    def test_trace_limit_and_pc_changes(self):
        self.build(dual=False)
        grouped, events = self.capture("long", ticks=144000)
        self.assertEqual(len([e for e in events if e["op"] == "read_io"]), 4)
        # Three scheduled input deliveries remain distinct trace records.
        self.assertEqual(grouped["trace"]["observed"], 72003)
        self.assertEqual(grouped["trace"]["dropped"], 0)
        self.build(alternate=True, dual=False)
        full, _ = self.capture("full", ticks=108000)
        self.assertEqual(full["trace"]["retained"], 65536)
        self.assertEqual(full["trace"]["coalesced"], 0)
        self.assertEqual(full["trace"]["dropped"], 72003 - 65536)
