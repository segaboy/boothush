"""Use trusted local fixtures and deliberately invalid copies. No live player."""
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BootHush, BoardError


def encode(obj):
    return json.dumps(obj).encode("utf-8")


class ValidationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.bh = BootHush(os.environ["BOOTHUSH_EXE"])
        temp = tempfile.TemporaryDirectory(prefix="bhc source ", dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        cls.addClassCleanup(temp.cleanup)
        cls.source = root = Path(temp.name)
        cls.design = root / "game.bhm"
        cls.images = root / "images.json"
        cls.archive = root / "pass.bhc"
        cls.base = ROOT / "boards/idea0002-full-v17.lock.json"
        cpu, ram = "atari7800.cpu_6502c", "dreamcast.main_ram_16m"
        cls.bh.write_machine(cls.design, cls.base, [cpu, ram])
        guest = root / "code" / "program.bin"
        guest.parent.mkdir()
        guest.write_bytes(bytes.fromhex("a9 5a 8d 21 03 4c 05 02"))
        cls.bh.write_images(cls.images, cls.design, [
            dict(path=guest, target_id=ram, cpu_id=cpu, offset=512, entry_pc=512)])
        cls.metadata = dict(game_id="org.example.check", title="Check", version="1.0.0", build=1)
        cls.info = cls.bh.pack_cartridge(cls.archive, cls.design, cls.images, **cls.metadata)
        with ZipFile(cls.archive) as z:
            cls.files = {name: z.read(name) for name in z.namelist()}

    def setUp(self):
        temp = tempfile.TemporaryDirectory(dir=self.source)
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.path = self.root / "trial.bhc"

    def repack(self, changes, rehash=True):
        files = {**self.files, **changes}
        if rehash:
            manifest = json.loads(files["cartridge.json"])
            manifest["sha256"] = {k: sha256(v).hexdigest() for k, v in files.items()
                                  if k != "cartridge.json"}
            files["cartridge.json"] = encode(manifest)
        with ZipFile(self.path, "w", compression=ZIP_DEFLATED) as z:
            for name, data in files.items():
                z.writestr(name, data)

    def test_cli_build_verify_and_run_from_outside_the_checkout(self):
        game = self.root / "game.json"
        game.write_bytes(encode(self.metadata))
        cli = [sys.executable, "-B", ROOT / "sdk/cartridge.py", "--boothush", self.bh.executable]

        def invoke(*args):
            return json.loads(subprocess.check_output([*cli, *args], cwd=self.root, timeout=30))

        built = invoke("pack", self.path, "--game", game, "--build", "1",
                       "--machine", self.design, "--images", self.images,
                       "--expect-lock", self.info["lock_sha256"])
        self.assertEqual(built, self.info)
        self.assertEqual(invoke("verify", self.path), built)
        run = invoke("run", self.path, "--ticks", "100",
                     "--inspect-bank", "dreamcast.main_ram_16m:0x321:1")
        self.assertEqual(run["inspections"][0]["bytes"], "5a")

    def test_frozen_launch_does_not_recompute_the_editable_machine(self):
        self.repack({})
        with patch.object(self.bh, "catalog", side_effect=AssertionError("unexpected catalog lookup")):
            run = self.bh.run_cartridge(self.path, ticks=100)
        self.assertEqual(run["lock_sha256"], self.info["lock_sha256"])

    def test_integrity_and_inventory(self):
        for change, rehash in [({"game/code/program.bin": b"changed"}, False),
                               ({"unlisted.txt": b"no"}, False),
                               ({"start.cmd": b""}, True),
                               ({"game/images.json": b'{"images":[],"images":[]}'}, True)]:
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.repack(change, rehash)
                self.bh.verify_cartridge(self.path)

    def test_invalid_metadata_and_capabilities(self):
        for key, value in (("build", True), ("channel", "stable"), ("version", "1.0"),
                           ("game_id", "../other"), ("title", ""), ("lock", "board/base.lock.json"),
                           ("schema_version", "boothush.cartridge.v2"), ("console", {"name": "No ID"}),
                           ("requires", [*self.info["manifest"]["requires"], "future:unsupported"])):
            with self.subTest(key=key), self.assertRaises(ValueError):
                changed = {**self.info["manifest"], key: value}
                self.repack({"cartridge.json": encode(changed)})
                self.bh.verify_cartridge(self.path)

    def test_no_nested_host_references_even_with_matching_member_hashes(self):
        for name, field, value in [
                ("board/machine.bhm", "base", "../external.json"),
                ("board/base.lock.json", "schema_version", "boothush.machine.v1"),
                ("board/board.lock.json", "schema_version", "boothush.machine.v1"),
                ("game/images.json", "path", "../../outside.bin"),
                ("game/images.json", "path", "C:\\other.bin"),
                ("game/images.json", "path", "code/program.bin\x00.txt"),
                ("game/images.json", "path", "code/missing.bin"),
                ("game/images.json", "board_lock_sha256", "0" * 64)]:
            with self.subTest(field=field, value=value):
                doc = json.loads(self.files[name])
                (doc["images"][0] if field == "path" else doc)[field] = value
                self.repack({name: encode(doc)})
                with patch.object(self.bh, "_call", side_effect=AssertionError("native call too early")):
                    with self.assertRaises(ValueError):
                        self.bh.verify_cartridge(self.path)

    def test_reset_rejects_out_of_range_image_without_starting_a_guest(self):
        images = json.loads(self.files["game/images.json"])
        images["images"][0]["offset"] = 16 * 1024 * 1024 - 1
        self.repack({"game/images.json": encode(images)})
        with patch.object(self.bh, "run", side_effect=AssertionError("unexpected guest run")):
            with self.assertRaisesRegex(ValueError, "guest load failed"):
                self.bh.verify_cartridge(self.path)

    def test_rehashed_machine_change_does_not_match_the_shipped_lock(self):
        machine = json.loads(self.files["board/machine.bhm"])
        machine["board_id"] = "different"
        self.repack({"board/machine.bhm": encode(machine)})
        with self.assertRaisesRegex(ValueError, "differs from the resolved board"):
            self.bh.verify_cartridge(self.path)

    def test_failed_pack_is_not_published_and_previous_build_is_preserved(self):
        before = self.archive.read_bytes()
        with self.assertRaises(FileExistsError):
            self.bh.pack_cartridge(self.archive, self.design, self.images, **self.metadata)
        for options in [dict(expected_lock_sha256="0"*64), dict(requires=["device:unknown"]),
                        dict(extras={"console/icon.png": self.design}),
                        dict(extras={"../test.json": self.design})]:
            with self.subTest(options=options), self.assertRaises((ValueError, BoardError)):
                self.bh.pack_cartridge(self.path, self.design, self.images, **self.metadata, **options)
            self.assertFalse(self.path.exists())
        self.assertEqual(self.archive.read_bytes(), before)

    def test_named_machine_flows_to_release_without_changing_the_lock(self):
        original = self.design.read_bytes()
        doc = json.loads(original)
        identity = dict(id="org.example.sunset", name="Sunset \u2600")
        doc.update(console=identity, base="unavailable-on-new-computer.json")
        machine = self.root / "download.bhm"
        machine.write_bytes(encode(doc))
        info = self.bh.pack_cartridge(self.path, machine, self.images, base=self.base,
                                      channel="release", **self.metadata)
        self.assertEqual(info["manifest"]["console"], identity)
        self.assertEqual(info["manifest"]["channel"], "release")
        self.assertEqual(info["lock_sha256"], self.info["lock_sha256"])
        self.assertEqual(machine.read_bytes(), encode(doc))
        with self.assertRaisesRegex(ValueError, "conflicts"):
            self.bh.pack_cartridge(self.root / "other.bhc", machine, self.images, base=self.base,
                                   console=dict(id="org.example.other", name="Other"), **self.metadata)


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        os.environ["BOOTHUSH_EXE"] = sys.argv.pop(1)
    unittest.main()
