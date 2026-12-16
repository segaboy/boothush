"""Composition rules, portability, and booting an alternate 68000 socket."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
sys.path.insert(0, str(ROOT / "examples"))
from boothush import BootHush, BoardError
from machine_guests import m68k_reply

CPU = "atari7800.cpu_6502c"
RAM = "dreamcast.main_ram_16m"
BASE = ROOT / "boards" / "idea0002-full-v17.lock.json"
DIRECT = dict(cpu=CPU, target=RAM, base=0, size=4096, access="rwx")


class Validation(unittest.TestCase):
    def setUp(self):
        self.api = BootHush(os.environ["BOOTHUSH_EXE"])
        temp = tempfile.TemporaryDirectory(dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.board = self.root / "test.bhm"
        self.template = dict(schema_version="boothush.machine.v1", base=str(BASE),
                             hardware=[CPU, RAM], boot_cpu=CPU)

    def validate(self, **changes):
        self.board.write_text(json.dumps({**self.template, **changes}), encoding="utf-8")
        return self.api.validate(self.board)

    def test_console_identity_is_metadata_only(self):
        console = dict(id="org.example.starboard", name="Starboard")
        for full in (False, True):
            with self.subTest(full=full):
                if full:
                    self.template.pop("boot_cpu")
                    self.template["hardware"] = "all"
                original = self.validate()
                self.assertNotIn("console", original["summary"])
                named = self.validate(console=console)
                self.assertEqual(named["summary"]["console"], console)
                self.assertEqual(named["lock_sha256"], original["lock_sha256"])
                if full:
                    self.assertEqual(named["lock_sha256"], json.loads(BASE.read_bytes())["lock_sha256"])
                lock = self.root / ("all.json" if full else "subset.json")
                self.api.resolve(self.board, lock)
                self.assertNotIn("console", json.loads(lock.read_bytes()))
                self.assertEqual(self.api.validate(lock)["lock_sha256"], original["lock_sha256"])

    def test_console_unicode(self):
        # Exercise JSON surrogate escapes and the equivalent raw UTF-8.
        console = dict(id="7-a_b." + "x" * 122, name="\u2605" + "\U0001f3ae" * 127)
        escaped = self.validate(console=console)
        self.assertEqual(escaped["summary"]["console"], console)
        self.board.write_text(json.dumps(dict(self.template, console=console), ensure_ascii=False),
                              encoding="utf-8")
        self.assertEqual(self.api.validate(self.board)["summary"]["console"], console)
        for invalid in ("\ud800", "\udc00", "\ud800\u2605", "\ud800\ud800"):
            with self.subTest(invalid=repr(invalid)), self.assertRaises(BoardError):
                self.validate(console=dict(console, name=invalid))

    def test_invalid_console(self):
        console = dict(id="starboard", name="Starboard")
        for obj in (None, False, [], {}, dict(id="a"), dict(name="A"), dict(console, extra=True)):
            with self.subTest(obj=obj), self.assertRaises(BoardError):
                self.validate(console=obj)
        for value in ("", 4, "ABC", "a..b", ".a", "a.", "-a", "_a", "a/b", "a\n", "a" * 129):
            with self.subTest(id=value), self.assertRaises(BoardError):
                self.validate(console=dict(console, id=value))
        for value in ("", False, " ", "\u00a0\u2007\u3000", "\nA", "A\x7f", "A\x85", "\u2605" * 129):
            with self.subTest(name=value), self.assertRaises(BoardError):
                self.validate(console=dict(console, name=value))
        content = json.dumps(dict(self.template, console=console)).encode()
        for bad in (b"\x80", b"\xc0\xa0", b"\xe0\x80\xaf", b"\xed\xa0\x80", b"\xf4\x90\x80\x80", b"\xf0"):
            self.board.write_bytes(content.replace(b"Starboard", bad))
            with self.subTest(raw=bad), self.assertRaises(BoardError):
                self.api.validate(self.board)

    def test_invalid_requests(self):
        for request in [
            dict(mystery=True), dict(board_id="../escape"), dict(hardware=[]),
            dict(hardware=[CPU, CPU]), dict(hardware=["unknown"]), dict(donors=["unknown"]),
            dict(donors=["nes"], hardware="all"), dict(hardware=[CPU] * 1025),
            dict(boot_cpu=RAM), dict(boot_cpu=None), dict(wiring="raw"), dict(wiring="explicit"),
            dict(base_sha256="0" * 64), dict(base="test.bhm"), dict(hardware=[CPU, "nes.cpu_2a03"], boot_cpu=""),
        ]:
            with self.subTest(request=str(request)[:100]), self.assertRaises(BoardError):
                self.validate(**request)
        for n in (0, True, -1, 1 << 28, "512"):
            with self.subTest(size=n), self.assertRaises(BoardError):
                self.validate(memory=[dict(id=RAM, bytes=n)])
        with self.assertRaises(BoardError):
            self.validate(memory=[dict(id=RAM, bytes=4096)] * 2)

    def test_window_errors(self):
        for change in [dict(selector=65535), dict(size=0), dict(widths=[3]), dict(widths=[1, 1]),
                       dict(widths=[]), dict(wait=65536), dict(offset=-1), dict(access="rxw"),
                       dict(offset=16777216), dict(size=65537), dict(target="missing"), dict(cpu=RAM),
                       dict(unknown=0), dict(base=False), dict(size=4095, selector=32768)]:
            with self.subTest(change=change), self.assertRaises(BoardError):
                self.validate(wiring="explicit", windows=[{**DIRECT, **change}])
        with self.assertRaises(BoardError) as cm:
            self.validate(windows=[DIRECT, dict(DIRECT, base=0x200)])
        self.assertEqual(cm.exception.report["error_code"], "address_overlap")
        fm = "genesis.fm_ym2612"
        with self.assertRaises(BoardError):
            self.validate(hardware=[CPU, RAM, fm], windows=[dict(cpu=CPU, target=fm, base=16384,
                                                                 size=4, offset=2, access="w")])

    def test_explicit_windows_and_order_independent_selection(self):
        pages = dict(cpu=CPU, target=RAM, base=0x4000, size=8192,
                     selector=0x2000, wait=5, widths=[1], offset=8192)
        options = dict(wiring="explicit", windows=[DIRECT, pages],
                       memory=[dict(id=RAM, bytes=32768)])
        a = self.validate(**options)
        b = self.validate(hardware=[RAM, CPU], **options)
        self.assertEqual(a["lock_sha256"], b["lock_sha256"])
        maps = b["summary"]["address_maps"]
        self.assertEqual(len(maps), 3)
        self.assertEqual(maps[-1]["bank_count"], 3)
        self.assertEqual(maps[-1]["wait_states"], 5)
        self.assertEqual(maps[-1]["via_id"], maps[-2]["target_id"])
        self.assertEqual(maps[-2]["base"], 0x2000)
        lock = self.root / "frozen.json"
        self.api.resolve(self.board, lock)
        self.assertEqual(self.api.validate(lock)["lock_sha256"], a["lock_sha256"])
        with self.assertRaises(BoardError):
            self.api.resolve(self.board, lock)
        self.assertEqual(self.api.validate(lock)["lock_sha256"], a["lock_sha256"])

    def test_transplant_and_expansion(self):
        snes = "snes.cpu_5a22"
        s = self.validate(hardware=[snes, RAM], boot_cpu=snes)["summary"]
        self.assertFalse(any(w["target_id"] == "snes.wram_128k" for w in s["address_maps"]))
        self.assertTrue(any(w["target_id"] == RAM and w["exec"] for w in s["address_maps"]))
        s = self.validate(memory=[dict(id=RAM, bytes=128 << 20)])["summary"]
        self.assertEqual(s["address_maps"][-1]["bank_count"], 8192)
        s = self.validate(hardware=[CPU, "saturn.work_ram_low_1m"])["summary"]
        self.assertEqual(s["address_maps"][-1]["bank_count"], 64)

    def test_new_inventory_without_changing_format(self):
        # A new RAM donor with a previously unseen ID uses an existing backend.
        # This is a data extension, without claiming new hardware fidelity.
        base = json.loads(BASE.read_bytes())
        del base["lock_sha256"]
        ram = next(i for i in base["instances"] if i["instance_id"] == RAM)
        extra = "fixture.sram"
        base["instances"].append(dict(ram, instance_id=extra, donor_id="fixture"))
        base["donors"].append(dict(donor_id="fixture", name="Synthetic test bank"))
        base["lock_sha256"] = hashlib.sha256(json.dumps(
            base, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode()).hexdigest()
        other = self.root / "extended.json"
        other.write_text(json.dumps(base), encoding="utf-8")
        self.assertIn(extra, {i["instance_id"] for i in self.api.catalog(other)["instances"]})
        s = self.validate(base=other.name, hardware=[CPU], donors=["fixture"])["summary"]
        self.assertIn(extra, s["supported_instance_ids"])
        self.assertEqual(s["address_maps"][0]["target_id"], extra)
        self.assertNotIn(extra, self.validate(hardware="all", boot_cpu="genesis.cpu_m68000")["summary"]["supported_instance_ids"])

    def test_non_genesis_boot_68000(self):
        cpu, ram = "neogeo.cpu_m68000", "neogeo.work_ram_64k"
        self.validate(boot_cpu=cpu, hardware=[cpu, "genesis.cpu_m68000"])
        payload = self.root / "68000.bin"
        payload.write_bytes(m68k_reply(0).ljust(0x400, b"\x00") + b"A")
        images = self.root / "images.json"
        self.api.write_images(images, self.board, [dict(cpu_id=cpu, target_id=ram, path=payload)])
        result = self.api.run(self.board, images, ticks=100, inspect=[(ram, 0x400, 2)])
        self.assertEqual(result["inspections"][0]["bytes"], "4142")
        self.assertEqual(set(result["masters"]), {cpu})


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        os.environ["BOOTHUSH_EXE"] = str(Path(sys.argv.pop(1)).resolve())
    unittest.main()
