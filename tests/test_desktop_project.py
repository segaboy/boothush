"""Project discovery and checkout validation with synthetic files only."""
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from sdk import project


def marker(**changes):
    doc = dict(schema_version="boothush.project.v1", game_id="game.signal", title="Signal Garden",
               version="0.1.0", requires_original_media=False,
               machine=dict(kind="bhm", path="board/machine.bhm"), build="tools/game.py")
    return dict(doc, **changes)


def encode(data):
    return json.dumps(data).encode("utf-8")


class MarkerTests(unittest.TestCase):
    def test_discovery_and_schema_agree_on_required_fields(self):
        schema = json.loads((ROOT / "docs/project.schema.json").read_text("utf-8"))
        self.assertEqual(schema["properties"]["schema_version"]["const"], project.FORMAT)
        self.assertEqual(schema["$defs"]["lock"]["properties"]["schema_version"]["const"], project.LOCK_FORMAT)
        self.assertEqual(set(schema["required"]), set(marker()))
        for key in schema["required"]:
            doc = marker()
            del doc[key]
            with self.subTest(missing=key), self.assertRaises(ValueError):
                project.parse_marker(encode(doc))
        doc = marker(players={"min": 1}, title="Signal café", requires_original_media=True)
        self.assertEqual(project.parse_marker(encode(doc)), doc)

    def test_malformed_duplicate_or_oversized_marker(self):
        raw = encode(marker())
        padded = raw.ljust(65536)
        self.assertEqual(project.parse_marker(padded), marker())
        for data in (padded + b" ", b"\xff", b"{", b"[]", b"null", b"[" * 2000,
                     raw[:-1] + b', "settings":{"x":1,"x":2}}',
                     raw[:-1] + b', "x":1e999}', raw[:-1] + b', "x":"\\ud800"}'):
            with self.assertRaises(ValueError):
                project.parse_marker(data)

    def test_invalid_metadata(self):
        for field, values in dict(schema_version=["boothush.project.v2", True],
                                  game_id=[42, "MyGame", "a..b", "game."],
                                  title=[" ", ["t"], "a\nb", "a" * 129],
                                  version=["1.0", "2.01.0", 1, "1.2.3-dev"],
                                  requires_original_media=[0, "no", None],
                                  machine=[[], {}, dict(kind="auto", path="test"),
                                           dict(kind="bhm", path="src/run.py")]).items():
            for value in values:
                with self.subTest(field=field, value=value), self.assertRaises(ValueError):
                    project.parse_marker(encode(marker(**{field: value})))

    def test_unsafe_paths(self):
        for path in ("", [], None, "/a", "../a", "a/../b", "./a", "a//b", "x\\y", "C:s",
                     "AUX.txt", "data:/a", "abc./b", ".GiT/config", "git~1/config", "a/nul "):
            for doc in (marker(build=path), marker(machine=dict(kind="generator", path=path))):
                with self.subTest(path=path), self.assertRaises(ValueError):
                    project.parse_marker(encode(doc))


class CheckoutTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="BootHush Project ")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.lock = dict(schema_version="boothush.project-lock.v1", game_id="game.signal",
                         minimum_boothush_revision=None)
        self.write("project.lock.json", encode(self.lock))
        self.write("game.json", encode(marker()))
        self.write("tools/game.py", b"raise RuntimeError('never execute me')")
        for name in ("README.md", "AGENTS.md", ".gitignore", "board/machine.bhm"):
            self.write(name, b"fixture")

    def write(self, name, data):
        path = self.root / name
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(data)

    def test_offline_check_and_legacy_references(self):
        self.assertEqual(project.check(self.root), marker())
        self.write("project.lock.json", encode(dict(self.lock, minimum_boothush_revision="a" * 40)))
        for kind, path in [("generator", "tools/game.py"), ("inventory", "project.lock.json")]:
            doc = marker(machine=dict(kind=kind, path=path))
            self.write("game.json", encode(doc))
            self.assertEqual(project.check(self.root), doc)

    def test_invalid_lock(self):
        no_pin = self.lock.copy()
        del no_pin["minimum_boothush_revision"]
        for data in (encode(no_pin), encode(dict(self.lock, minimum_boothush_revision="a" * 7)),
                     encode(dict(self.lock, minimum_boothush_revision="B" * 40)),
                     encode(dict(self.lock, game_id="another")), encode(dict(self.lock, schema_version="old")),
                     encode(self.lock).ljust(65537), encode(self.lock)[:-1] + b', "game_id":"game.signal"}'):
            self.write("project.lock.json", data)
            with self.assertRaises(ValueError):
                project.check(self.root)

    def test_file_spelling_existence_and_type(self):
        for ref in ("Tools/game.py", "tools", "tools/missing.py"):
            self.write("game.json", encode(marker(build=ref)))
            with self.assertRaises(ValueError):
                project.check(self.root)
        self.write("game.json", encode(marker()))
        for name in ("README.md", "AGENTS.md", ".gitignore", "board/machine.bhm"):
            (self.root / name).unlink()
            with self.subTest(name=name), self.assertRaises(ValueError):
                project.check(self.root)
            self.write(name, b"fixture")

    def test_linked_inputs(self):
        if os.name == "nt":
            # Exercise both Windows conditions without requiring link creation rights.
            # Path.lstat does not delegate to Path.stat on every Python runtime.
            path_type = type(self.root)
            original_lstat = path_type.lstat
            original_stat = path_type.stat

            def reparse_directory(path):
                if path == self.root / "tools":
                    return SimpleNamespace(st_mode=stat.S_IFDIR, st_file_attributes=stat.FILE_ATTRIBUTE_REPARSE_POINT)
                return original_lstat(path)

            def hard_link(path, *args, **kwargs):
                if path == self.root / "tools/game.py":
                    return SimpleNamespace(st_mode=stat.S_IFREG, st_nlink=2)
                return original_stat(path, *args, **kwargs)

            with patch.object(path_type, "lstat", reparse_directory):
                with self.assertRaisesRegex(ValueError, "ordinary directory"):
                    project.check(self.root)
            with patch.object(path_type, "stat", hard_link):
                with self.assertRaisesRegex(ValueError, "Hard-linked"):
                    project.check(self.root)
        else:
            os.link(self.root / "game.json", self.root / "alias")
            with self.assertRaises(ValueError):
                project.check(self.root)
            (self.root / "alias").unlink()
            (self.root / "link").symlink_to("tools", target_is_directory=True)
            self.write("game.json", encode(marker(build="link/game.py")))
            with self.assertRaises(ValueError):
                project.check(self.root)

    def test_check_command(self):
        args = [sys.executable, "-B", str(ROOT / "sdk/project.py"), "check", str(self.root)]
        passed = subprocess.run(args, capture_output=True, timeout=15, check=True)
        self.assertEqual(json.loads(passed.stdout)["game_id"], "game.signal")
        (self.root / "project.lock.json").unlink()
        failed = subprocess.run(args, capture_output=True, timeout=15)
        self.assertNotEqual(failed.returncode, 0)
        self.assertIn(b"project.lock.json", failed.stderr)


if __name__ == "__main__":
    unittest.main()
