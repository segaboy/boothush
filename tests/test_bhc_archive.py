"""Container tests, independent of the guest runtime and any external assets."""

import hashlib
import io
import os
from pathlib import Path
import stat
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import warnings
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "sdk"))
import _bhc_archive as bhc


class ArchiveTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="bhc archive ", dir=os.environ.get("BOOTHUSH_TEST_TMP"))
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.archive = self.root / "game.bhc"
        self.dest = self.root / "install"
        self.dest.mkdir()

    def create(self, names, payload=b"payload", method=zipfile.ZIP_STORED):
        with warnings.catch_warnings(), zipfile.ZipFile(self.archive, "w", compression=method) as z:
            warnings.simplefilter("ignore", UserWarning)
            for name in names:
                z.writestr(name, payload)

    def reject(self):
        with self.assertRaises(ValueError):
            bhc.extract_archive(self.archive, self.dest)

    def test_reproducible_mixed_sources_and_immutable_destination(self):
        data = self.root / "input.bin"
        data.write_bytes(b"guest")
        name = "game/\u6e38\u620f.bin"
        bhc.write_archive(self.archive, {name: data, "cartridge.json": b"{}", "art/icon.png": b""})
        second = self.root / "again.bhc"
        bhc.write_archive(second, {"art/icon.png": b"", "cartridge.json": b"{}", name: b"guest"})
        self.assertEqual(self.archive.read_bytes(), second.read_bytes())
        with self.assertRaises(FileExistsError):
            bhc.write_archive(self.archive, {"cartridge.json": b"new"})
        self.assertEqual(self.archive.read_bytes(), second.read_bytes())
        with zipfile.ZipFile(self.archive) as z:
            self.assertEqual(z.namelist(), ["cartridge.json", "art/icon.png", name])
            for info in z.infolist():
                self.assertEqual(info.create_system, 3)
                self.assertEqual(info.date_time, (2000, 1, 1, 0, 0, 0))
                self.assertEqual(info.external_attr >> 16, stat.S_IFREG | 0o644)
                self.assertEqual(info.compress_type, zipfile.ZIP_STORED)
        bhc.extract_archive(self.archive, self.dest)
        self.assertEqual((self.dest / name).read_bytes(), b"guest")
        self.assertEqual((self.dest / "art/icon.png").read_bytes(), b"")

    def test_zip64_and_deflate(self):
        with patch.object(zipfile, "ZIP64_LIMIT", 128):
            bhc.write_archive(self.archive, {"large.bin": b"z" * 500})
        self.assertIn(b"PK\x06\x06", self.archive.read_bytes())
        bhc.extract_archive(self.archive, self.dest)
        self.assertEqual((self.dest / "large.bin").read_bytes(), b"z" * 500)
        payload = os.urandom(bhc.MAX_DIRECTORY_SIZE + 123)
        self.create(["data.bin"], payload, zipfile.ZIP_DEFLATED)
        second = self.root / "deflated"
        second.mkdir()
        bhc.extract_archive(self.archive, second)
        self.assertEqual(hashlib.sha256(payload).digest(), hashlib.sha256((second / "data.bin").read_bytes()).digest())

    def test_ambiguous_paths(self):
        for name in ("", ".", "..", "game/", "/escape", "a//b", "a/./b", "a/../b",
                     "../escape", "a\\b", "c:foo", "\\\\srv\\name", "a:b", "CON.txt",
                     "Lpt1", "aux .txt", "folder/NUL/game", "com\u00b9.bin", "x./y",
                     "x /y", "a\x00b", "e\u0301.txt", "x" * 241, "x/" * 32 + "y"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                bhc.write_archive(self.archive, {name: b""})
        self.assertFalse(self.archive.exists())
        for name in ("../escape", "C:foo", "/outside", "x//y", "CON", "a/", "e\u0301.txt"):
            with self.subTest(name=name):
                self.create(["valid", name])
                self.reject()
                self.assertEqual(list(self.dest.iterdir()), [])
        self.assertFalse((self.root / "escape").exists())

    def test_collisions_both_directions(self):
        for names in (("game", "game/a"), ("game/a", "game"), ("game/a", "GAME/b"),
                      ("a", "A"), ("Stra\u00dfe", "strasse")):
            with self.subTest(names=names):
                with self.assertRaises(ValueError):
                    bhc.write_archive(self.archive, {name: b"" for name in names})
                self.create(names)
                self.reject()
        self.create(["duplicate", "duplicate"])
        self.reject()
        self.assertEqual(list(self.dest.iterdir()), [])

    def test_links_devices_directory_and_unsupported_methods(self):
        for kind in (stat.S_IFLNK, stat.S_IFCHR, stat.S_IFIFO, stat.S_IFDIR):
            member = zipfile.ZipInfo("file")
            member.external_attr = kind << 16
            self.create([member])
            self.reject()
        self.create(["a"], method=zipfile.ZIP_BZIP2)
        self.reject()
        with self.assertRaises(ValueError):
            bhc.write_archive(self.archive, {"x": self.root})

    def test_link_source(self):
        real = self.root / "real"
        real.write_bytes(b"do not pack")
        link = self.root / "link"
        try:
            link.symlink_to(real)
        except OSError as exc:
            if getattr(exc, "winerror", None) != 1314 and not isinstance(exc, PermissionError):
                raise
            # A locked-down Windows account cannot create symlinks. Exercise
            # the same lstat branch with a synthetic link in that case.
            link_info = os.stat_result((stat.S_IFLNK,) + (0,) * 9)
            with patch.object(Path, "lstat", return_value=link_info), self.assertRaises(ValueError):
                bhc.write_archive(self.archive, {"x": link})
            return
        with self.assertRaises(ValueError):
            bhc.write_archive(self.archive, {"x": link})

    def test_size_limits_before_extraction(self):
        for key, cap in (("MAX_MEMBERS", 1), ("MAX_MEMBER_SIZE", 6), ("MAX_TOTAL_SIZE", 13)):
            self.create(["a", "b"])
            with self.subTest(key=key), patch.object(bhc, key, cap):
                self.reject()
                self.assertEqual(list(self.dest.iterdir()), [])
                with self.assertRaises(ValueError):
                    bhc.write_archive(self.root / "x", {"a": b"payload", "b": b"payload"})
        with patch.object(bhc, "MAX_DIRECTORY_SIZE", 80):
            self.reject()
            with bhc._Reader(io.BytesIO(b"short")) as reader:
                self.assertEqual(reader.read(), b"short")
            with bhc._Reader(io.BytesIO(b"x" * 81)) as reader, self.assertRaises(ValueError):
                reader.read()

    def test_malformed_headers_and_payload(self):
        self.create(["game.bin"])
        content = self.archive.read_bytes()
        for damaged in (content[:-12], b"prefix" + content,
                        content.replace(b"game.bin", b"gam\x00.bin"),
                        content.replace(b"game.bin", b"else.bin", 1),
                        content.replace(b"payload", b"damaged")):
            with tempfile.TemporaryDirectory(dir=self.root) as work:
                self.archive.write_bytes(damaged)
                with self.assertRaises(ValueError):
                    bhc.extract_archive(self.archive, Path(work))
        for offset in (6, content.index(b"PK\x01\x02") + 8):
            data = bytearray(content)
            struct.pack_into("<H", data, offset, 1)
            self.archive.write_bytes(data)
            self.reject()

    def test_requires_empty_existing_root(self):
        self.create(["data"])
        existing = self.dest / "existing"
        existing.write_bytes(b"keep")
        self.reject()
        self.assertEqual(existing.read_bytes(), b"keep")
        self.assertFalse((self.dest / "data").exists())


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
